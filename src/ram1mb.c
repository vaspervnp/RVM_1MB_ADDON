/*
 * ram1mb.c - 1MB (up to 4MB) RAM expansion for Retro Virtual Machine 2.x (Amstrad CPC 464/664/6128)
 * Builds as ram1mb.dll on Windows (MSVC) and as ram1mb.so on Linux (gcc).
 *
 * The expansion works like the dk'tronics 256K/512K expansions, extended to 1MB the way the
 * Yarek and RAM7 expansions do it, so SymbOS, FutureOS, demos and the |BANK tools see it:
 *
 *   OUT &7Fxx,&C0+8*b+c    64K bank b (0..7) of the first 512K, RAM configuration c (0..7)
 *   OUT &7Exx,&C0+8*b+c    the same for the second 512K (banks 8..15)
 *   OUT &7Dxx .. &78xx     the third to eighth 512K, at 4MB (banks 16..63)
 *
 * Any port with A15 = 0 and data bits 7-6 = 11 is a RAM configuration write; the 512K segment
 * is the inverted A8-A10 (&7F = 0, &7E = 1, ... &78 = 7, as on the 4MB expansions). Smaller
 * sizes mirror, as the real boards that ignore the upper bits do.
 *
 * RAM configuration c, with b0..b3 the CPC's own 64K and e0..e3 the selected expansion bank:
 *   0: b0 b1 b2 b3   1: b0 b1 b2 e3   2: e0 e1 e2 e3   3: b0 b3 b2 e3
 *   4: b0 e0 b2 b3   5: b0 e1 b2 b3   6: b0 e2 b2 b3   7: b0 e3 b2 b3
 * The video always reads the CPC's own 64K, and ROMs still cover &0000 and &C000 for reads
 * when the gate array enables them.
 *
 * RVM devices chain the emulator's C hooks: each device saves the previous handler and
 * installs its own. This library hooks:
 *   z80->outF          : RAM configuration writes (then RVM's own handler runs)
 *   machine->mapper    : after RVM (and other devices such as the M4 Board) map memory,
 *                        point the RAM pages at the expansion
 *   machine->reset     : a reset selects configuration 0; power-on clears the expansion
 *
 * On a CPC 6128, bank 0 can be the 6128's own second 64K ("internal" option), so the
 * expansion adds 1MB - 64K of new RAM; otherwise the expansion replaces it, as a real
 * expansion that takes over the 6128's extra RAM does.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

typedef void (*z80out)(void *z, u16 port, u8 v);
typedef void (*mAction)(void *m);
typedef void (*mReset)(void *m, u32 hard);

#define PAGE 0x4000
#define MAX_K 4096 /* largest expansion: 64 banks of 64K, 8 segments of 512K */

/* Struct offsets, passed in from Lua (ffi.offsetof on RVM's own struct definitions) */
typedef struct {
  int z80, bankW, ram, bank, ramD, bankD, gate; /* machine struct */
  int pal;                                      /* CPC 6128 RAM configuration, -1 = none */
  int reset, mapper;                            /* rvmMachine (start of the machine struct) */
  int outF, tag;                                /* z80 struct */
} r1Offsets;

typedef struct {
  u8 *mem, *memD; /* the expansion and its debugger shadow (one byte per byte, as RVM's ramD) */
  u32 sizeK, banks;
  int internal;   /* bank 0 = the 6128's own second 64K */
  u8 cfg;         /* last RAM configuration byte (&C0..&FF) */
  u8 seg;         /* its 512K segment (inverted A8-A10 of the port) */
  u8 lastPal;     /* the 6128's own configuration when we last mapped */
  void *machine, *z80;
  r1Offsets o;
  z80out prevOut;
  mAction prevMapper;
  mReset prevReset;
  u32 writes;     /* RAM configuration writes seen (for tests) */
} r1;

#define FIELD(T, base, off) (*(T *)((u8 *)(base) + (off)))

/* ------------------------------------------------------------------ registry machine -> r1 */
#define MAX_INST 16
static struct { void *machine; r1 *ctx; } g_inst[MAX_INST];
static int g_tagOff = 0xA8; /* z80->tag (the machine), set by r1Attach */

static r1 *lookup(void *machine) {
  for (int i = 0; i < MAX_INST; i++)
    if (g_inst[i].machine == machine) return g_inst[i].ctx;
  return NULL;
}

/* ------------------------------------------------------------------ mapping */
static int is6128(r1 *c) { return c->o.pal >= 0; }

/* The selected 64K bank, 0 .. banks-1 */
static u32 cur_bank(r1 *c) { return ((u32)c->seg * 8 + ((c->cfg >> 3) & 7)) & (c->banks - 1); }

static void map(r1 *c, void *m) {
  if (!c->mem) return;
  u8 **ram = FIELD(u8 **, m, c->o.ram), **ramD = FIELD(u8 **, m, c->o.ramD);
  u8 cfg = c->cfg & 7;
  if (is6128(c)) {
    /* a snapshot load (or anything else) changed the 6128's own configuration: follow it */
    u8 pal = FIELD(u8, m, c->o.pal) & 7;
    if (pal != c->lastPal) {
      c->lastPal = pal;
      if (pal != cfg) { cfg = pal; c->cfg = (u8)((c->cfg & ~7) | pal); }
    }
  }
  u8 *b[4], *bd[4], *e[4], *ed[4];
  for (int i = 0; i < 4; i++) { b[i] = ram[i]; bd[i] = ramD[i]; }
  u32 bank = cur_bank(c);
  for (int i = 0; i < 4; i++) {
    if (c->internal && is6128(c) && bank == 0) {
      e[i] = ram[4 + i];
      ed[i] = ramD[4 + i];
    } else {
      e[i] = c->mem + (bank * 4 + i) * PAGE;
      ed[i] = c->memD + (bank * 4 + i) * PAGE;
    }
  }
  static const signed char layout[8][4] = { /* 0..3 = b0..b3, 4..7 = e0..e3 */
    {0, 1, 2, 3}, {0, 1, 2, 7}, {4, 5, 6, 7}, {0, 3, 2, 7},
    {0, 4, 2, 3}, {0, 5, 2, 3}, {0, 6, 2, 3}, {0, 7, 2, 3}};
  u8 gate = FIELD(u8, m, c->o.gate);
  u8 **bankW = FIELD(u8 **, m, c->o.bankW), **bankR = FIELD(u8 **, m, c->o.bank);
  u8 **bankD = FIELD(u8 **, m, c->o.bankD);
  for (int s = 0; s < 4; s++) {
    int k = layout[cfg][s];
    u8 *p = k < 4 ? b[k] : e[k - 4], *pd = k < 4 ? bd[k] : ed[k - 4];
    bankW[s] = p;
    /* reads: the lower ROM covers &0000 unless gate bit 2 is set, the upper ROM &C000
       unless bit 3 is set (and other devices, like the M4, may have put their ROM there) */
    if ((s == 0 && !(gate & 4)) || (s == 3 && !(gate & 8))) continue;
    bankR[s] = p;
    bankD[s] = pd;
  }
}

static void r1Mapper(void *m) {
  r1 *c = lookup(m);
  if (!c) return;
  if (c->prevMapper) c->prevMapper(m);
  map(c, m);
}

static void r1Reset(void *m, u32 hard) {
  r1 *c = lookup(m);
  if (!c) return;
  c->cfg = 0xC0;
  c->seg = 0;
  c->lastPal = 0;
  if (hard && c->mem) memset(c->mem, 0, (size_t)c->sizeK * 1024);
  if (c->prevReset) c->prevReset(m, hard);
  map(c, m);
}

static void r1Out(void *z, u16 port, u8 v) {
  void *m = FIELD(void *, z, g_tagOff);
  r1 *c = lookup(m);
  if (!c) return;
  int ram = !(port & 0x8000) && (v & 0xC0) == 0xC0;
  if (ram) {
    c->cfg = v;
    c->seg = (u8)(~(port >> 8) & 7);
    c->writes++;
  }
  if (c->prevOut) c->prevOut(z, port, v);
  /* RVM maps memory for its own RAM configuration (6128); a 464/664 ignores the write,
     and &7E.. ports may not reach RVM's handler at all: map again through the whole chain */
  if (ram) {
    mAction mp = FIELD(mAction, m, c->o.mapper);
    if (mp) mp(m); else map(c, m);
  }
}

/* ------------------------------------------------------------------ exports */
static int alloc_mem(r1 *c, u32 sizeK) {
  if (sizeK < 64) sizeK = 64;
  if (sizeK > MAX_K) sizeK = MAX_K;
  u32 banks = 1;
  while (banks * 2 * 64 <= sizeK) banks *= 2; /* a power of two: smaller sizes mirror */
  sizeK = banks * 64;
  u8 *mem = (u8 *)calloc(1, (size_t)sizeK * 1024), *memD = (u8 *)calloc(1, (size_t)sizeK * 1024);
  if (!mem || !memD) { free(mem); free(memD); return 0; }
  if (c->mem) memcpy(mem, c->mem, (size_t)(sizeK < c->sizeK ? sizeK : c->sizeK) * 1024);
  u8 *oldMem = c->mem, *oldD = c->memD;
  c->mem = mem;
  c->memD = memD;
  c->sizeK = sizeK;
  c->banks = banks;
  /* the old buffers may still be mapped: map the new ones first */
  if (c->machine) map(c, c->machine);
  free(oldMem);
  free(oldD);
  return 1;
}

EXPORT void *r1Create(int sizeK, int internal) {
  r1 *c = (r1 *)calloc(1, sizeof(r1));
  if (!c) return NULL;
  c->cfg = 0xC0;
  c->internal = internal != 0;
  if (!alloc_mem(c, (u32)sizeK)) { free(c); return NULL; }
  return c;
}

EXPORT int r1Attach(void *ctx, void *machine, const r1Offsets *o) {
  r1 *c = (r1 *)ctx;
  if (!c || !machine) return 0;
  void *z = FIELD(void *, machine, o->z80);
  /* already in this machine's chains (other devices may have hooked on top of us since) */
  if (lookup(machine) == c && c->z80 == z) return 1;
  /* RVM rebuilds the C machine whenever devices change: reuse this expansion's slot, or the
     slot of a machine that was re-created at the same address, before taking a free one */
  int i;
  for (i = 0; i < MAX_INST && g_inst[i].ctx != c; i++) ;
  if (i == MAX_INST)
    for (i = 0; i < MAX_INST && g_inst[i].machine != machine; i++) ;
  if (i == MAX_INST)
    for (i = 0; i < MAX_INST && g_inst[i].machine; i++) ;
  for (int j = 0; j < MAX_INST; j++)
    if (j != i && g_inst[j].machine == machine) g_inst[j].machine = NULL;
  if (i == MAX_INST) return 0;
  c->o = *o;
  g_tagOff = o->tag;
  c->machine = machine;
  c->z80 = z;
  c->lastPal = o->pal >= 0 ? (FIELD(u8, machine, o->pal) & 7) : 0;
  g_inst[i].machine = machine;
  g_inst[i].ctx = c;
  c->prevOut = FIELD(z80out, z, o->outF);
  FIELD(z80out, z, o->outF) = r1Out;
  c->prevMapper = FIELD(mAction, machine, o->mapper);
  FIELD(mAction, machine, o->mapper) = r1Mapper;
  c->prevReset = FIELD(mReset, machine, o->reset);
  FIELD(mReset, machine, o->reset) = r1Reset;
  map(c, machine);
  return 1;
}

/* Size in K after rounding (64 .. 4096, a power of two times 64K) */
EXPORT int r1Size(void *ctx) { return ctx ? (int)((r1 *)ctx)->sizeK : 0; }

EXPORT int r1SetSize(void *ctx, int sizeK) { return ctx ? alloc_mem((r1 *)ctx, (u32)sizeK) : 0; }

EXPORT void r1SetInternal(void *ctx, int on) {
  r1 *c = (r1 *)ctx;
  if (!c) return;
  c->internal = on != 0;
  if (c->machine) map(c, c->machine);
}

EXPORT u8 *r1Mem(void *ctx) { return ctx ? ((r1 *)ctx)->mem : NULL; }

/* RAM configuration: byte | segment << 8 */
EXPORT u32 r1GetConfig(void *ctx) {
  r1 *c = (r1 *)ctx;
  return c ? (u32)c->cfg | (u32)c->seg << 8 : 0;
}

EXPORT void r1SetConfig(void *ctx, u32 v) {
  r1 *c = (r1 *)ctx;
  if (!c) return;
  c->cfg = (u8)(v | 0xC0);
  c->seg = (u8)((v >> 8) & 7);
  if (c->machine) {
    if (c->o.pal >= 0) {
      /* keep the 6128's own configuration in step, so map() does not take it back */
      FIELD(u8, c->machine, c->o.pal) = (u8)((FIELD(u8, c->machine, c->o.pal) & ~7) | (c->cfg & 7));
      c->lastPal = c->cfg & 7;
    }
    mAction mp = FIELD(mAction, c->machine, c->o.mapper);
    if (mp) mp(c->machine); else map(c, c->machine);
  }
}

/* The selected bank and the number of configuration writes (for tests) */
EXPORT u32 r1Bank(void *ctx) { return ctx ? cur_bank((r1 *)ctx) : 0; }
EXPORT u32 r1Writes(void *ctx) { return ctx ? ((r1 *)ctx)->writes : 0; }
