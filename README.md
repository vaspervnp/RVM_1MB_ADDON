# 1MB RAM expansion addon for Retro Virtual Machine 2.x

This addon adds a 1MB RAM expansion (up to 4MB) to the Amstrad CPC in Retro Virtual Machine (RVM) 2.x. It works on the **CPC 464, 664 and 6128**, on **Windows, Linux and the Raspberry Pi** (64-bit). Plus models and the GX4000 are not supported.

It works together with the [M4 Board addon](https://github.com/vaspervnp/RVM_M4_ADDON) and the [SYMBiFACE II addon](https://github.com/vaspervnp/RVM_SYMBiFACEII_ADDON) on the same machine.

## How the expansion works

It uses the dk'tronics way of switching banks, extended to 1MB the way the Yarek and RAM7 expansions do it, and to 4MB the way the 4MB expansions do it. SymbOS, FutureOS, demos and bank-switching tools that know those expansions find the memory.

| Write | Selects |
|---|---|
| `OUT &7Fxx,&C0+8*b+c` | 64K bank `b` (0-7) of the first 512K, RAM configuration `c` |
| `OUT &7Exx,&C0+8*b+c` | 64K bank `b` of the second 512K (banks 8-15) |
| `OUT &7Dxx` ... `&78xx` | the third to eighth 512K (banks 16-63), at 2MB and 4MB |

The RAM configurations are the same as the CPC 6128's own. `b0`-`b3` are the CPC's own 64K, and `e0`-`e3` are the four 16K pages of the selected bank:

| `c` | &0000 | &4000 | &8000 | &C000 |
|---|---|---|---|---|
| 0 | b0 | b1 | b2 | b3 |
| 1 | b0 | b1 | b2 | e3 |
| 2 | e0 | e1 | e2 | e3 |
| 3 | b0 | b3 | b2 | e3 |
| 4-7 | b0 | e0-e3 | b2 | b3 |

How the ports and memory behave:
- **Ports.** Any port with A15 = 0 and data bits 7-6 = 11 is a RAM configuration write. The 512K segment is the inverted A8-A10, as on the 4MB expansions: `&7F` is the first 512K, `&7E` the second, and so on down to `&78`, the eighth.
- **Video and ROMs.** The video always shows the CPC's own 64K. The lower and upper ROMs still cover `&0000` and `&C000` for reads when the gate array turns them on, and writes go to RAM underneath.
- **Sizes.** 128K, 256K, 512K, 1MB (the default), 2MB or 4MB. Below 4MB the extra bank numbers mirror, as on the real boards that ignore the upper bits.
- **CPC 6128.** By default the expansion replaces the 6128's own second 64K. With the option "Bank 0 = the 6128's own 64K", bank 0 is the 6128's own RAM and the other banks are on the expansion.

A test from BASIC: this writes a different value into each of the 16 banks, then reads them back.

```
10 FOR B=0 TO 15:OUT &7F00-INT(B/8)*256,&C4+(B MOD 8)*8:POKE &4000,B:OUT &7F00,&C0:NEXT
20 FOR B=0 TO 15:OUT &7F00-INT(B/8)*256,&C4+(B MOD 8)*8:PRINT PEEK(&4000);:OUT &7F00,&C0:NEXT
```

At 4MB, the same test for all 64 banks: `FOR B=0 TO 63` and `OUT &7F00-INT(B/8)*256,...` on both lines.

## How the addon works

RVM 2.x has no official plugin API. It is built on LuaJIT, though, and loads each device listed in a machine file with `require(class)`. The addon has these parts:

| File | What it is |
|---|---|
| `lua/rvm/machine/amstradcpc/devices/mem/ram1mb.lua` | The RVM device: options panel, saving and loading state, the add-device menu entry. |
| `.../mem/ram1mb/ram1mb.dll` (Windows) or `ram1mb.so` (Linux) | The emulation, built from `src/ram1mb.c`. |
| `lua/rvm/machine/amstradcpc/ram1mb/*.lua` | Wrapper machine classes, explained below. |

The native library chains RVM's own C hooks, the same way RVM's built-in devices and the M4 addon do. Each hook calls the previous one, so the devices work in either order. It hooks three things:
- **Z80 `OUT`.** It sees RAM configuration writes.
- **The memory mapper.** After RVM and the other devices map memory, it points the RAM pages at the expansion.
- **Reset.** A reset selects configuration 0.

**Wrapper classes.** RVM loads an addon at startup only if a machine in its list needs it. So a machine with the expansion is saved as `rvm.machine.amstradcpc.ram1mb.cpc6128` (or `cpc464`, `cpc664`, and the language versions). That module loads the addon, and the M4 addon if it is installed, then returns RVM's stock class.

A machine file has only one class. This one also takes the place of the M4's wrapper class when a machine has both devices, and loads both addons.

**State.** RVM saves the expansion's contents and bank selection with the machine's session and in state files (`Save State...`), compressed. They come back when the machine opens again.

## Install on Windows

**With the setup.** Close RVM and run `RAM1MB-RVM-Setup-1.1.0.exe`. It finds RVM the same way the M4 setup does. It checks a running RVM, shortcuts, the folders in RVM's settings, common folders, and then local drives.

The task "Add an Amstrad CPC 6128 with the 1MB RAM expansion" is checked by default:
- It creates `1MB RAM\Amstrad CPC 6128 1MB.rvm` next to RVM and adds it to RVM's machine list.
- That makes **Memory Expansions → 1MB RAM Expansion** show in the add-device menu of every CPC.
- It is skipped if RVM already lists a machine with the expansion.

**Uninstalling.** Use Windows' "Installed apps" (the entry is "1MB RAM Expansion for Retro Virtual Machine"). Uninstall:
- Removes the machine that setup created.
- Takes the expansion out of every other machine, keeping a copy as `<name>.rvm.r1bak`.
- Gives each changed machine its stock class back, or the M4's wrapper class if it still has an M4 Board.

**Scripted installs:** `/VERYSILENT /CURRENTUSER /DIR="<RVM folder>"`. `/TASKS=""` skips the machine, and `/NORVMCHECK` skips the "close RVM" check.

**Building the setup:** `setup\build-setup.ps1` builds the DLL and runs Inno Setup (6 or 7). The result goes to `setup\Output\`.

**Without the setup.** `build.ps1` builds the DLL with MSVC and copies the addon into `G:\Amstrad\lua\...`. `-RvmDir` picks another RVM folder, and `-NoInstall` only builds.

## Install on Linux and Raspberry Pi

Close RVM, unpack `ram1mb-rvm-linux-1.1.0.tar.gz`, and run the installer from its folder:

```
tar xzf ram1mb-rvm-linux-1.1.0.tar.gz
cd ram1mb-rvm-linux-1.1.0
./install.sh
```

**Raspberry Pi:** use `ram1mb-rvm-linux-arm64-1.1.0.tar.gz` instead, with the Linux arm64 version of RVM and a 64-bit Raspberry Pi OS. RVM for the Pi comes as a zip: unpack it in your home folder and make it executable (`chmod +x RetroVirtualMachine`) so that the installer finds it. The Pi package was tested with RVM 2.1.20 arm64 in an ARM emulator (QEMU), not yet on a real Pi.

The installer:
- **Finds RVM** the same way the M4 installer does.
- **Installs the addon** into `/usr/local/share/lua/5.1`, which Linux RVM searches. It asks for your `sudo` password for that.
- **Adds a machine.** It creates `~/1MB RAM/Amstrad CPC 6128 1MB.rvm` and adds it to RVM's machine list. It's skipped if RVM already lists a machine with the expansion, and `--no-machine` skips it.

Options: `--machine-dir <folder>` and `--lua-dir <folder>`, as for the M4 installer.

**Uninstalling:**

```
/usr/local/share/lua/5.1/rvm/machine/amstradcpc/devices/mem/ram1mb/install.sh --uninstall
```

**Building it:** `linux/build-linux.sh` (needs gcc). It writes `dist/ram1mb-rvm-linux-<version>.tar.gz`. On a Raspberry Pi the same command builds the arm64 package. To build that one on a PC, use [Zig](https://ziglang.org) as a cross-compiler: `CC="zig cc -target aarch64-linux-gnu.2.28 -s" linux/build-linux.sh`.

## Add it to a machine

In RVM, open a CPC 464/664/6128 and open its devices. Then choose **Add Device → Memory Expansions → 1MB RAM Expansion**.

Or add it to the machine file by hand:

```
devices : {
  {
    class : 'rvm.machine.amstradcpc.devices.mem.ram1mb',
    size : 1024,
    internal : false
  }
}
```

- `size` is 128, 256, 512, 1024, 2048 or 4096 (K). The default is 1024.
- `internal` applies to the CPC 6128: bank 0 is then the 6128's own second 64K. The default is false.

It takes the same device slot as RVM's X-Mem, so a machine has one or the other: the X-Mem has its own RAM and ROMs.

## Options panel

The chip icon on the right of the emulator toolbar opens the options:
- **Size.** 128K to 4MB. Changing it keeps the contents that still fit.
- **The 6128 switch.** It controls whether bank 0 is the 6128's own 64K.

## Test

`test/harness.c` loads the library into a fake RVM machine. The fake machine has RVM's memory layout and does what RVM's CPC 6128 and 464 mapper and gate array do. The harness checks:
- Every bank, mirror and configuration at 4MB, 2MB, 1MB, 512K, 256K and 128K.
- ROMs over the expansion, and writes under them.
- The 6128's own bank, `&7E` ports, saving and restoring the configuration, resizing, and soft and hard reset.
- The CPC 464.
- Given the M4 library and ROM: both devices on one machine, in both attach orders. It checks the M4 ROM at `&C000`, M4 commands, and banks.

Windows (builds the DLL and runs the harness):

```
.\build.ps1 -NoInstall -Test -M4Dll <path to m4rvm.dll> -M4Rom <path to M4ROM.ROM>
```

Linux:

```
gcc -shared -fPIC -fvisibility=hidden -o ram1mb.so src/ram1mb.c
gcc -o harness test/harness.c -ldl
./harness ./ram1mb.so [<path to m4rvm.so> <path to M4ROM.ROM>]
```

In RVM (Linux, together with the M4 Board) it was tested with these checks:
- A BASIC program loaded from the M4's SD card writes and reads all 16 banks.
- At 512K the upper banks mirror.
- At 4MB a BASIC program writes and reads all 256 pages of 16K through the ports `&7F` to `&78`, and the options panel switches between all six sizes.
- The options panel, removing and adding the device, and the session after RVM restarts all work.
