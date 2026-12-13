/*
 * harness.c - tests the 1MB RAM expansion library with a fake RVM CPC machine.
 *
 *   harness <ram1mb library> [<m4rvm library> <M4ROM.ROM>]
 *
 * The fake machine has RVM's memory layout (bankW/ram/bank/ramD/bankD arrays at RVM's offsets)
 * and a mapper and OUT handler that do what RVM's CPC 6128 (or 464) does. With the M4 Board
 * library and ROM given, it also checks that both devices work on one machine, in both
 * attach orders.
 */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#define LIBLOAD(p) (void *)LoadLibraryA(p)
#define LIBSYM(h, n) (void *)GetProcAddress((HMODULE)(h), n)
#else
#include <dlfcn.h>
#define LIBLOAD(p) dlopen(p, RTLD_NOW | RTLD_LOCAL)
#define LIBSYM(h, n) dlsym(h, n)
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef void (*z80out)(void *z, u16 port, u8 v);
typedef void (*mAction)(void *m);
typedef void (*mReset)(void *m, u32 hard);

/* RVM 2.x offsets (amstradCPC6128 / rvmMachine / z80) */
enum { O_RESET = 0x10, O_MAPPER = 0x48, O_Z80 = 0x98, O_BANKW = 0xD0, O_RAM = 0xD8, O_ROM = 0xE0,
       O_BANK = 0xE8, O_RAMD = 0x108, O_ROMD = 0x110, O_BANKD = 0x118, O_GATE = 0x273,
       O_ROMSEL = 0x278, O_PAL = 0x448, O_OUTF = 0x68, O_TAG = 0xA8 };
#define F(T, b, o) (*(T *)((u8 *)(b) + (o)))

typedef struct { int z80, bankW, ram, bank, ramD, bankD, gate, pal, reset, mapper, outF, tag; } r1Offsets;
typedef struct { int z80, bank, bankD, gate, romSel, reset, mapper, outF, tag; } m4Offsets;

typedef void *(*fCreate)(int, int);
typedef int (*fAttach)(void *, void *, const r1Offsets *);
typedef int (*fInt)(void *);
typedef int (*fSetSize)(void *, int);
typedef void (*fSetInt)(void *, int);
typedef u8 *(*fMem)(void *);
typedef u32 (*fU32)(void *);
typedef void (*fSetCfg)(void *, u32);
typedef void *(*fM4Create)(const char *, const char *, int, const char *, char *, int);
typedef int (*fM4Attach)(void *, void *, const m4Offsets *);

static fCreate r1Create;
static fAttach r1Attach;
static fInt r1Size;
static fSetSize r1SetSize;
static fSetInt r1SetInternal;
static fMem r1Mem;
static fU32 r1GetConfig, r1Bank, r1Writes;
static fSetCfg r1SetConfig;

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ------------------------------------------------------------------ fake machine */
typedef struct {
  u8 m[0x500];   /* the machine struct */
  u8 z[0x100];   /* the z80 struct */
  u8 *ram[8], *ramD[8], *rom[3], *romD[3];
  u8 *bankW[4], *bank[4], *bankD[4];
  int is6128;
  int outs;      /* OUTs that reached "RVM" */
} machine;

static machine *g_mach; /* the mapper gets the machine struct; find our wrapper */

static void rvmMapper(void *mp) {
  machine *M = g_mach;
  (void)mp;
  u8 pal = M->is6128 ? F(u8, M->m, O_PAL) & 7 : 0;
  static const int lay[8][4] = {{0,1,2,3},{0,1,2,7},{4,5,6,7},{0,3,2,7},{0,4,2,3},{0,5,2,3},{0,6,2,3},{0,7,2,3}};
  for (int s = 0; s < 4; s++) {
    M->bankW[s] = M->ram[lay[pal][s]];
    M->bank[s] = M->bankW[s];
    M->bankD[s] = M->ramD[lay[pal][s]];
  }
  u8 gate = F(u8, M->m, O_GATE);
  if (!(gate & 4)) { M->bank[0] = M->rom[0]; M->bankD[0] = M->romD[0]; }
  if (!(gate & 8)) { M->bank[3] = M->rom[1]; M->bankD[3] = M->romD[1]; } /* BASIC */
}

static void rvmOut(void *z, u16 port, u8 v) {
  machine *M = g_mach;
  (void)z;
  M->outs++;
  if ((port >> 8) == 0x7F) { /* RVM's gate array */
    if ((v & 0xC0) == 0x80) F(u8, M->m, O_GATE) = v;
    else if ((v & 0xC0) == 0xC0 && M->is6128) F(u8, M->m, O_PAL) = v & 7;
    F(mAction, M->m, O_MAPPER)(M->m);
  } else if ((port >> 8) == 0xDF) {
    F(u8, M->m, O_ROMSEL) = v;
    F(mAction, M->m, O_MAPPER)(M->m);
  }
}

static void rvmReset(void *mp, u32 hard) {
  machine *M = g_mach;
  (void)mp; (void)hard;
  F(u8, M->m, O_GATE) = 0;
  if (M->is6128) F(u8, M->m, O_PAL) = 0;
  F(mAction, M->m, O_MAPPER)(M->m);
}

static machine *new_machine(int is6128) {
  machine *M = (machine *)calloc(1, sizeof(machine));
  g_mach = M;
  M->is6128 = is6128;
  for (int i = 0; i < (is6128 ? 8 : 4); i++) {
    M->ram[i] = (u8 *)calloc(1, 0x4000);
    M->ramD[i] = (u8 *)calloc(1, 0x4000);
    memset(M->ram[i], 0xB0 + i, 0x4000); /* b0..b3 = B0..B3, 6128 extra = B4..B7 */
  }
  for (int i = 0; i < 3; i++) {
    M->rom[i] = (u8 *)calloc(1, 0x4000);
    M->romD[i] = (u8 *)calloc(1, 0x4000);
    memset(M->rom[i], 0xA0 + i, 0x4000);
  }
  F(void *, M->m, O_Z80) = M->z;
  F(void *, M->z, O_TAG) = M->m;
  F(z80out, M->z, O_OUTF) = rvmOut;
  F(mAction, M->m, O_MAPPER) = rvmMapper;
  F(mReset, M->m, O_RESET) = rvmReset;
  F(u8 **, M->m, O_BANKW) = M->bankW;
  F(u8 **, M->m, O_RAM) = M->ram;
  F(u8 **, M->m, O_ROM) = M->rom;
  F(u8 **, M->m, O_BANK) = M->bank;
  F(u8 **, M->m, O_RAMD) = M->ramD;
  F(u8 **, M->m, O_ROMD) = M->romD;
  F(u8 **, M->m, O_BANKD) = M->bankD;
  F(u8, M->m, O_GATE) = 0x0C; /* both ROMs off */
  rvmMapper(M->m);
  return M;
}

static r1Offsets offs(int is6128) {
  r1Offsets o = {O_Z80, O_BANKW, O_RAM, O_BANK, O_RAMD, O_BANKD, O_GATE, is6128 ? O_PAL : -1,
                 O_RESET, O_MAPPER, O_OUTF, O_TAG};
  return o;
}

static void out(machine *M, u16 port, u8 v) { F(z80out, M->z, O_OUTF)(M->z, port, v); }
static u8 rd(machine *M, u16 a) { return M->bank[a >> 14][a & 0x3FFF]; }
static void wr(machine *M, u16 a, u8 v) { M->bankW[a >> 14][a & 0x3FFF] = v; }

/* select 64K bank n (0..63) in configuration c */
static void sel(machine *M, int n, int c) { out(M, (u16)((0x7F - (n >> 3)) << 8), (u8)(0xC0 | (n & 7) << 3 | c)); }

/* ------------------------------------------------------------------ tests */
static void test_banks(int sizeK) {
  machine *M = new_machine(1);
  void *c = r1Create(sizeK, 0);
  CHECK(c != NULL, "create %dK", sizeK);
  r1Offsets o = offs(1);
  CHECK(r1Attach(c, M->m, &o) == 1, "attach");
  CHECK(r1Size(c) == sizeK, "size %d != %d", r1Size(c), sizeK);
  int banks = sizeK / 64;
  /* write a marker (bank, page) into every page of all 64 bank numbers through configuration 2 */
  for (int n = 0; n < 64; n++) {
    sel(M, n, 2);
    for (int s = 0; s < 4; s++) { wr(M, (u16)(s * 0x4000 + 0x100), (u8)n); wr(M, (u16)(s * 0x4000 + 0x101), (u8)s); }
  }
  /* with mirroring, bank n holds the marker of the last bank number that maps onto it */
  for (int n = 0; n < 64; n++) {
    int last = (n % banks) + banks * ((64 - 1 - (n % banks)) / banks);
    sel(M, n, 2);
    CHECK(r1Bank(c) == (u32)(n % banks), "%dK bank %d selects %u", sizeK, n, r1Bank(c));
    for (int s = 0; s < 4; s++)
      CHECK(rd(M, (u16)(s * 0x4000 + 0x100)) == (u8)last && rd(M, (u16)(s * 0x4000 + 0x101)) == (u8)s,
            "%dK bank %d slot %d: %02X, want %02X", sizeK, n, s, rd(M, (u16)(s * 0x4000 + 0x100)), (u8)last);
  }
  /* the CPC's own 64K was not touched */
  sel(M, 0, 0);
  for (int s = 0; s < 4; s++) CHECK(rd(M, (u16)(s * 0x4000 + 0x100)) == 0xB0 + s, "base page %d changed", s);
  /* configurations 4..7: one expansion page at &4000; 1 and 3 */
  int n = 5 % banks, last5 = n + banks * ((63 - n) / banks);
  for (int cf = 4; cf < 8; cf++) {
    sel(M, 5, cf);
    CHECK(rd(M, 0x4100) == (u8)last5 && rd(M, 0x4101) == cf - 4, "config %d at &4000", cf);
    CHECK(rd(M, 0x0100) == 0xB0 && rd(M, 0x8100) == 0xB2 && rd(M, 0xC100) == 0xB3, "config %d others", cf);
  }
  sel(M, 5, 1);
  CHECK(rd(M, 0x4100) == 0xB1 && rd(M, 0xC101) == 3, "config 1");
  sel(M, 5, 3);
  CHECK(rd(M, 0x4100) == 0xB3 && rd(M, 0xC101) == 3 && rd(M, 0x8100) == 0xB2, "config 3");
  /* the 6128's own extra 64K is never used with internal off */
  for (int i = 4; i < 8; i++) CHECK(M->ram[i][0x100] == 0xB0 + i, "6128 extra page %d written", i);
  printf("  %dK: banks, mirrors and configurations 0-7 ok\n", sizeK);
}

static void test_roms_internal_reset(void) {
  machine *M = new_machine(1);
  void *c = r1Create(1024, 1);
  r1Offsets o = offs(1);
  r1Attach(c, M->m, &o);
  /* internal: bank 0 = the 6128's own extra 64K */
  sel(M, 0, 4);
  CHECK(rd(M, 0x4000) == 0xB4, "internal bank 0 at &4000: %02X", rd(M, 0x4000));
  sel(M, 1, 4);
  wr(M, 0x4000, 0x11);
  CHECK(M->ram[4][0] == 0xB4, "bank 1 wrote into the 6128's RAM");
  r1SetInternal(c, 0);
  sel(M, 0, 4);
  CHECK(rd(M, 0x4000) == 0, "bank 0 with internal off: %02X", rd(M, 0x4000));
  r1SetInternal(c, 1);
  /* ROMs: lower and upper on, configuration 2 */
  out(M, 0x7F00, 0x80); /* mode 0, both ROMs on */
  sel(M, 3, 2);
  CHECK(rd(M, 0x0000) == 0xA0 && rd(M, 0xC000) == 0xA1, "ROMs not over the expansion: %02X %02X", rd(M, 0), rd(M, 0xC000));
  wr(M, 0xC000, 0x77);
  out(M, 0x7F00, 0x8C); /* ROMs off */
  CHECK(rd(M, 0xC000) == 0x77, "write under the upper ROM lost: %02X", rd(M, 0xC000));
  /* the 6128's own configuration changed behind our back (snapshot load): follow it */
  F(u8, M->m, O_PAL) = 0;
  F(mAction, M->m, O_MAPPER)(M->m);
  CHECK((r1GetConfig(c) & 7) == 0 && rd(M, 0xC000) == 0xB3, "pal 0 not followed: cfg %02X", r1GetConfig(c));
  /* &7E writes that RVM never sees still map */
  int before = M->outs;
  sel(M, 9, 4);
  CHECK(M->outs == before + 1, "OUT did not reach RVM");
  CHECK(r1Bank(c) == 9, "bank 9: %u", r1Bank(c));
  wr(M, 0x4000, 0x99);
  sel(M, 1, 4);
  CHECK(rd(M, 0x4000) == 0x11, "bank 1 after bank 9: %02X", rd(M, 0x4000));
  sel(M, 9, 4);
  CHECK(rd(M, 0x4000) == 0x99, "bank 9 again: %02X", rd(M, 0x4000));
  /* config save/restore */
  u32 cfg = r1GetConfig(c);
  sel(M, 0, 0);
  r1SetConfig(c, cfg);
  CHECK(rd(M, 0x4000) == 0x99 && (F(u8, M->m, O_PAL) & 7) == 4, "config restore");
  /* resize keeps what fits */
  CHECK(r1SetSize(c, 512) == 1 && r1Size(c) == 512, "resize");
  sel(M, 1, 4);
  CHECK(rd(M, 0x4000) == 0x11, "bank 1 after resize: %02X", rd(M, 0x4000));
  r1SetSize(c, 1024);
  /* reset: soft keeps RAM, hard clears it; both select configuration 0 */
  F(mReset, M->m, O_RESET)(M->m, 0);
  CHECK((r1GetConfig(c) & 0xFF) == 0xC0 && rd(M, 0x4000) == 0xB1, "soft reset config");
  sel(M, 1, 4);
  CHECK(rd(M, 0x4000) == 0x11, "soft reset cleared RAM");
  F(mReset, M->m, O_RESET)(M->m, 1);
  sel(M, 1, 4);
  CHECK(rd(M, 0x4000) == 0, "hard reset kept RAM");
  /* debugger shadow follows */
  CHECK(M->bankD[1] != M->ramD[1], "bankD not switched");
  /* attaching again is a no-op (no double hook) */
  int w = (int)r1Writes(c);
  r1Attach(c, M->m, &o);
  sel(M, 2, 4);
  CHECK((int)r1Writes(c) == w + 1, "double hook after second attach");
  printf("  ROMs, 6128 internal bank, &7E ports, config restore, resize, reset ok\n");
}

static void test_464(void) {
  machine *M = new_machine(0);
  void *c = r1Create(1024, 1); /* internal is ignored on a 464 */
  r1Offsets o = offs(0);
  r1Attach(c, M->m, &o);
  sel(M, 0, 4);
  wr(M, 0x4000, 0x42);
  CHECK(M->ram[1][0] == 0xB1, "464: bank 0 wrote into base RAM");
  sel(M, 0, 0);
  CHECK(rd(M, 0x4000) == 0xB1, "464: config 0");
  sel(M, 0, 4);
  CHECK(rd(M, 0x4000) == 0x42, "464: bank 0 again");
  /* gate array writes keep the expansion mapped */
  out(M, 0x7F00, 0x8D);
  CHECK(rd(M, 0x4000) == 0x42, "464: gate array write unmapped the expansion");
  printf("  CPC 464: expansion banks without the 6128's own banking ok\n");
}

static void test_m4(const char *m4lib, const char *rom, int m4first) {
  void *lib = LIBLOAD(m4lib);
  if (!lib) { printf("  (M4 library %s not loaded, skipped)\n", m4lib); return; }
  fM4Create m4Create = (fM4Create)LIBSYM(lib, "m4Create");
  fM4Attach m4Attach = (fM4Attach)LIBSYM(lib, "m4Attach");
  fU32 m4Commands = (fU32)LIBSYM(lib, "m4Commands");
  machine *M = new_machine(1);
  char err[256] = "", sd[512];
#ifdef _WIN32
  snprintf(sd, sizeof sd, "%s\\r1_m4_sd", getenv("TEMP") ? getenv("TEMP") : ".");
#else
  snprintf(sd, sizeof sd, "/tmp/r1_m4_sd");
#endif
  void *m4 = m4Create(rom, sd, 6, "", err, sizeof err);
  CHECK(m4 != NULL, "m4Create: %s", err);
  if (!m4) return;
  m4Offsets mo = {O_Z80, O_BANK, O_BANKD, O_GATE, O_ROMSEL, O_RESET, O_MAPPER, O_OUTF, O_TAG};
  void *c = r1Create(1024, 0);
  r1Offsets o = offs(1);
  if (m4first) { m4Attach(m4, M->m, &mo); r1Attach(c, M->m, &o); }
  else { r1Attach(c, M->m, &o); m4Attach(m4, M->m, &mo); }
  /* M4 ROM in slot 6, upper ROM on: &C000 reads the M4 ROM, writes go to the expansion */
  out(M, 0x7F00, 0x84); /* lower ROM off, upper ROM on */
  out(M, 0xDF00, 6);
  sel(M, 3, 1);
  CHECK(rd(M, 0xC000) == 0x01, "M4 ROM not at &C000: %02X", rd(M, 0xC000));
  wr(M, 0xC010, 0x3C);
  out(M, 0x7F00, 0x8C); /* upper ROM off */
  CHECK(rd(M, 0xC010) == 0x3C, "expansion page 3 at &C000: %02X", rd(M, 0xC010));
  out(M, 0x7F00, 0x84);
  sel(M, 3, 2);
  CHECK(rd(M, 0xC000) == 0x01, "M4 ROM lost after a bank change: %02X", rd(M, 0xC000));
  /* M4 commands still reach the board: C_VERSION */
  u32 before = m4Commands(m4);
  out(M, 0xFE00, 2); out(M, 0xFE00, 0x26); out(M, 0xFE00, 0x43); out(M, 0xFC00, 0);
  CHECK(m4Commands(m4) == before + 1, "M4 command not executed");
  /* and the expansion still sees its ports */
  sel(M, 12, 4);
  CHECK(r1Bank(c) == 12, "bank 12 with the M4: %u", r1Bank(c));
  printf("  with the M4 Board (%s attached first): ROM at &C000, commands, banks ok\n", m4first ? "M4" : "expansion");
}

int main(int argc, char **argv) {
  if (argc < 2) { printf("usage: harness <ram1mb library> [<m4rvm library> <M4ROM.ROM>]\n"); return 2; }
  void *lib = LIBLOAD(argv[1]);
  if (!lib) { printf("cannot load %s\n", argv[1]); return 2; }
  r1Create = (fCreate)LIBSYM(lib, "r1Create");
  r1Attach = (fAttach)LIBSYM(lib, "r1Attach");
  r1Size = (fInt)LIBSYM(lib, "r1Size");
  r1SetSize = (fSetSize)LIBSYM(lib, "r1SetSize");
  r1SetInternal = (fSetInt)LIBSYM(lib, "r1SetInternal");
  r1Mem = (fMem)LIBSYM(lib, "r1Mem");
  r1GetConfig = (fU32)LIBSYM(lib, "r1GetConfig");
  r1SetConfig = (fSetCfg)LIBSYM(lib, "r1SetConfig");
  r1Bank = (fU32)LIBSYM(lib, "r1Bank");
  r1Writes = (fU32)LIBSYM(lib, "r1Writes");
  if (!r1Create || !r1Attach || !r1Mem || !r1Writes) { printf("missing exports\n"); return 2; }
  printf("ram1mb tests\n");
  test_banks(4096);
  test_banks(2048);
  test_banks(1024);
  test_banks(512);
  test_banks(256);
  test_banks(128);
  test_roms_internal_reset();
  test_464();
  if (argc >= 4) {
    test_m4(argv[2], argv[3], 1);
    test_m4(argv[2], argv[3], 0);
  }
  printf("%d checks, %d failed\n%s\n", checks, fails, fails ? "FAILED" : "ALL PASSED");
  return fails ? 1 : 0;
}
