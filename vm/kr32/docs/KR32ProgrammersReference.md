# KR32 Programmer's Reference

This document is the reference for writing, running, and debugging KR32
programs: how an image is built and loaded, the machine a program sees, the
host services and display it can use, the debugger that runs it, and every
instruction the emulator implements.

**ISA revision:** v1, frozen 2026-11-15, revision 1.0b (2026-12-13). The
encodings in §12 and [isa-v1.md](isa-v1.md) are ISA v1; the frozen document is
authoritative where the two differ. `kr32 --version` reports the family trait
`ISA 0.3`, while `include/kr32/version.h` reports `kIsaVersion = "1"` and
`tests/unit/test_version.cpp` checks it against [isa-v1.md](isa-v1.md); §13
records the distinction.

**Tool versions in this tree:** `krc 0.2.0`, `krld 0.2.0`, `kr32 0.3.0`. The
`kr32` command surface is `krcm` CLI surface 2 (`krvm surface 2 (schema 2)`):

```text
krvm surface 2 (schema 2)
kr32 0.3.0 (ISA 0.3, container 1, host ABI 1, debug 1)
```

The repository's root CMake project is `kr 0.2.0`; the release archive is named
from that version and carries the component versions above.

Related documents, each the owner of its subject:

| Subject | Owner |
| --- | --- |
| Instruction encodings, flags, exceptions, control registers, memory map | [isa-v1.md](isa-v1.md) |
| Guest calling convention, data layout, TCB/TLS, exceptions | [abi.md](abi.md); [`krc/docs/abi.md`](../../../krc/docs/abi.md) records that it inherits KR32 |
| `.kr32` object and executable container | [container.md](container.md) |
| Devices, timer, block, console, serial, framebuffer, keyboard, terminal, graphics, IRQs | [devices.md](devices.md) |
| Host syscalls, file sandbox, display routing | [host.md](host.md) |
| Common display binding (SYS 60) and command semantics | [display-abi.md](display-abi.md), [`krcm/docs/display-abi.md`](../../../krcm/docs/display-abi.md) |
| Terminal and graphics-command devices | [terminal.md](terminal.md), [graphics.md](graphics.md) |
| Debug records (`.debug_info`, KDBG `.kdbg`) and `DebugSession` | [debug.md](debug.md), [`krc/docs/symbols.md`](../../../krc/docs/symbols.md) |
| The `dbg` command, window, headless mode and DAP | [`debugger/docs/KRDbgUserGuide.md`](../../../debugger/docs/KRDbgUserGuide.md) (current guide), [`docs/dbg-command.md`](../../../docs/dbg-command.md) (design), [`debugger/docs/dap.md`](../../../debugger/docs/dap.md); [ui.md](ui.md) is the historical KR32-only window design (`gui`/`--os` predate surface 2) |
| Compiler, assembler syntax, linker, libc, templates | [`KrcKrldUserGuide.md`](../../../krc/docs/KrcKrldUserGuide.md) (current); [`krc/docs/krc-user-manual.md`](../../../krc/docs/krc-user-manual.md) is the imported pre-merge manual; [`krc/docs/object.md`](../../../krc/docs/object.md) |
| CLI surface, options, exit policy | [`cli-contract.md`](../../../cli-contract.md) |
| Build, gate and release layout | [`README.md`](../../../README.md), [`migration.md`](../../../migration.md) |
| `--watch`, `--break`, `--watch-page`, `--watch-fp`, trace options | [debug-instruments.md](../debug-instruments.md) |
| Retained KR32OS sources and boot layout | [kr32os/README.md](../kr32os/README.md), [`include/kr32/os/bootinfo.h`](../include/kr32/os/bootinfo.h) |

## Contents

1. [The toolchain](#1-the-toolchain)
2. [Running a program](#2-running-a-program)
3. [Assembly and linking](#3-assembly-and-linking)
4. [C and C++](#4-c-and-c)
5. [Architecture](#5-architecture)
6. [Flags and condition codes](#6-flags-and-condition-codes)
7. [Exceptions, interrupts, and control registers](#7-exceptions-interrupts-and-control-registers)
8. [Memory map](#8-memory-map)
9. [Calling convention](#9-calling-convention)
10. [Host services and display](#10-host-services-and-display)
11. [Programming patterns](#11-programming-patterns)
12. [Instruction reference](#12-instruction-reference)
13. [Implementation notes](#13-implementation-notes)

---

## 1. The toolchain

One repository builds all of it: the three VMs (`kr32`, `kr216`, `kr232`), the
compiler driver `krc`, the linker/assembler `krld`, the shared host layer
`krcm`, and the debugger. `kr32.exe` on Windows and `kr32` on Linux contain the
emulator, the disassembler, the krdbg debugger (window, headless host and DAP
server), and the host services. They do not compile, assemble, or link guest
code; `krc` and `krld`, built from the same tree, do that.

`kr32` runs `.kr32` container images and flat images. The ISA, container, ABI,
devices, display and debug records each have one owner document (table above);
this reference is the entry point for using them together.

### 1.1 Building from source

A Developer PowerShell for VS 18 (Windows) or a WSL/Linux shell is assumed;
`cmake`, `ctest` and the compiler are not on a plain `PATH`. The root presets
configure the whole tree (CMake 3.28 or later, C++20) and need no toolchain
prefix because `krc`, `krld`, `krcm` and the VMs are in-tree targets:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

```sh
cmake --preset linux-gcc-debug
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug
```

`windows-msvc-release` and `linux-gcc-release` build the release configuration;
`linux-clang-debug` and `linux-sanitize` are check configurations. A component
(`krc`, `krcm`, `kr32`) also configures standalone against its exported package.
Build, gate and release procedure are in [README.md](../../../README.md).

Each default build fills a canonical collection of the five executables:

| Configuration | Collection | Contents |
| --- | --- | --- |
| Windows Debug | `bin\debug\` | `krc`, `krld`, `kr32`, `kr216`, `kr232` (`.exe`) |
| Windows Release | `bin\` | the same five |
| Linux Debug | `bin/debug/` | the same five |
| Linux Release | `bin/` | the same five |

The collection also carries `share/krc/sysroot` (the staged target sysroot), so
it is a working toolchain root: `bin\krc`/`bin\krld` build guests when given
`--sysroot=bin/share/krc/sysroot` (the plain compiler does not search
`bin/share/krc/sysroot` itself; a `bin/` collection is not an installed prefix,
whose layout is `<prefix>/share/krc/sysroot`), and `bin\kr32 dbg --load <source>`
finds the toolchain beside the executable.
`KR_BIN_COLLECT=OFF` stops the collection copy (the check builds set it);
`KR_WITH_DEBUGGER=OFF` builds the VMs without the debugger, and `dbg` then
reports that no debugger was built. `bin/` is build output and is not committed.

The Windows executables use the Win32 window layer and need no SDL2. The Linux
VM executables link the SDL2 window layer, so a Linux build needs SDL2 and a
Linux archive user needs the host `libSDL2-2.0.so.0` runtime.

### 1.2 Release layout

`scripts/release.ps1` (Windows) and `scripts/release.sh` (Linux) install a
Release configure into a staged prefix and pack it as one deterministic
`kr-<version>-<platform>.zip` (`windows-x64` or `linux-x64`). The archive layout
built by that script is:

```text
kr-<version>-<platform>/
  bin/                  krc, krld, kr32, kr216, kr232
  include/              host-facing headers (krc, krcm)
  lib/                  host libraries and CMake packages
  share/krc/sysroot/    target headers and staged runtime objects
  share/doc/kr/         README, migration, cli-contract, gaps, dbg-command, the
                        guides and references, LICENSE, notices
```

`SHA256SUMS` is written beside the archive, not inside it.
`scripts/verify-release.ps1` / `.sh` build the archive twice, compare the two
byte for byte, unpack one, check `--version` and `dbg --headless` for all three
VMs, and compile, link and run a guest with the packaged tools and sysroot.
Archives are build output and are not committed.

The next release layout, exercised by the release-layout trial, keeps the host
prefix and adds the guest source trees beside it:

```text
kr/
  bin/                  the five tools
  examples/             portable and target-specific guest examples
  runtime/<target>/     guest runtime sources (crt0, libc, display, fileio, eh)
  kros/<target>/        OS/kernel/BIOS sources and built images
  include/ lib/         host SDK
  share/krc/sysroot/    headers and prebuilt runtime objects
  share/doc/kr/         release documents, including this reference
```

In that layout the debugger's default source root is the installed prefix
(`bin/` beside `share/krc/sysroot/`), so recorded paths such as
`examples/helloworld.cpp`, `runtime/kr32/libc.c` and
`kros/kr232/kernel/kernel.s` resolve without `--source-root` even when the VM is
started from another working directory. In the repository the same sources are
under `krc/examples`, `vm/kr32/examples`, `krc/targets/<target>/runtime` and
`vm/kr32/kr32os` (see [README.md](../../../README.md)).

### 1.3 Command summary

`kr32` has four commands (`vm`, `dis`, `size`, `dbg`); the driver also accepts the
`help` form and the introspection flags before a VM is configured. A command is
required; there is no default `vm` and no bare image form.

| Form | Purpose |
| --- | --- |
| `kr32 vm <image> [options] [-- guest args]` | load and execute a `.kr32` image or a flat image |
| `kr32 dis <image>` | disassemble a raw/flat image from `0x0001_0000` |
| `kr32 size <image>` | print a container's section table, entry, base and type |
| `kr32 dbg [<image>] [options]` | open the debugger, build a source with `--load`, or serve DAP/HTTP with `--dap`/`--http` |
| `kr32 help [<command>]` | print help; `help <command>` narrows it to that command |
| `kr32 --version` | print the family line and the machine version tuple |
| `kr32 --help` (also `-h`) | print the commands and the family option table |
| `kr32 --dump-schema` | print the surface-2 JSON schema (same document from all three VMs) |

Surface 2 has no `version`, `debug`, `gui`, `display`, `dap` or `shell`
commands: `gui` is now `dbg`, `display` is `dbg` or `vm --display`, `dap` is
`dbg --dap`, and `debug` and the shell are gone. `help`, `--help`, `--version`
and `--dump-schema` are handled by the driver before a VM is configured; `help`
and `--help` are the two help spellings.

Exit status follows the family policy: a normal run returns the guest's own
status, the whole 32-bit word (a POSIX host process keeps only its low 8 bits at
process exit); `--max-steps` exhaustion returns `124`; usage errors and host
failures (unreadable image, bad option, failed debugger load) return `125`. The
contract reserves `126` for an unhandled trap; a `kr32 vm` fault that cannot be
delivered halts the core instead, and the runner returns `R0` whole (§2.3).
A guest that itself exits `124`, `125` or `126` is indistinguishable from the
host stop; the contract records that collision.

Diagnostics are one line on stderr, starting with `kr32` (`kr32: unknown
option '...'`, `kr32 vm: cannot open ...`). Results, guest output and
observations go to stdout.

`dis` decodes the file as raw bytes at `0x0001_0000` and does not parse a
`.kr32` container; `size` does parse one. `dbg` is the section-aware
disassembly view. §2.1 and §2.3 give the details.

### 1.4 How a guest image is built

```text
source.c -- krc -c --> source.kr32.kro -- krld --> program.kr32
source.c -- krc -S --> source.kr32.s   -- krld --> program.kr32
source.s ------------------------------ krld --> program.kr32   (assembled by krld)
```

`krc -c` writes a KRO object; `krld` assembles `.s`, links `.kro` objects,
resolves the entry symbol `_start` and writes the image. `krc image` links from
the compiler driver alone. The runtime objects come from the krc sysroot; no
runtime is linked implicitly. The container format is [container.md](container.md);
the exact runtime rules and option list are in
[`KrcKrldUserGuide.md`](../../../krc/docs/KrcKrldUserGuide.md).

A complete KR32 link, run from the root of the next-layout release (or from the
repository with the substitute paths below), uses the staged sysroot objects:

```powershell
$root = (Get-Location).Path
bin\krc.exe -c --target=kr32 --sysroot "$root\share\krc\sysroot" examples\hello.c `
    -o examples\build\kr32\hello.kr32.kro
bin\krld.exe share\krc\sysroot\kr32\lib\crt0.s examples\build\kr32\hello.kr32.kro `
    share\krc\sysroot\kr32\lib\libkrcrt.kro share\krc\sysroot\kr32\lib\display.kro `
    share\krc\sysroot\kr32\lib\display_call.s share\krc\sysroot\kr32\lib\fileio.s `
    share\krc\sysroot\kr32\lib\eh.s -o examples\build\kr32\hello.kr32
```

Create the output directory first (`New-Item -ItemType Directory -Force
examples\build\kr32`; `mkdir -p examples/build/kr32` on a POSIX shell). On Linux
drop `.exe`, use forward slashes and a `\` line continuation. In the repository
the same files are
`vm/kr32/examples/hello.c`, `bin/share/krc/sysroot` (or
`build/<preset>/stage/sysroot`) and `krc/targets/kr32/runtime`. Linking the
sysroot objects alone is enough; the source copies under `runtime/kr32` in the
next layout are for rebuilding those objects.

`krc` needs an explicit `--sysroot` when it is installed or collected away from
the build tree; an in-tree build resolves its staged sysroot automatically. A
relative source path such as `examples\hello.c` is recorded in the debug records
as given; pass `--source-root <root>` when the source lies outside the working
directory and debug paths should be relative to a root.

The test suite does not run a compiler command line: `vm/kr32/tests/CMakeLists.txt`
builds its images with `kr32_krc_image` (`vm/kr32/tools/krc_image`), which calls
the in-tree `krc::toolchain`. The krc test images and `krc image` use the same
linker.

---

## 2. Running a program

### 2.1 Invoking `kr32`

Run from the repository or release root; `bin\kr32.exe` is the Debug or Release
collection binary:

```powershell
$KR32 = ".\bin\kr32.exe"
& $KR32 --version
& $KR32 vm examples\build\kr32\hello.kr32 --display null
& $KR32 size examples\build\kr32\hello.kr32
```

```sh
./bin/kr32 --version
./bin/kr32 vm examples/build/kr32/hello.kr32 --display null
```

The file's own header decides how it is loaded, not its name:

- A file beginning with the container magic `K32\0` is read as a `.kr32`
  container. An executable is loaded at its linked addresses, `PC` is set to its
  entry point, and `.bss` is zeroed. A relocatable object is rejected with
  `input is a relocatable object, not an executable`.
- Anything else is a flat image, copied to `--base` (default `0x0001_0000`) and
  executed from there. `--flat` forces this path even when the file starts with
  the container magic.

This is not an assembler. A `.s`, `.asm` or `.c` file passed to `vm` is loaded
as bytes; build it first (§1.4). `kr32 dis` always decodes its input as raw
bytes at `0x0001_0000`, so on a `.kr32` container it decodes the header as
instructions; link a flat copy with `krld --flat` or use the debugger's
disassembly view. `size` requires a container.

`--` ends option parsing; every word after it is a guest argument. `--arg` no
longer exists. For example:

```powershell
& $KR32 vm examples\build\kr32\hello.kr32 --display null -- one "two words"
```

### 2.2 Startup state

Before the first instruction the runner establishes the following, for flat
images and `.kr32` executables alike:

| Item | Value |
| --- | --- |
| `PC` | `--base` for a flat image, the container entry for a `.kr32` |
| `SP` | top of RAM, 16-byte aligned, minus the `argc`/`argv` block; `SP` points at the pointer array |
| `R0` | `argc`, including the program name |
| `R1` | `argv`: `argc` pointers followed by a null pointer; the strings follow at higher addresses; `argv[0]` is `program` for a `vm` run |
| `FLAGS` | `K` set, `I` clear — the program starts in kernel mode with interrupts off |
| `F0..F15`, `T0..T15`, `R2..R15` | zero, except `R11` below |
| `R11` | the thread pointer (TCB) when the image has a `.tls` section; otherwise 0. The loader places the TCB at RAM top minus 1 KiB and copies the `.tls` template to `TP + 32` |
| paging | off (`MCTL.PGE` clear, `PTBR` 0) |
| `TSP` | zero at reset; C startup (`crt0.s`) sets it to `__stack_limit` before `main` |

The pointer array begins at `SP` and the strings follow it at higher addresses,
all below the original stack top. A program that does not want the arguments can
ignore `R0`/`R1` and use `SP` normally. `SYSCALL #42` and `#43` return only the
guest arguments after `--` and exclude the program name.

Because paging is off and `FLAGS.K` is set, a flat image runs as a flat machine
test, not as a user process under an OS. It can use `HALT`, `RDCR`, and `WRCR`
without a kernel, but it cannot reach the device window until it programs the
page tables itself (§8.4).

### 2.3 Output and exit status

A run prints guest output as it is produced, then the stop report. For the
`hello` image built in §1.4:

```text
Hello, KR32!
R0=0x00000000 R1=0x08000000 R2=0x00000000 R3=0x00000000 R4=0x00000000 R5=0x00000000 R6=0x00000000 R7=0x00000000
R8=0x00000000 R9=0x00000000 R10=0x00000000 R11=0x00000000 R12=0x00000000 R13=0x0001EE31 R14=0x00000000 R15=0x00000000
PC=0x00010028 SP=0x0800FFF0 FLAGS=0x00000025 ticks=267
HALTED exit=0
display: text 800x630 hash 7067493c17de834d
```

Addresses, register values and the tick count depend on the image and link; the
line shapes do not.

| Line | Meaning |
| --- | --- |
| guest text | bytes the guest wrote, as produced; `SYSCALL #33` echoes them to stdout and writes the common DISPLAY grid (§4.2) |
| `R0=...` .. `R15=...` | the sixteen GPRs in hexadecimal, two lines |
| `PC=... SP=... FLAGS=... ticks=...` | current PC, SP and FLAGS in hexadecimal; `ticks` is decimal and counts retiring/halting instructions |
| `HALTED exit=N` | the core halted; `N` is the exit code |
| `LIMIT after N steps` | `--max-steps` was reached without a halt; the run returns `124` |
| `FAULT ...` | a fault report: access, vector, PC, address, code, the instruction, registers and call stack (see below) |
| `display: text WxH hash H` | the presented text grid or committed framebuffer and its hash; printed when presentation is active, including `--display null` |

The exit code is the value passed to `SYSCALL #32` if one was made, otherwise
the whole `R0` word at `HALT`. `crt0.s` ends with `HALT` after `main` returns, so a C
program's exit status is `main`'s return value.

A fault is delivered through the guest's vector table, so a program with a
handler continues. A program with no vector table (`VTBR` is zero, so the table
is unmapped) cannot deliver the fault, cannot deliver the double fault, and
halts: the runner prints the `FAULT` report for the origin fault, the register
report, and `HALTED exit=N` where `N` is the whole `R0` word. That is not a forced `1`
and not the family `126` trap status: a fault that leaves `R0` at 0 reports
`HALTED exit=0`, and one reached with `R0=1` reports `HALTED exit=1`. Run with
`--trace` (or `--trace-fault`, `--trace-tail`) to see where it went.

`--trace` prints `0xPC: 0xWORD` before each instruction; `--trace-fault` prints
one line per delivered non-interrupt fault; `--trace-tail` prints the last
instruction addresses when the machine halts. `--break`, `--watch`,
`--watch-page`, `--watch-fp`, `--trace-leave` and `--trace-sp` are described in
[debug-instruments.md](../debug-instruments.md).

Observations are opt-in and go to stdout: `--dump display` prints the MMIO
terminal grid under `transcript:` and the common display grid under `display:`;
`--dump frame-hash` prints `frame <16 hex>` for the MMIO framebuffer;
`--dump disassembly` prints the raw listing at `--base` and exits without
running. `--screenshot <path>` writes a binary PPM (P6) of the presented
content; without `--display` it implies a headless run. `--stats` adds a
`ticks=N` line and the driver's
`stats: instructions=... cycles=... traps=... steps=...` line after the report;
in this build the kr32 runner fills `cycles` and `steps`, and prints `0` for
`instructions` and `traps`.

Guest output and the display summary stay on stdout. With `--console`, the
register report, `HALTED`, `FAULT`, `LIMIT` and host diagnostics move to stderr;
the guest stream remains stdout.

### 2.4 `vm` options

Options may appear in any order after the command; `--` ends them. Defaults and
per-VM support are what `kr32 --help` and `kr32 --dump-schema` print.

| Option | Default | Meaning |
| --- | --- | --- |
| `--base <addr>` | `0x0001_0000` | load address and initial `PC` for a flat image |
| `--flat` | off | load raw bytes even when the file begins with `K32\0` |
| `--ram <size>` | 128M | RAM size (K/M/G suffix); capped at the ROM base |
| `--max-steps <n>` | 0 | instruction budget; `0` runs until the machine stops; `124` on exhaustion |
| `--trace` | off | print `0xPC: 0xWORD` before each instruction |
| `--symbols <path>` | none | symbol file for fault labels; overrides the image's own debug info; a file with no function symbols is an error |
| `--stats` | off | print `ticks=` and the family `stats:` line |
| `--break <addr>` | none | stop at an address and dump registers and stack |
| `--break-max <n>` | 1 | allow n hits before stopping |
| `--watch <addr>` | none | print every change to a word |
| `--watch-page <addr>` | none | print every changed word in a 4 KiB page |
| `--watch-fp` | off | print every frame-pointer change |
| `--trace-tail`, `--trace-leave`, `--trace-sp`, `--trace-fault` | off | the kr32 trace instruments |
| `--console` | off | SYS 34 reads stdin when `--console-input` is exhausted; stop report and diagnostics go to stderr |
| `--console-input <text>` / `--console-inputfile <path>` | none | text `SYSCALL #34` consumes; a file's CRLF becomes LF |
| `--serial-input <text>` / `--serial-inputfile <path>` | none | bytes preloaded into the serial tty RX queue |
| `--display-input <text>` / `--display-inputfile <path>` | none | text for the common display line editor and keyboard events |
| `--keyboard-input <text>` / `--keyboard-inputfile <path>` | none | keyboard FIFO events |
| `--display [auto\|window\|null]` | `window` | window, auto content selection, or no window |
| `--display-source [auto\|framebuffer]` | `auto` | presented content; `text` is not accepted on kr32 |
| `--display-font-scale <percent>` | 130 | 50..200; sizes the text presentation; out of range is a usage error |
| `--screenshot <path>` | none | write a P6 PPM of the presented content; implies headless when `--display` is omitted |
| `--dump <kind>` (repeatable) | none | `display`, `disassembly`, `frame-hash` |
| `--fs-root <path>` | `.` | sandbox root for guest file paths |
| `--fs-quota <size>` | 1M | cap on total bytes written through host calls |
| `--fs-read-only` | off | reject guest writes and write-opens |

`--user` and `--fs-disable` are not applicable to kr32 and report a named
error. `--display null` disables the window, not the common display device:
`display_*` calls and `--dump display` still work, and the display summary is
still printed. `--base` does not move the stack: the initial `SP` is the top of
RAM. The linker's `__stack_top`/`__stack_limit` stay at
`0x0801_0000`/`0x0800_0000` whatever `--ram` says, so use the default RAM for
compiled programs unless you intend to move the machine's stack (§8.2). Keep the
image well below `RAM base + RAM size`.

### 2.5 The debugger command: `dbg`

`kr32 dbg <image>` opens the krdbg window on a `.kr32` executable. The debugger
is hosted by the VM executable itself; the release archive has no separate
debugger binary. The current window, panels and controls are documented in
[`debugger/docs/KRDbgUserGuide.md`](../../../debugger/docs/KRDbgUserGuide.md);
[ui.md](ui.md) is the historical KR32-only window design (`kr32 gui` and `--os`
predate surface 2 and the shared debugger).

`kr32 dbg --load <source>` builds the source for kr32 and loads the result. It
uses the toolchain beside the executable (`bin/krc`, `bin/krld`,
`share/krc/sysroot`) unless `--toolchain <prefix>` names another. An image and
`--load` are mutually exclusive:

```text
kr32: dbg takes an image or --load, not both
```

| Option | Default | Meaning |
| --- | --- | --- |
| `--load <path>` | none | build and load a source (C, C++, or assembly) for kr32 |
| `--toolchain <dir>` | beside the executable | toolchain prefix for `--load` |
| `--source-root <dir>` | collection/prefix root, else checkout root | root for recorded source paths |
| `--break-line <n>` | 0 | add a line breakpoint on the initial source |
| `--run <n>` | 0 | run up to n instructions before the first render |
| `--frames <n>` | 0 | stop the window after n rendered frames; 0 = until closed |
| `--headless` | off | render without a window and exit |
| `--no-stop-at-main` | off | do not run to `main` before the first stop |
| `--print-status` | off | print `status: ...` at the headless stop |
| `--dap` | off | serve DAP over stdio instead of opening the window |
| `--http <port>` | none | serve the loopback HTTP debug API on port 0 = ephemeral |
| `--no-viewer` | off | with `--http`, suppress the passive output-only viewer |
| `--http-allow-writes` | off | with `--http`, enable `POST /v1/memory/write` |

`kr32 dbg <image> --headless --frames 1` renders one frame and prints
`frame hash <hash> 1440x900`; `--print-status` adds `status: paused at <pc>`.
`--headless` prints a frame hash and does not write an image file; use
`vm --screenshot` for the guest's presented frame. The default source root is
the collection/prefix root owning the executable (`bin/`, `bin/debug/`, or an
installed prefix with `bin/` beside `share/krc/sysroot/`); a tree-built
`krdbg_demo` defaults to the checkout root. `--source-root` overrides it. Help
and `--dump-schema` print `--source-root` as `default: collection/prefix root`.

A debug session's exit status is 0 for a normal session (window closed,
`--frames` reached, DAP disconnect), and 125 for an unreadable image, a failed
source build or a failed load; the guest's own status is not the debug session's
status. `dbg` input is interactive (the window or its DISPLAY tab): the CLI
scripted input options belong to `vm` ([display-abi.md](display-abi.md) §8).
For the vectors the debug adapter serves itself, see §10.5.

`--dap` serves the Debug Adapter Protocol over stdio: `Content-Length`-framed
JSON on stdin/stdout, no window and no frame rendering, with settings and
diagnostics on stderr. A `launch` request may name `program`, `source` or
`project`; an `attach` uses the image loaded on the command line. Supported
requests include `initialize`, `launch`/`attach`, `setBreakpoints`,
`configurationDone`, `threads`, `stackTrace`, `scopes`, `variables`, `source`,
`evaluate`, `readMemory`, `continue`, `next`/`stepIn`/`stepOut`, `disconnect`
and `terminate`; `pause` is refused because the transport is synchronous. The
protocol and its limits are documented in
[`debugger/docs/dap.md`](../../../debugger/docs/dap.md); the flag is accepted by
`kr32`, `kr216` and `kr232`, and that document records the verified request set.
VS Code cannot spawn a stdio adapter from `launch.json` alone and needs a small
extension descriptor or `debugServer`; see that document.

### 2.6 KR32OS sources and images

The retained KR32OS (BIOS, kernel, libc, user programs) sources are under
`vm/kr32/kr32os/` (next layout: `kros/kr32/`). The root configure does not build
or embed them, and `kr32` has no OS/BIOS boot command and `dbg` has no OS mode:
a VM run loads only the image you pass. The retained images are not a `kr32 vm`
startup state.

The OS can be built standalone. `vm/kr32/kr32os/build.ps1` (Windows) and
`build.sh` (WSL/Linux) drive `krc` to write `bios.bin`/`kernel.bin` (flat),
`bios.kr32`/`kernel.kr32` (containers), `.sym` sidecars and `kernel.meta` under
`kr32os/build/<host>/`; pass `-Krc <path>` or set `KRC`. The boot layout those
images use is in §8.3. The proposed next release layout ships built images under
`kros/<target>/images/` and the sources beside them, but no command in this tree
boots them. See [kr32os/README.md](../kr32os/README.md).

---

## 3. Assembly and linking

Assembly and linking are not part of `kr32`; the built-in 0.2.0 assembler and
linker are gone. `krld` assembles `.s` sources (including the runtime startup)
and links `.kro` objects into the `.kr32` image; `krc` emits the assembly and
`krc image` links from the compiler driver. The source format, directives,
aliases, relocation rules and linker options are owned by
[`KrcKrldUserGuide.md`](../../../krc/docs/KrcKrldUserGuide.md); the
container is [container.md](container.md).

### 3.1 What the machine, disassembler and assembler each accept

The emulator decodes and executes the full ISA v1, and `kr32 dis` prints every
instruction in §12. The krc `kr32` assembler accepts a subset; a mnemonic it
does not know fails at link time with
`KR32 assembler: line N: unsupported instruction '...'`. In this tree the
assembler accepts:

- data movement and addressing: `MOV`, `LOAD`/`LOAD8U`/`LOAD8S`/`LOAD16U`/
  `LOAD16S`/`STORE`/`STORE8`/`STORE16`, `LEA`, `LL`, `SC`, `FLOAD.W`/`.D`,
  `FSTORE.W`/`.D`;
- integer ALU: `ADD`, `SUB`, `CMP`, `MUL`, `MULH`, `MULHU`, `DIV`, `DIVS`, `MOD`,
  `MODS`, `SLT`, `SLTU`, `AND`, `OR`, `XOR`, `NOT`, `NEG`;
- shifts `SHL`, `SHR`, `SAR` (not `ROL`/`ROR`);
- `PUSH`, `POP`, `PUSHR`, `POPR`, `ADJSP`, `SETSP`, `CALL`, `RET`, `JMP`, and the
  condition aliases `JZ`, `JNZ`, `JCS`, `JNC`/`JCC`, `JMI`, `JPL`, `JVS`,
  `JVC`, `JHI`, `JLS`, `JGE`, `JLT`, `JGT`, `JLE` (not `JCOND` or `JNE`);
- system: `SYSCALL`, `RDCR`, `WRCR`, `BRK`, `IRET`, `HALT`, `FENCE`, `WRSP`
  (not `INT` or `RDSP`);
- FP: `FADD`, `FSUB`, `FMUL`, `FDIV` in `.S`/`.D` form, `FEQ`/`FLT`/`FLE`,
  `FCVT.*`, `FMV.W.X`, `FMV.X.W` (not `FSQRT`, `FMIN`, `FMAX`, `FABS`, `FNEG`,
  `FMOV`);
- matrix/tile: `MMUL`, `MMAC`, `MVEC`, `MTRANS`, `VDOT`, `MPUSH`, `MPOP`, `MDROP`,
  `MLOAD`, `MSTORE`, `VLOAD`, `VSTORE`.

Not accepted by the assembler: `ROL`/`ROR`; `INT`; `RDSP`; `PUSHFP`/`POPFP`;
`BSWAP`, `BFX`/`BFI`, `CLZ`/`CTZ`/`POPCNT`; the indexed `LOADX`-family
mnemonics and any `[Rs1 + Ri + disp]` syntax; `JCOND`/`JNE`; and the FP
operations listed above. The machine implements all of these and the
disassembler prints them. Emit an unsupported instruction as a `.word` (or
`.long`) in the `.s` file, in little-endian order, from the encodings in
[isa-v1.md](isa-v1.md) §12; the verified words in §12.16 are a starting set.

The assembler takes stores destination-first: `STORE [addr], Rs`,
`FSTORE.W [addr], Fs`, `MSTORE [addr], Td`; the `Rd` field still carries the
data register. The mnemonics and operand forms in §12 are what the disassembler
prints; the assembler accepts the subset above, spells condition 3 `JNC` or
`JCC` and condition 1 `JNZ`, and has no `*X` mnemonics.

A flat image is a byte-for-byte copy of a file at `--base`. To run hand-written
assembly, assemble/link it to a container with `krld` and run that; passing the
`.s` file to `vm` loads the text as instructions.

## 4. C and C++

`krc` compiles C11 (the default) and C++17 for KR32; `krld` links the result
against the runtime and libc in the krc sysroot. `printf`, `malloc`, the string
routines, `operator new`/`delete`, exceptions, RTTI and `long long` are KR32
code running on KR32 instructions. `-O2` is the default; `-O0`, `-O1` and
`-Os` are available. The language surface, headers, optimization switch, C++
gaps and link recipes are owned by
[`KrcKrldUserGuide.md`](../../../krc/docs/KrcKrldUserGuide.md); this
section covers what the VM adds.

### 4.1 Program arguments

`vm` builds `argc`/`argv` from the guest arguments after `--`: at entry
`R0 = argc` includes the program name (`argv[0]` is the literal `program`), and
`R1` points at the `argc` pointers followed by a null pointer. `SYSCALL #42`
(count) and `#43` (copy one into a buffer) return only the guest arguments,
excluding the program name. `--arg` is gone; use `--`.

```powershell
& $KR32 vm examples\build\kr32\hello.kr32 --display null -- one "two words"
```

`argv[1]` is `one` and `argv[2]` is `two words`; SYS 42 returns 2. See
[host.md](host.md) for #43's buffer and size rules.

### 4.2 Standard I/O, the display and sleep

**Current common stdio contract (ADR 0091).** The C runtime provides real
`stdin`/`stdout`/`stderr` `FILE` objects for descriptors 0/1/2. `printf` is
`fprintf(stdout)`, and `puts`, `putchar`, `putc(stdout)`, `fputs` and
`fwrite(stdout)` all use that same stdout stream. By default stdout and stderr
both reach the common DISPLAY text grid as separate logical streams. A normal
`kr32 vm` run mirrors stdout bytes bound for the display to host stdout and
stderr bytes bound for the display to host stderr; `dbg`, DAP and HTTP never
host-mirror guest stdio. Redirecting a standard stream with `freopen` changes
its destination, and only display-bound bytes are mirrored. Direct
`display_putc`/`display_puts` writes appear on the DISPLAY only and never use
stdout/stderr. The legacy `SYSCALL #33` entry still writes the DISPLAY and
mirrors to host stdout on a normal `vm` run, but the C `putchar`/`printf`
runtime no longer uses it.

`getchar` and the other C stdin functions read the common DISPLAY line editor
(`SYS 60` `READ_LINE`), not `SYSCALL #34`; script them with `--display-input` /
`--display-inputfile` or type in the window. `--console-input` feeds only
`SYSCALL #34`, and `--console` lets SYS 34 read stdin; neither changes C
`getchar`. A headless program that blocks in `getchar` with no script waits for
input that cannot arrive; pass an explicit empty script (`--display-input ""`)
for end of input.

`sleep(unsigned long milliseconds)` is a krc extension declared in `<stdlib.h>`
and implemented by `SYSCALL #64` on KR32; `<unistd.h>` and the POSIX
seconds-sleep are not provided. See [host.md](host.md) and
[display-abi.md](display-abi.md); [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md)
covers the sysroot and runtime layout.

### 4.3 The C heap and `_heapwalk`

`malloc`, `calloc`, `realloc` and `free` are the shared family heap
(`krc/targets/common/runtime/heap.inc`, also used by KR216 and KR232). The heap
is the region from `__heap_start` (the end of the loaded image, 8-byte aligned by
the linker) to `__heap_end` (`0x0800_0000`, the stack limit); see §8.2 for the
layout. Every block, allocated or free, starts with an eight-byte
`{size, next}` header (a 32-bit payload size and a 32-bit next pointer); requests
round up to 8 bytes, so returned pointers are 8-byte aligned. The free list is a
single linked list kept in address order. `malloc` is first-fit: it splits a free
block when the remainder can hold another header plus one aligned payload, with
the remainder becoming a free block at the split address, and otherwise uses the
whole block; when no free block fits it carves a fresh block from the bump
cursor. `free(NULL)` is a no-op; `free` inserts the block in address order,
merges it with a physically adjacent free predecessor and successor, and returns
a merged block that reaches the bump cursor to the top of the heap. There is no
previous pointer, footer or boundary tag: `free` is O(n) in the number of free
blocks, and the heap is not compacted, so external fragmentation can still refuse
a request that would fit after moving live blocks. The base is not a fixed
address: an image whose `.text` grows above `0x0010_0000` moves `__heap_start`
with it and allocations cannot land on the program.

Overflow guards stay in the target's word: on KR32 `malloc` refuses a request
above `0xFFFF_FFF8` whose rounding would wrap, and any request that does not fit
before `__heap_end` returns null; `calloc` refuses a `count * size` product that
does not fit 32 bits. `calloc` clears blocks above 32 bytes through the family
`memset` hypercall (`SYS 61`) and uses the byte loop at or below it. `realloc`
allocates a replacement, copies the smaller of the old recorded size and the new
request, frees the old block, and returns null without freeing the original when
the replacement cannot be obtained; `realloc(pointer, 0)` allocates a zero-size
block, copies nothing, frees the old block and returns the new non-null pointer.

`<stdlib.h>` declares `struct heap_info` and `int _heapwalk(struct heap_info *)`
on all three targets. `_heapwalk` returns 0, or -1 for a null pointer, and fills:
`heap_start` and `heap_limit` from `__heap_start`/`__heap_end`; `total_bytes`,
their difference (0 if an overfull image put the limit below the start);
`top_bytes`, the unallocated region from the bump cursor (or the start before the
first allocation) to `heap_limit`; and the free-list fields `free_blocks`,
`free_bytes` (the sum of free payload sizes), `smallest_free`, `largest_free` and
`average_free` (the integer mean). The free-list fields describe the list only:
a block that coalesces into the bump cursor leaves the list and appears in
`top_bytes` instead, so freeing every allocation reports an empty list and the
whole top region unallocated. All free fields are 0 when the list is empty.
`_heapwalk` walks the list without validating it.

## 5. Architecture

### 5.1 Machine state

| State | Width | Count | Notes |
| --- | --- | --- | --- |
| `R0..R15` | 32 | 16 | general registers; no hard-wired zero register |
| `F0..F15` | 64 | 16 | scalar FP registers; `float` in bits 31..0, `double` in all 64 |
| `T0..T15` | 512 (4x4 `f32`) | 16 | row-major tiles, 16 floats each |
| `PC` | 32 | 1 | address of the next instruction; must be 4-byte aligned |
| `SP` | 32 | 1 | stack pointer, grows down |
| `TSP` | 32 | 1 | transform stack pointer, grows down, 64-byte aligned |
| `FLAGS` | 32 | 1 | status and mode bits (§6) |
| `CR0..CR15` | 32 | 16 | control registers, kernel access only (§7.3) |

`SP` is not a general register. Read it with `LEA Rd, [SP]`; write it with
`SETSP Rs` or `ADJSP #imm`. `PC` is readable only as `LEA Rd, [PC + disp]` and
writable only by a branch. `TSP` is read and written with `RDSP`/`WRSP` and is
user-accessible.

Registers are not implicitly preserved. A callee saves what it uses (§9).

### 5.2 Datapath

The instructions fall into six execution classes:

| Class | Data path | Instructions |
| --- | --- | --- |
| Integer ALU | `Rd ← f(Rs1, x)` where `x` is `Rs2` or an immediate | arithmetic, logic, shifts, `SLT`, `SLTU` |
| Byte/bit | `Rd ← f(Rs1)` | the `0x62` escape |
| Memory | `Rd ↔ mem[ea]` | `LOAD*`, `STORE*`, `LEA`, `LL`, `SC` |
| Control | `PC ← target` | `JMP`, `JCOND`, `CALL`, `RET`, `IRET`, `HALT` |
| FP | `Fd ← f(Fs1, Fs2)` | the `0x60` escape |
| Tile | `Td ← f(Ta, Tb)` | the `0x61` escape |

The tile unit operates on one 4x4 `f32` tile at a time: four rows of four
floats, row-major, 64 bytes. `MMUL`/`MMAC`/`MVEC` accumulate with fused
multiply-add and round to nearest even.

### 5.3 Instruction encoding

Instructions are 4 or 8 bytes, little-endian, and one word is always the base
word:

| Bits | Field | Meaning |
| --- | --- | --- |
| 31..25 | opcode | 7 bits, §12.15 |
| 24..21 | `Rd` | destination, or the data register for stores |
| 20..17 | `Rs1` | first source, base register, or branch register |
| 16..13 | field | second source register, addressing mode, condition, or width-1 |
| 12 | `E` | a 32-bit extension word follows; the instruction is 8 bytes |
| 11 | `L` | the payload is a literal, not a register number |
| 10..0 | inline | signed 11-bit payload |

Rules:

1. `E = 1` makes the instruction 8 bytes and the next word the payload. The
   inline field is ignored, except that `MLOAD`/`MSTORE` require it to be zero.
2. `E = 0` makes the payload the inline field sign-extended from 11 bits.
3. `L = 1` means the payload is an immediate, address, or displacement.
   `L = 0` means bits 16..13 name a register. `FLOAD`/`FSTORE` and
   `MLOAD`/`MSTORE` reuse `L` as a width selector.
4. At most one extension word; chained extensions do not exist.
5. A reserved opcode, or a reserved addressing mode for a memory instruction,
   raises `#UD`. It is never executed as a no-op.
6. A branch target that is not 4-byte aligned raises `#ALIGN` when the branch
   is taken (§12.7).

The payload as the machine sees it (`payload()` in `machine.cpp`) is the
extension word when `E = 1` and the sign-extended inline field otherwise. A
displacement or immediate therefore has the same meaning in both forms; only
its width changes.

### 5.4 Execution model

One step:

1. If the core is halted, stop.
2. If `FLAGS.I` is set and a pending line matches `IRQ & ~IMR`, deliver the
   interrupt for the lowest such line and continue with the next step.
3. If `PC` is not 4-byte aligned, raise `#ALIGN`.
4. Fetch the base word at `PC`; if `E` is set, fetch the next word too. A fetch
   fault is delivered.
5. Decode. An invalid opcode raises `#UD` with `PC` unchanged.
6. Execute. A retiring instruction sets `PC` to the next instruction, `next_pc`
   or a branch target.
7. Count one tick per retiring or halting instruction; tick attached devices.

`ticks` in the trailer is that count. It is deterministic: the same program
takes the same number of ticks on every host.

There is no instruction cache, no branch predictor, and no speculative state, so
a fault is precise: memory faults leave `PC` at the faulting instruction, and
the saved frame for a fault points at the instruction to retry.

### 5.5 Endianness and data

The machine is little-endian. A 32-bit load is `b0 | b1<<8 | b2<<16 | b3<<24`.
Byte and halfword loads zero- or sign-extend into the full 32-bit register.
`float` occupies the low 32 bits of an FPR with bits 63..32 cleared; `double`
uses all 64 bits. `FLOAD.W`, `FCVT.S.*`, and `FMV.W.X` clear the upper half.

---

## 6. Flags and condition codes

| Bit | Name | Meaning |
| --- | --- | --- |
| 0 | `Z` | the result was zero |
| 1 | `N` | result bit 31 is set |
| 2 | `C` | carry out, or "no borrow" for a subtraction |
| 3 | `V` | signed overflow |
| 4 | `I` | interrupts enabled |
| 5 | `K` | kernel mode |
| 6..31 | — | reserved; read as zero, ignored on write |

`MODE` is `FLAGS.K` and `IE` is `FLAGS.I`; there is one copy. `C` on subtraction
means *no borrow* (`left >= right`), so `JCS` after `CMP` means "unsigned
greater or equal".

| Code | Mnemonic | Name | Test |
| --- | --- | --- | --- |
| 0 | `JZ` | equal / zero | `Z = 1` |
| 1 | `JNZ`, `JNE` | not equal | `Z = 0` |
| 2 | `JCS` | carry set | `C = 1` |
| 3 | `JNC` | carry clear | `C = 0` |
| 4 | `JMI` | minus | `N = 1` |
| 5 | `JPL` | plus | `N = 0` |
| 6 | `JVS` | overflow set | `V = 1` |
| 7 | `JVC` | overflow clear | `V = 0` |
| 8 | `JHI` | unsigned higher | `C = 1 and Z = 0` |
| 9 | `JLS` | unsigned lower or same | `C = 0 or Z = 1` |
| 10 | `JGE` | signed greater or equal | `N = V` |
| 11 | `JLT` | signed less than | `N != V` |
| 12 | `JGT` | signed greater than | `Z = 0 and N = V` |
| 13 | `JLE` | signed less or equal | `Z = 1 or N != V` |
| 14 | — | always (`JCOND` only) | true |
| 15 | — | never (`JCOND` only) | false |

There is no mnemonic for codes 14 and 15; the disassembler prints them as `JMP`
and `J??`.

The krc `kr32` assembler accepts the `JZ`..`JLE` aliases above (condition 3 also
as `JCC`), not `JCOND` or `JNE`; the disassembler prints the alias for the
condition. See §3.1 for the full assembler coverage.

Test the flags after `CMP`, `SUB`, `ADD`, `AND`, `SLT`, or a shift. `CMP` sets
the same flags as `SUB` and writes no destination.

---

## 7. Exceptions, interrupts, and control registers

### 7.1 Vectors

| Vector | Source |
| --- | --- |
| 0 | reserved |
| 1 | `#UD` — invalid opcode or reserved addressing mode |
| 2 | `#DIV0` — integer divide or remainder by zero |
| 3 | `#BRK` — the `BRK` instruction |
| 4 | `#PF` — page fault |
| 5 | `#GP` — general protection |
| 6 | `#ALIGN` — alignment fault |
| 7 | `#DF` — double fault |
| 8..15 | reserved |
| 16..31 | hardware interrupt lines 0..15 |
| 32..255 | software `INT` and `SYSCALL` |

The vector table is 256 entries of 32-bit handler addresses at `VTBR`. `VTBR`
must be 4-byte aligned. `ESR` records the vector of the most recent delivery.

### 7.2 Delivery and return

Delivery, in order:

1. If the core is in user mode (`K = 0`), switch `SP` to `KSP`.
2. Set `K`, so the handler runs in kernel mode.
3. Push the error code, the saved `SP`, the saved `FLAGS`, and the victim `PC`.
4. Clear `I`, so the handler is not interrupted.
5. Load `PC` from `[VTBR + vector * 4]`; the handler address must be 4-byte
   aligned.

After the pushes the frame at the new `SP` is:

| Offset | Contents |
| --- | --- |
| `[SP + 0]` | victim `PC` |
| `[SP + 4]` | saved `FLAGS` |
| `[SP + 8]` | saved `SP` |
| `[SP + 12]` | error code |

`IRET` reverses it: it reads `PC`, `FLAGS`, `SP`, and the error code from the
frame, restores all three registers, and discards the error code. `IRET` is
kernel-only; in user mode it raises `#GP`. It checks only that the restored
`PC` is 4-byte aligned.

The victim `PC` depends on the cause:

| Cause | Saved `PC` | `IRET` resumes |
| --- | --- | --- |
| `#UD`, `#DIV0`, `#GP`, `#ALIGN`, `#PF` | the faulting instruction | retries it |
| `#BRK`, `INT`, `SYSCALL` | the following instruction | continues after it |
| hardware interrupt | the instruction not yet executed | executes it |

A fault during delivery makes the core attempt vector 7; if that also fails the
core halts.

### 7.3 Control registers

| CR | Name | Access | Purpose |
| --- | --- | --- | --- |
| 0 | `IE` | read/write | interrupt enable; reads `FLAGS.I` |
| 1 | `IMR` | read/write | hardware interrupt mask, bits 0..15 |
| 2 | `IRQ` | read/write | pending/active interrupt bitmap, bits 0..15 |
| 3 | `VTBR` | read/write | base of the 256-entry vector table; 4-byte aligned |
| 4 | `PRIV` | read-only | reads `FLAGS.K` |
| 5 | `ESR` | read/write | vector of the most recent delivery |
| 6 | `KSP` | read/write | kernel stack pointer |
| 7 | `MISC` | read-only | reserved; reads zero |
| 8 | `PTBR` | read/write | physical base of the page directory; 4 KiB aligned |
| 9 | `FAR` | read/write | fault address |
| 10 | `MCTL` | read/write | bit 0 `PGE` paging enable, bit 1 `WP` kernel write-protect |
| 11 | `COREID` | read-only | core index, 0-based |
| 12..15 | — | — | access raises `#GP` |

`RDCR`/`WRCR` are kernel-only. Writing `PRIV`, `MISC`, or `COREID` raises
`#GP`; so does a value that violates the alignment or reserved-bit rules for
`VTBR`, `PTBR`, or `MCTL`. For `WRCR` the data comes from the `Rd` field and
the register number from the `field` bits; the assembly order is
`WRCR CRn, Rs`.

---

## 8. Memory map

### 8.1 Physical map

| Range | Region | Size | Access |
| --- | --- | --- | --- |
| `0x0000_0000..0x0000_FFFF` | guard region, never backed | 64 KiB | with paging off, any access is `#GP` |
| `0x0001_0000..0x0800_FFFF` | RAM (default) | 128 MiB | read, write, execute |
| `0x0801_0000..0xFBFF_FFFF` | unbacked gap | — | `#GP` |
| `0xFC00_0000..0xFDFF_FFFF` | framebuffer VRAM aperture | 32 MiB | through the device bus |
| `0xFE00_0000..0xFFEF_FFFF` | unbacked gap | — | `#GP` |
| `0xFFF0_0000..0xFFFE_FFFF` | MMIO window | 960 KiB | through the device bus |
| `0xFFFF_0000..0xFFFF_FFFF` | ROM | 64 KiB | read and execute; stores are `#GP` |

RAM starts at `0x0001_0000` and grows upward. `--ram` changes its extent, capped
at the ROM base; keep the default unless a test needs a different size. The
default 128 MiB ends at `0x0800_FFFF`, so the default stack top is
`0x0801_0000`. The linker's `__stack_top`/`__stack_limit`/`__heap_end` are fixed
for this layout and do not follow `--ram` (§8.2), so a compiled program expects
the default.

ROM holds 64 KiB at `0xFFFF_0000`. The machine's reset reads the word there as
its initial `PC`; the `vm` runner overrides `PC` with `--base` (flat) or the
container entry. No command loads the retained BIOS into ROM.

### 8.2 Layout of a linked program

`krld` places allocatable sections from `--base` in type-rank order: `.text`
(and the per-function `.text.<symbol>` sections the krc backend emits, sorted by
name), `.rodata`, `.data`, `.bss`, then the remaining allocated section types
(`.cpp_except`, `.init_array`, `.fini_array`, `.tls` when present) in
section-name order. Debug sections (`.debug_info`, `.kdbg`) are given address
zero and are not loaded. `--gc-sections` drops sections the entry does not
reach; `.text.<symbol>` is what makes that per function.

| Section | Flags | Contents |
| --- | --- | --- |
| `.text`, `.text.<symbol>` | alloc, execute | code; krc emits one section per function |
| `.rodata` | alloc | constants, string literals |
| `.data` | alloc, write | initialized writable data |
| `.bss` | alloc, write | zero-initialized data, no file payload |
| `.cpp_except` | alloc | C++ exception tables; ranked with the other allocated types |
| `.init_array`, `.fini_array` | alloc, write | constructor and destructor arrays |
| `.tls` | alloc (template) | thread-local initial image, when present |
| `.debug_info` | — | text debug records; not loaded |
| `.kdbg` | — | KDBG v1.1 records read by the debugger; not loaded |

With the default link base and a C or C++ program:

| Region | Default range |
| --- | --- |
| image | `0x0001_0000` up to `__heap_start` (the end of the last allocated section, aligned 8) |
| heap (`__heap_start`..`__heap_end`) | `__heap_start` .. `0x0800_0000` |
| stack (`__stack_limit`..`__stack_top`) | `0x0800_0000` .. `0x0801_0000`, growing down from `__stack_top` |
| `__stack_limit` | `0x0800_0000`; `crt0.s` installs it in `TSP` |

`__heap_end` is `__stack_top - 64 KiB`, so the 64 KiB from `__stack_limit` to
`__stack_top` is the stack reservation. The C runtime's shared family heap
(§4.3) allocates between `__heap_start` and `__heap_end`; `__heap_start` is
already 8-byte aligned, and the heap grows up toward the stack while the stack
grows down from `__stack_top`, with no guard band. The linker computes
`__heap_start` from the loaded image end and does not clamp or diagnose it
against `__heap_end`: an image that grows into the reservation leaves a heap
that cannot allocate, so keep the image well below the stack. The machine's
initial `SP` is the top of RAM; `--ram` moves that, while the synthetic symbols
stay as above.

For `examples/hello.c` linked as in §1.4, the map reports
`__heap_start = 0x0002_0F28`, `__heap_end = 0x0800_0000`,
`__stack_top = 0x0801_0000`, `__stack_limit = 0x0800_0000`. The value depends on
the runtime and image contents.

### 8.3 KR32OS image layout (retained sources)

`kr32` does not boot these images. The table is what the retained KR32OS sources
in `vm/kr32/kr32os/` build for (and what the next layout's
`kros/kr32/images/` contains); it is not a `kr32 vm` startup state.

| Address | Contents |
| --- | --- |
| `0x0002_0000` | kernel image, entry at the same address |
| `0x0002_0000 + initrd_offset` | initial ram disk; `initrd_offset` is in the kernel's `kernel.meta` |
| `0x0003_F000` | `BootInfo` block (14 words), address also in `R2` at boot |
| `0xFFFF_0000` | BIOS, reset vector |

The `BootInfo` block carries the magic `0x4232334B` (`"K32B"`), version, size,
RAM base and size, kernel base/size/entry, framebuffer base/size/stride/format,
and the initrd base and size. See
[include/kr32/os/bootinfo.h](../include/kr32/os/bootinfo.h). The OS images are
built by `kr32os/build.ps1` / `build.sh` (§2.6); the `.kr32` containers carry
debug records, but no `kr32` command loads them as an OS.

### 8.4 MMIO window

Each device owns one 4 KiB page:

| Base | Device |
| --- | --- |
| `0xFFF0_0000` | timer |
| `0xFFF0_1000` | block |
| `0xFFF0_2000` | console |
| `0xFFF0_3000` | IRQ router |
| `0xFFF0_4000` | framebuffer control |
| `0xFFF0_5000` | serial tty |
| `0xFFF0_6000` | keyboard |
| `0xFFF0_7000` | reserved for a pointer device, no device behind it |
| `0xFFF0_8000` | terminal (host-rendered console) |
| `0xFFF0_9000` | graphics commands (host-executed drawing) |

Register layouts, bits, and semantics are owned by [devices.md](devices.md).
Access device registers only with aligned 32-bit loads and stores. An 8- or
16-bit access, an unaligned 32-bit access, or an access crossing the
`0xFFF0_0000..0xFFFE_FFFF` register-window boundary raises `#GP` (vector 5,
code 0) before any device side effect; `Fault.address` is the virtual address
and `Fault.width` is 1, 2 or 4 (`write` set for stores). An aligned 32-bit
access to a device page with no register at the offset raises `#GP`, except on
the framebuffer-control, terminal and graphics pages, which read zero for
unknown offsets and ignore such writes. The separate 32 MiB VRAM aperture
(`0xFC00_0000..0xFDFF_FFFF`) remains byte, halfword and unaligned addressable.

The device window and the framebuffer aperture are decoded only when paging is
enabled: with paging off the machine resolves the guard, RAM, and ROM, and
everything else is `#GP`. A flat program that needs a device must build a page
table, set `PTBR`, and set `MCTL.PGE` itself; the retained KR32OS boot path does
this.

The framebuffer aperture is 32 MiB of VRAM, not one surface: the guest chooses
`FRONT`/`BACK` offsets and a stride, and a pixel is one little-endian word
`0x00RRGGBB`. Control registers are at `0xFFF0_4000`.

### 8.5 Paging

Paging is two-level, 4 KiB pages, 10 + 10 bits of virtual page number:

1. `PDE = physical[PTBR + (vpn >> 10) * 4]`
2. `PTE = physical[(PDE & 0xFFFF_F000) + (vpn & 0x3FF) * 4]`
3. `physical = (PTE & 0xFFFF_F000) | (address & 0xFFF)`

| Bit | Flag | Meaning |
| --- | --- | --- |
| 0 | `V` | present |
| 1 | `W` | writable |
| 2 | `U` | user-accessible |
| 3 | `X` | executable |
| 4 | `A` | accessed, set by the machine |
| 5 | `D` | dirty, set by the machine on a store |
| 6 | `G` | global |
| 7 | `PS` | reserved; a set bit faults |

Rules the machine enforces:

- Both levels must have `V`; a clear bit is a not-present page fault.
- User mode requires `U` on both levels.
- Instruction fetch requires `X`; a store requires `W`.
- With `MCTL.WP` set, a kernel store also requires `W`.
- A page-fault error code is `bit0 P | bit1 W | bit2 U | bit3 X`: `P = 1` means
  protection rather than not-present, `W` a store, `U` user mode, `X` a fetch.
  `FAR` receives the faulting virtual address.
- A translated address must land in RAM, ROM, the framebuffer aperture, or the
  device window; otherwise the access faults.
- Writes are not permitted to ROM at any privilege level.
- There is no TLB, so a page-table edit is visible to the next instruction.

Data accesses are byte-granular and need not be aligned. A 16- or 32-bit access
that crosses a page boundary is split into one translation per page, so the two
halves can fault independently.

---

## 9. Calling convention

The full contract is [abi.md](abi.md); this is the part a hand-written
assembly routine needs.

| Register | Role |
| --- | --- |
| `R0..R3` | first four integer-class arguments; `R0` is the integer return value |
| `R4..R6` | caller-saved scratch; `R4` also carries the hidden destination pointer for a memory-class aggregate return and does not consume an argument register |
| `R7` | frame pointer, callee-saved |
| `R8..R10` | callee-saved general registers |
| `R11` | C++ thread pointer (`TP`); reserved and preserved across calls; C code neither sets nor depends on it |
| `R12..R15` | caller-saved scratch |
| `SP` | stack pointer, not in the GPR file |
| `F0..F7` | FP arguments and return value; caller-saved |
| `F8..F15` | callee-saved FP registers |
| `T0..T15` | caller-saved; never live across a call |
| `TSP` | callee-preserved; balanced on every exit path |

Rules:

- A C++ caller aligns `SP` to 16 bytes immediately before every `CALL`; `CALL`
  pushes a 4-byte return address, so a C++ callee normally enters with
  `SP % 16 == 12`. C code guarantees only 4-byte alignment, so a C++ callee
  realigns `SP` in its prologue before making nested calls. `SP` is a public
  call-boundary rule; ordinary `PUSH`/`POP` still require only 4-byte alignment.
- The fifth and later integer-class arguments are passed in the outgoing stack
  area at increasing addresses; `float`/`double` arguments use `F0..F7` in
  declaration order independently of the integer registers. An argument that
  does not fit in the remaining registers of its class is stack-passed, and a
  later argument of the other class may still use its registers.
- A scalar `float`/`double` return is in `F0`; `F0`/`F1` carry a two-register FP
  aggregate return. A memory-class aggregate return copies to the destination
  pointer in `R4`; `R0` is not an aggregate return pointer.
- Variadic arguments are passed on the stack in declaration order at increasing
  addresses: uniform 8-byte, 8-byte-aligned slots, the first variadic argument
  at the lowest address (`[SP]` at the call). `float` promotes to `double` and
  small integers to `int`; the caller removes the slots after the call. There
  is no register save area and no hidden argument count.
- `CALL` pushes the address after the instruction; `RET` pops it.

The frame the C and C++ compilers emit:

```asm
        PUSH    R7
        ADJSP   #-frame
        LEA     R7, [SP]
        ...
        ADJSP   #frame
        POP     R7
        RET
```

Locals and parameters are at positive offsets from `R7`; the return address is
at `R7 + frame + 4` and the saved `R7` at `R7 + frame`. Exception unwinding
walks that chain, so a hand-written function that can be unwound through must
keep the shape.

---

## 10. Host services and display

`SYSCALL #n` calls the host-service handler installed by the runner; arguments
are in `R0..R3` and the result is in `R0`. A vector the handler does not claim
is delivered through the guest vector table. The `vm` runner installs
`vm::Host`; the `dbg` adapter installs a smaller handler (§10.5).

`SYSCALL` and `INT` share the machine's dispatch path: `vec` must be in
`32..255` or the instruction raises `#GP`; the handler is asked before the guest
vector table, and an unclaimed vector is delivered as a software interrupt at
that vector. The range check runs first, so a host service below 32 is not
reachable; the memory hypercall is 61 for that reason. A vector with no guest
handler faults.

### 10.1 Vectors served by `kr32 vm`

| Vector | Name | Arguments | Result |
| --- | --- | --- | --- |
| 32 | exit | code | halts the machine and sets the exit code |
| 33 | putchar | character | 0; writes the common DISPLAY text grid and echoes to host stdout |
| 34 | getchar (host console) | — | character or `-1` |
| 35 | open | path, flags | fd or negative error (`-2`, `-13`, `-100`, `-4`, `-1`) |
| 36 | close | fd | 0 or error |
| 37 | read | fd, buffer, count | bytes or error |
| 38 | write | fd, buffer, count | bytes or error |
| 39 | seek | fd, offset, whence | position or error |
| 40 | time | — | host seconds |
| 41 | random | — | deterministic xorshift value |
| 42 | argc | — | guest argument count, excluding the program name |
| 43 | arg | index, buffer, size | copied length or error |
| 44, 45, 47, 48, 49 | thread_create, thread_join, thread_exit, futex_wait, futex_wake | see `<kr32/thread.hpp>` | not served by the raw VM; they fall through to the guest vector table |
| 46, 50 | thread_yield, thread_self | — | 0 / 1 |
| 51 | file_dialog | mode, flags, path, capacity | path length or error |
| 52 | unlink | path | 0 or error |
| 53 | rename | old path, new path | 0 or error |
| 54 | stat | path, buffer, capacity | 0 or error |
| 55 | truncate | path, length | 0 or error |
| 56 | getcwd | buffer, capacity | path length or error |
| 57 | chdir | path | 0 or error |
| 58 | dup | descriptor | new descriptor or error |
| 59 | dup2 | source, target | target or error |
| 60 | display (common ABI) | command, block address, block length | status or result |
| 61 | memory | block address, block length | count or `-errno` |
| 64 | sleep | milliseconds | 0 after the host sleeps |
| 77 | mem_copy (raw, deprecated) | destination, source, count | count or `-errno` |
| 78 | mem_fill (raw, deprecated) | destination, pattern, count, element_size | count or `-errno` |

Vector 32 halts with the exit code. Vector 33 writes the character to the
common DISPLAY text grid (the `TextDisplay` SYS 60 serves) and the CLI host
echoes it to stdout; this is not the MMIO terminal page 8. C `putchar`/`printf`
use 33. Vector 34 is the separate host-console input service; the C `getchar`
and other stdin functions read the DISPLAY line editor through SYS 60 instead
(§4.2, §10.4).

Vectors 42/43 return only the guest arguments after `--`; the program name is
`argv[0]` in `R1` but is not counted. Vectors 40, 46 and 50 are answered by a
plain image. The other thread/futex vectors (44, 45, 47, 48, 49) are not served
by `kr32 vm`: `<kr32/thread.hpp>` documents that a raw image answers 40, 46 and
50 and that create/join/exit/futex wait/wake need a kernel and fault on the raw
VM. Treat them as kernel services, not host services.

Errors are small negative values: `-1` / `0xFFFF_FFFF` for I/O, an unsupported
operation or a failed call; `-2` (`ENOENT`) / `0xFFFF_FFFE` for a missing path;
`-4` / `0xFFFF_FFFC` for an invalid descriptor or argument; `-5` /
`0xFFFF_FFFB` for the file quota; `-13` (`EACCES`) / `0xFFFF_FFF3` for a
permission failure (OS denied, read-only sandbox, or read-only file system);
`-14` (`EFAULT`) / `-22` (`EINVAL`) for the memory services; and `-100` /
`0xFFFF_FF9C` for a sandbox refusal (absolute path, `..` component, or a path
escaping the root; a kr32 host-ABI code with no POSIX errno name). The file
dialog (SYS 51) has its own status table, where `-2` means backend unavailable.
The krc C wrappers turn a negative
host result into `-1` and set `errno` to the negated code
([`krc/docs/host-services.md`](../../../krc/docs/host-services.md)).

### 10.2 Files and the sandbox

There are no pre-opened descriptors `1` and `2`; `write` works only on
descriptors returned by `open` (or `dup`). Guest paths must be relative and
stay under `--fs-root` (default `.`): an absolute path or any `..` component is
rejected before resolution (`-100`), and the resolved path must remain below
the canonical root (`-100`). A missing path is `-2`; `--fs-read-only` rejects
every write and open-for-write with `-13`;
`--fs-quota` (default 1 MiB) caps the total bytes written through the host.
Open flags are bits 0..1 read/write (`0` read, `1` write, `2` both), bit 2
create, bit 3 truncate, bit 4 append. `stat` writes a 16-byte guest structure
(`st_size`, `st_mode`, `st_mtime`, reserved); `st_mode` uses `0x8000` for a
regular file and `0x4000` for a directory. A path chosen through the native
file dialog (SYS 51) is authorized for a later `open` even though it is
absolute; the normal rule is unchanged for every other path. `host.md` is
normative for argument and error details.

Vector 51 needs a file-dialog callback. The `kr32 vm` host installs none, so a
`vm` run reports `-2` ("dialog backend unavailable"); host tests inject a fake
callback, and a host that installs one gets the native dialog. The `dbg` adapter
does not claim vector 51 (§10.5).

### 10.3 Memory hypercalls (SYS 61 and the raw 77/78)

Vector 61 is kr32's binding of the family memory hypercall. The guest passes a
six-word request block in `R0` and its exact byte length (`24`) in `R1`:

```text
block word 0  operation     0 copy, 1 move, 2 fill
block word 1  destination   guest address
block word 2  source        guest address; unused by fill
block word 3  count         bytes
block word 4  value         fill pattern; unused by copy/move
block word 5  element_size  fill unit: 1, 2 or 4
```

The whole block and both guest ranges are read and validated through the
emulated MMU (for the mode the call was made in) before the first byte moves;
copy/move are `memmove`-safe; fill repeats the low `element_size` bytes of the
pattern. A count of zero succeeds without touching memory. Success returns the
byte count; a bad range returns `-14` and a bad block length, operation, element
size or overflowing range returns `-22`, with no partial effect. The C library's
`memcpy`, `memmove` and `memset` build this block and make one call at every
size; no memory function loops in the guest. Owner:
[`krcm/docs/memory-abi.md`](../../../krcm/docs/memory-abi.md).

Vectors 77 and 78 are the deprecated raw form: `mem_copy(destination, source,
count)` and `mem_fill(destination, pattern, count, element_size)` with the
arguments in `R0..R3`, same validation, `memmove` semantics for copy, and the
same `-14`/`-22` failures. The guest headers still declare the wrappers as
`sys_mem_copy` / `sys_mem_fill` for callers that want the error result;
[host.md](host.md) owns the full contract. Vectors 61, 77 and 78 are serviced
before the guest vector table, so an OS kernel does not dispatch them; the
retained KR32OS kernel leaves them to the host.

### 10.4 Common display, input and presentation

Vector 60 is the common display family (display ABI version 7). On entry `R0`
is the command, `R1` the guest address of the canonical 32-bit argument block
and `R2` its byte length; `R0` returns the status or result and `R3` is
untouched. One vector covers every command; the command numbers, block layout
and statuses are the shared ones in
[`krcm/docs/display-abi.md`](../../../krcm/docs/display-abi.md), and
[display-abi.md](display-abi.md) owns the kr32 binding, validation and guest
packaging. A wrong block length, an inaccessible block or a bad guest buffer
returns `-1` (`DISPLAY_BAD_ARGUMENT`) without running the command; an unknown
command returns `-3`; neither traps. The guest API is `<krc/display.h>`
(`display_puts`, `display_putc`, `display_read_line`, `display_get_key`,
`display_get_cursor`, `display_set_viewport`, `display_get_viewport`,
`display_reset_viewport`, `display_change_color_bg`, `display_change_color_fg`, ...),
implemented in `krc/targets/kr32/runtime/display.c`
with `__krc_display` in `display_call.s`. `libkrcrt.kro` references that runtime, so
link `display.kro` and `display_call.s` with it (§1.4).

The host owns the grid, active viewport, cursor, line editor and input queues; the
guest has no screen memory. The default grid is 30 rows by 80 columns; the text
presentation is 800x630 at the default 130% font scale (10x21-cell metrics).
`--display auto` presents a committed framebuffer once the guest has flipped and
the text grid before that; `--display-source framebuffer` forces the frame.
`kr32 vm` presents through `krcm::presenter`; a run with a text screen prints
`display: text <w>x<h> hash <hash>` and a committed frame keeps
`display: framebuffer ...`. `--display null` disables the window, not the
device: `display_*` calls still work and `--dump display` prints the grid.

The version-4 viewport commands, `SET_VIEWPORT` (15), `GET_VIEWPORT` (16) and
`RESET_VIEWPORT` (17), select an absolute rectangle `row, col, rows, cols` of 0-based
screen cells; the default is the full grid. `CLEAR`, erase, text output and its
controls, `CURSOR` validation and the line editor's row width stay inside it; cursor
coordinates are viewport-relative and click coordinates stay absolute screen cells, and
`CLEAR` cancels an active line editor and homes the cursor to the viewport's top-left;
`SET_COLOR`/`GET_COLOR`,
`GET_KEY` and the input queues are unaffected. `SET_GRID` keeps a full viewport full
and otherwise intersects a custom rectangle with the new grid; `RESET_VIEWPORT`
restores the full grid. The window and `--dump display` still show the whole grid.
The rules are in [`krcm/docs/display-abi.md`](../../../krcm/docs/display-abi.md)
§6.17–§6.20 and [display-abi.md](display-abi.md) §2.

The version-5 range-colour commands, `CHANGE_COLOR_BG` (18) and `CHANGE_COLOR_FG` (19),
change the background or foreground of every cell in an absolute grid rectangle `row, col,
rows, cols`; the active viewport is ignored and only the full grid clips the rectangle.
Blank cells are included, codes and the other colour are preserved, and zero rows or cols
and wholly outside rectangles are success no-ops. The C wrappers take
`const struct display_viewport *range` and `uint32_t color`; `NULL` is `DISPLAY_BAD_ARGUMENT`.
The cursor, line editor, viewport, current colours and input queues are unchanged. The
rules are in `krcm/docs/display-abi.md` §6.21.

Input is the key queue, the click queue and the line editor (`READ_LINE`,
`READ_LINE_PREFILL`, `GET_KEY`, `GET_CLICK`). Scripted input comes from
`--display-input` / `--display-inputfile`: text is delivered one line at a time
to an armed line editor, `GET_KEY` receives the script bytes, and at the end of
a headless script the source closes and polls report end of input (a final
partial draft is completed as the last line). `--keyboard-input` /
`--keyboard-inputfile` enqueue keyboard FIFO events; on kr32 the display input is
also delivered as keyboard events, so a program reading the keyboard page sees
the same keys. A window keeps its input source open after the script. A headless
program that reads the line editor with no script given can wait for input that
cannot arrive; pass an explicit empty script (`--display-input ""` or an empty
file) for end of input.

`--screenshot <path>` writes a binary PPM (P6) of the presented content.
`--dump display` prints the MMIO terminal grid under `transcript:` and then the
common display grid under `display:`; `--dump frame-hash` prints `frame <16
hex>` for the MMIO framebuffer. The MMIO **terminal** page 8 and **graphics
commands** page 9 are different devices, used by kernel guests (`con_*`,
`gfx_*`); the common display is what `putchar`, `printf`, `<krc/display.h>` and
the `display:` dump use. See [terminal.md](terminal.md) and [graphics.md](graphics.md).
The retained KR32OS kernel reserves user vector 79 and forwards validated blocks
to SYS 60 from kernel mode; that path is only reachable when an OS is running,
which `kr32` does not boot.

### 10.5 What `dbg` serves

In a debug session the kr32 adapter installs its own handler. It answers SYS
32 (exit), 33 (putchar, into the debugger's DISPLAY page), 34 (console input
from the debugger queue), 60 (display, against an adapter-owned `TextDisplay`),
61 (memory), 64 (sleep, yielding to the debugger instead of blocking the UI) and
77/78 (raw bulk memory). It does not claim file or descriptor services 35–59,
time (40), or the remaining thread vectors; those reach the guest vector table,
which a plain C image does not install. Run a program that needs file I/O,
`time()`, or the thread group under `kr32 vm`; the debug adapter's set is the
console, display, memory and sleep subset.

Display input in a debug session is interactive (the window or its DISPLAY
tab); the CLI scripted input options (`--display-input*`, `--keyboard-input*`)
belong to `vm` ([display-abi.md](display-abi.md) §8). The `vm` host and the
adapter share the SYS 60 and SYS 61 dispatchers, so a loaded guest sees the same
display and memory results under `kr32 dbg` as under `kr32 vm`.

---

## 11. Programming patterns

**Load an address.** Symbolic immediates always take an extension word, so an
address costs 8 bytes once and 4 bytes per access afterwards:

```asm
        MOV     R1, #table          ; 8 bytes: full 32-bit address
        LOAD    R0, [R1]            ; 4 bytes
```

**Read a global by absolute address.** One 8-byte instruction instead of two:

```asm
        LOAD    R0, [counter]
```

**Use the stack.** There is no push-immediate; push a register:

```asm
        MOV     R0, #7
        PUSH    R0
        ...
        POP     R0
```

**Save a whole register set.** `PUSHR`/`POPR` cover `R1..R15` and deliberately
leave `R0` alone, so a syscall wrapper keeps the dispatcher's result:

```asm
        PUSH    R0
        PUSHR
        ...                     ; handler body
        POPR
        POP     R0
```

`PUSHFP`/`POPFP` save all 128 bytes of FP context; the machine implements them,
but the krc assembler does not accept either mnemonic (§3.1), so save FPRs with
`FSTORE` or hand-encode. `TSP` is not part of either group; save it explicitly
with `RDSP`/`WRSP` (the assembler accepts `WRSP` but not `RDSP`; hand-encode
the read).

**Index an array.** There is no scaled index. The indexed `LOADX` family exists
in the ISA and the disassembler, but the krc assembler cannot spell it (§3.1);
compute the byte address and use a normal load:

```asm
        SHL     R2, R2, #2      ; word index -> byte offset
        ADD     R1, R1, R2      ; address of the element
        LOAD    R0, [R1]        ; LOAD
```

**Walk a byte string.** `LOAD8U` zero-extends; use `LOAD8S` for signed bytes:

```asm
next:   LOAD8U  R0, [R1]
        CMP     R0, #0
        JZ      done
        SYSCALL #33
        ADD     R1, R1, #1
        JMP     next
```

**Work with 64-bit products.** `MUL` gives the low word, `MULHU`/`MULH` the high
word of an unsigned/signed 32x32 product. There is no add-with-carry
instruction, so a 64-bit addition tests `C` after `ADD` explicitly, and a
64-bit comparison checks the high words first and the low words only when the
high words are equal.

**Atomically update a word.** The reservation is per core and word-granular, is
cleared by any store to the reserved word, and is cleared by `SC` and by
exception delivery:

```asm
retry:  LL      R1, [R2]
        ADD     R1, R1, #1
        SC      [R2], R1
        JNZ     retry           ; Z = 0 means the reservation was lost
```

**Use the FP unit.** Scalar FP lives in `F0..F15` and is moved with word and
double memory operations:

```asm
        FLOAD.D F0, [R1]
        FADD.D  F0, F0, F1
        FSTORE.D [R2], F0
        FCVT.W.D R0, F0         ; saturating conversion to int
```

**Use the tile unit.** Tiles are caller-saved scratch; spill with
`MPUSH`/`MPOP` after installing a transform stack with `WRSP`:

```asm
        MOV     R3, #0x00018000
        WRSP    R3
        MLOAD   T1, [R1]
        MMUL    T2, T1, T1
        MPUSH   T2
        MPOP    T3
        MDROP
```

**Exit.** Two forms; both define the process exit code:

```asm
        MOV     R0, #0
        SYSCALL #32             ; exit(0)
```

```asm
        MOV     R0, #0
        HALT                    ; exit code is R0
```

Falling off the end of the image is not an exit: the core runs into whatever
bytes follow, or into the guard region, and faults.

---

## 12. Instruction reference

### 12.1 Legend

| Symbol | Meaning |
| --- | --- |
| `Rd`, `Rs1`, `Rs2` | general registers `R0..R15` |
| `x` | `Rs2` when `L = 0`, the payload when `L = 1` |
| `Fd`, `Fs1`, `Fs2` | FP registers |
| `Td`, `Ta`, `Tb` | tile registers |
| `disp` | signed displacement, inline or in the extension word |
| `ea` | effective address |
| **Addr** column | `R` register only, `I` immediate only, `M` any memory mode 2..6, `X` base+index form, `B` bare base register (`[Rs]`), `SP` implicit stack pointer, `—` no operand |
| **Flags** column | flags written; `—` means none. Flags not listed keep their value |

Memory modes are `2 [Rs1]`, `3 [Rs1 + disp]`, `4 [SP + disp]`,
`5 [disp]`, `6 [PC + disp]`. Modes 0, 1, and 7..15 are reserved for a memory
instruction and raise `#UD`. `LEA` computes `ea` without touching memory.

The tables describe what the emulator decodes and `kr32 dis` prints; the krc
`kr32` assembler accepts only the subset in §3.1. A row the assembler does not
accept must be emitted as `.word`/`.long`; §12.16 gives verified words and marks
them.

### 12.2 Data movement

| Mnemonic | Title | Effect on operands | Addr | Flags | Faults |
| --- | --- | --- | --- | --- | --- |
| `MOV Rd, Rs` | Move register | `Rd ← Rs1` | R | — | — |
| `MOV Rd, #imm` | Load immediate | `Rd ← imm` | I | — | — |
| `LOAD Rd, [mem]` | Load word | `Rd ← mem32[ea]` | M | — | `#UD` bad mode, `#GP`/`#PF` |
| `STORE [mem], Rs` | Store word | `mem32[ea] ← Rd` | M | — | `#UD` bad mode, `#GP`/`#PF` |
| `LOAD8U Rd, [mem]` | Load unsigned byte | `Rd ← zero_extend(mem8[ea])` | M | — | as `LOAD` |
| `LOAD8S Rd, [mem]` | Load signed byte | `Rd ← sign_extend(mem8[ea])` | M | — | as `LOAD` |
| `LOAD16U Rd, [mem]` | Load unsigned halfword | `Rd ← zero_extend(mem16[ea])` | M | — | as `LOAD` |
| `LOAD16S Rd, [mem]` | Load signed halfword | `Rd ← sign_extend(mem16[ea])` | M | — | as `LOAD` |
| `STORE8 [mem], Rs` | Store byte | `mem8[ea] ← Rd & 0xFF` | M | — | as `STORE` |
| `STORE16 [mem], Rs` | Store halfword | `mem16[ea] ← Rd & 0xFFFF` | M | — | as `STORE` |
| `LEA Rd, [mem]` | Load effective address | `Rd ← ea` | M | — | `#UD` bad mode |

Notes:

- Stores are destination-first: the memory operand is written first and the data
  register second. The data register still occupies the `Rd` field, so
  `STORE [R7], R6` stores `R6` at `[R7]`.
- `LOAD`/`STORE` are byte-granular and do not require alignment. A 32-bit access
  crossing a page boundary is split, and either half can fault.
- `MOV` never touches memory; it has no memory operand form.
- `LEA` is how `SP` and `PC` become values: `LEA R7, [SP]`,
  `LEA R0, [PC + 4]`. `LEA` does not check whether `ea` is backed, so an
  address computed by `LEA` is valid to produce and may fault on first use.

### 12.3 Indexed memory

The indexed family is selected by opcode, not by a `[Rs1 + Ri + disp]` spelling.
`kr32 dis` prints the `*X` names and the machine decodes every indexed opcode;
the krc `kr32` assembler has no mnemonic or memory syntax for the family
(§3.1), and krc's C/C++ backend does not emit it. A hand-written indexed
load/store must be emitted as `.word`/`.long`.

| Opcode | Disassembly | Effect |
| --- | --- | --- |
| `0x10` | `LOADX` | `Rd ← mem32[Rs1 + Ri + disp]` |
| `0x11` | `STOREX` | `mem32[Rs1 + Ri + disp] ← Rd` |
| `0x12` | `LOAD8UX` | zero-extended byte |
| `0x13` | `LOAD8SX` | sign-extended byte |
| `0x14` | `LOAD16UX` | zero-extended halfword |
| `0x15` | `LOAD16SX` | sign-extended halfword |
| `0x16` | `STORE8X` | low byte |
| `0x17` | `STORE16X` | low halfword |

The index register is `Ri` in bits 16..13 and the displacement is the payload.
Every indexed instruction always adds the index, even when the displacement is
zero. The index is never scaled. `Ri` and `Rs1` may name the same register.
Flags are unaffected; faults match the non-indexed form.

### 12.4 Integer arithmetic

| Mnemonic | Title | Effect | Addr | Flags | Faults |
| --- | --- | --- | --- | --- | --- |
| `ADD Rd, Rs1, x` | Add | `Rd ← Rs1 + x` | R, I | `Z N C V` | — |
| `SUB Rd, Rs1, x` | Subtract | `Rd ← Rs1 - x` | R, I | `Z N C V` | — |
| `NEG Rd, Rs1` | Negate | `Rd ← 0 - Rs1` | R | `Z N C V` | — |
| `CMP Rs1, x` | Compare | flags of `Rs1 - x`; no write | R, I | `Z N C V` | — |
| `MUL Rd, Rs1, x` | Multiply, low word | `Rd ← (Rs1 * x) & 0xFFFFFFFF` | R, I | `Z N`; `C = 0`; `V = high != 0` | — |
| `MULH Rd, Rs1, x` | Multiply, signed high | `Rd ← (signed product) >> 32` | R, I | `Z N`; `C = V = 0` | — |
| `MULHU Rd, Rs1, x` | Multiply, unsigned high | `Rd ← (unsigned product) >> 32` | R, I | `Z N`; `C = V = 0` | — |
| `DIV Rd, Rs1, x` | Divide unsigned | `Rd ← Rs1 / x` | R, I | `Z N`; `C = V = 0` | `#DIV0` if `x = 0` |
| `DIVS Rd, Rs1, x` | Divide signed | `Rd ← signed quotient` | R, I | `Z N`; `C = V = 0` | `#DIV0` if `x = 0` |
| `MOD Rd, Rs1, x` | Remainder unsigned | `Rd ← Rs1 mod x` | R, I | `Z N`; `C = V = 0` | `#DIV0` if `x = 0` |
| `MODS Rd, Rs1, x` | Remainder signed | `Rd ← signed remainder` | R, I | `Z N`; `C = V = 0` | `#DIV0` if `x = 0` |
| `SLT Rd, Rs1, x` | Set on less than, signed | `Rd ← (signed Rs1 < x) ? 1 : 0` | R, I | `Z N`; `C = V = 0` | — |
| `SLTU Rd, Rs1, x` | Set on less than, unsigned | `Rd ← (unsigned Rs1 < x) ? 1 : 0` | R, I | `Z N`; `C = V = 0` | — |

Notes:

- `C` on `SUB` and `CMP` is *no borrow*: it is set when `Rs1 >= x` as unsigned.
- `MUL`'s `V` is set when the unsigned 64-bit product does not fit in 32 bits.
  `MULH`/`MULHU` treat the multiplicands as signed/unsigned respectively and
  never set `C` or `V`.
- `DIVS 0x80000000 / -1` yields `0x80000000` and does not trap.
  `MODS 0x80000000 % -1` yields `0`.
- `CMP` writes no register, so its `Rd` field is unused.
- Immediate operands are the payload: signed 11-bit inline, or a full 32-bit
  extension word.

### 12.5 Logic

| Mnemonic | Title | Effect | Addr | Flags |
| --- | --- | --- | --- | --- |
| `AND Rd, Rs1, x` | Bitwise AND | `Rd ← Rs1 & x` | R, I | `Z N`; `C = V = 0` |
| `OR Rd, Rs1, x` | Bitwise OR | `Rd ← Rs1 \| x` | R, I | `Z N`; `C = V = 0` |
| `XOR Rd, Rs1, x` | Bitwise exclusive OR | `Rd ← Rs1 ^ x` | R, I | `Z N`; `C = V = 0` |
| `NOT Rd, Rs1` | Bitwise complement | `Rd ← ~Rs1` | R | `Z N`; `C = V = 0` |

`Z` and `N` come from the result; `C` and `V` are always cleared.

### 12.6 Shifts and rotates

| Mnemonic | Title | Effect | Addr | Flags |
| --- | --- | --- | --- | --- |
| `SHL Rd, Rs1, x` | Shift left logical | `Rd ← Rs1 << (x & 31)` | R, I | `Z N`; `C` = last bit out; `V = 0` |
| `SHR Rd, Rs1, x` | Shift right logical | `Rd ← Rs1 >> (x & 31)` | R, I | `Z N`; `C` = last bit out; `V = 0` |
| `SAR Rd, Rs1, x` | Shift right arithmetic | `Rd ← signed Rs1 >> count` | R, I | `Z N`; `C` = last bit out; `V = 0` |
| `ROL Rd, Rs1, x` | Rotate left | bit 31 wraps into bit 0 | R, I | `Z N`; `C` = last bit out; `V = 0` |
| `ROR Rd, Rs1, x` | Rotate right | bit 0 wraps into bit 31 | R, I | `Z N`; `C` = last bit out; `V = 0` |

The count is `x & 31`. A count of zero leaves the destination unchanged, sets
`Z`/`N` from the unchanged value, clears `V`, and **leaves `C` unchanged**.

`C` is the bit shifted out of the register:

| Instruction | `C` on a non-zero count |
| --- | --- |
| `SHL` | bit `32 - count` of the source |
| `SHR`, `SAR`, `ROR` | bit `count - 1` of the source |
| `ROL` | bit `32 - count` of the source |

`ROL` and `ROR` are implemented by the machine and printed by the disassembler;
the krc `kr32` assembler does not accept either mnemonic (§3.1).

### 12.7 Branches

| Mnemonic | Title | Effect | Addr | Flags |
| --- | --- | --- | --- | --- |
| `JMP target` | Jump | `PC ← target` | R, I | — |
| `JCOND cond, target` | Conditional jump | `PC ← target` if `cond`, else next | R, I | — |
| `JZ`/`JNZ`/`JCS`/`JNC`/`JMI`/`JPL`/`JVS`/`JVC`/`JHI`/`JLS`/`JGE`/`JLT`/`JGT`/`JLE target` | Conditional jump | aliases for `JCOND` with condition 0..13, §6 | R, I | — |
| `CALL target` | Call | push `next_pc`; `PC ← target` | R, I | — |
| `RET` | Return | `target ← mem32[SP]`; `SP += 4`; `PC ← target` | `SP` | — |

Notes:

- The target is `Rs1` when `L = 0` and the payload when `L = 1`. A literal
  target is always encoded as an 8-byte instruction.
- An unaligned target raises `#ALIGN` — but only when the branch is taken, so
  `JCOND` with a false condition never checks its target.
- `CALL` pushes `next_pc`: the address after the `CALL`, which is 8 bytes past a
  `CALL` that carries an extension word.
- A stack fault during `CALL`, or a misaligned or overflowing `SP`, raises
  `#GP`, not `#ALIGN`. `RET` raises `#ALIGN` for a misaligned `SP` or a
  misaligned popped target, and propagates the load fault otherwise.
- `JCOND` is the ISA opcode name, not an assembler mnemonic. The krc assembler
  accepts the condition aliases above (condition 3 also as `JCC`), not `JCOND`
  or `JNE`; the disassembler prints the alias. Conditions 14 and 15 are always
  and never taken; no assembler mnemonic exists for them, but hand-encoded words
  can use them (disassembly: `JMP` and `J??`).

### 12.8 Stack

`SP` grows down. `PUSH` stores at `SP - 4` and then decrements; `POP` loads from
`SP` and then increments. `SP` must be 4-byte aligned when a stack access is
attempted. A misaligned or overflowing `SP` on `PUSH`, `POP`, `PUSHR`, `POPR`,
`PUSHFP`, `POPFP`, or `CALL` raises `#GP`; `ADJSP`, `SETSP`, and `RET` raise
`#ALIGN` for a misaligned result.

| Mnemonic | Title | Effect | Addr | Flags | Notes |
| --- | --- | --- | --- | --- | --- |
| `PUSH Rs` | Push word | `SP -= 4; mem32[SP] ← operand` (encoded in `Rd`) | R | — | 4 bytes |
| `POP Rd` | Pop word | `Rd ← mem32[SP]; SP += 4` | R | — | 4 bytes |
| `PUSHR` | Push register file | `SP -= 60`; push `R1..R15` | — | — | excludes `R0` |
| `POPR` | Pop register file | pop `R15..R1`; `SP += 60` | — | — | excludes `R0` |
| `PUSHFP` | Push FP context | `SP -= 128`; for `F0..F15` low word then high word | — | — | all 16 FPRs |
| `POPFP` | Pop FP context | for `F15..F0` high word then low word; `SP += 128` | — | — | all 16 FPRs |
| `ADJSP #imm` | Adjust stack pointer | `SP += imm` | I | — | `imm` is signed 11-bit or 32-bit |
| `SETSP Rs` | Set stack pointer | `SP ← Rs1` | R | — | unwinder support |

Bulk operations are not restartable:

- `PUSHR` and `PUSHFP` restore `SP` to its entry value when a store faults;
  words already written remain in memory.
- `POPR` and `POPFP` leave earlier registers restored when a load faults, and
  `SP` reflects only the completed pops.
- Bulk operations leave the flags unchanged.

`PUSHR`/`POPR` skip `R0` so a syscall wrapper can preserve `R1..R15` without
destroying the dispatcher's result in `R0`. `PUSHFP`/`POPFP` do not save `TSP`,
tiles, or control registers. The krc assembler accepts `PUSH`, `POP`, `PUSHR`,
`POPR`, `ADJSP` and `SETSP`; it does not accept `PUSHFP`/`POPFP` (§3.1).

### 12.9 System

| Mnemonic | Title | Effect | Addr | Flags | Faults |
| --- | --- | --- | --- | --- | --- |
| `INT #vec` | Software interrupt | raise the software vector; `PC` advances first | I | — | `#GP` if `vec < 32` or `> 255` |
| `SYSCALL #vec` | Host service call | dispatch vector; `PC` advances first | I | — | `#GP` if `vec < 32` or `> 255` |
| `IRET` | Interrupt return | pop `PC`, `FLAGS`, `SP` from the frame | `SP` | restored | `#GP` in user mode; `#ALIGN`, `#PF` |
| `HALT` | Halt core | stop the core | — | — | `#GP` in user mode |
| `BRK` | Breakpoint | raise `#BRK`; `PC` advances first | — | — | `#BRK` |
| `NOP` | No operation | nothing | — | — | — |
| `FENCE` | Memory fence | full barrier; a no-op under sequential consistency | — | — | — |
| `RDSP Rd` | Read transform stack pointer | `Rd ← TSP` | R | — | — |
| `WRSP Rs` | Write transform stack pointer | `TSP ← operand` (encoded in `Rd`) | R | — | — |
| `RDCR Rd, CRn` | Read control register | `Rd ← CRn` | R | — | `#GP` unless kernel and `CRn` valid |
| `WRCR CRn, Rs` | Write control register | `CRn ← operand` (encoded in `Rd`) | R | — | `#GP` unless kernel and value valid |

Notes:

- `INT` and `SYSCALL` are the same machine operation. Both range-check `vec`
  against `32..255` first; the host handler is consulted for both, and if it
  claims the vector the instruction retires. An unclaimed vector is delivered
  through the guest table. Both advance `PC` before raising, so a handler
  returns to the following instruction.
- `BRK` advances `PC` before raising, so a debugger that resumes continues
  after it. `#UD`, `#DIV0`, `#GP`, `#ALIGN`, and `#PF` leave `PC` on the
  faulting instruction.
- `HALT` records an exit code only through `SYSCALL #32`; otherwise the runner
  uses the whole `R0` word.
- The krc assembler accepts `SYSCALL`, `RDCR`, `WRCR`, `BRK`, `IRET`, `HALT`,
  `FENCE` and `WRSP`; it does not accept `INT` or `RDSP` (§3.1).

### 12.10 Atomics

| Mnemonic | Title | Effect | Addr | Flags | Faults |
| --- | --- | --- | --- | --- | --- |
| `LL Rd, [mem]` | Load-linked | `Rd ← mem32[ea]`; set this core's reservation on the physical word | M | — | `#ALIGN`, `#GP` outside RAM, `#PF`/`#GP` |
| `SC [mem], Rs` | Store-conditional | store `Rd` if the reservation still holds; `Z = 1` on success | M | `Z` only | `#ALIGN`, `#GP` outside RAM, `#PF`/`#GP` |

- The address must be 4-byte aligned; a misaligned address raises `#ALIGN`.
- RAM only: a ROM, MMIO, or framebuffer address raises `#GP`.
- The reservation holds one physical word per core. It is cleared by `SC`, by
  a store to that word, and by exception or interrupt delivery. A multicore
  `Cluster` invalidates the other cores' reservations when one core writes.
- `SC` writes `Z` and leaves `N`, `C`, and `V` unchanged. A failed `SC` stores
  nothing.
- `FENCE` is a no-op because the emulator is sequentially consistent; include
  it in code that must also be correct on a weaker future implementation.

### 12.11 FP and tile memory

| Mnemonic | Title | Effect | Addr | Flags |
| --- | --- | --- | --- | --- |
| `FLOAD.W Fd, [mem]` | Load single | `Fd ← mem32[ea]`, bits 63..32 cleared | M | — |
| `FLOAD.D Fd, [mem]` | Load double | `Fd ← mem64[ea]` | M | — |
| `FSTORE.W [mem], Fd` | Store single | `mem32[ea] ← Fd[31:0]` | M | — |
| `FSTORE.D [mem], Fd` | Store double | `mem64[ea] ← Fd` | M | — |
| `MLOAD Td, [mem]` | Load 4x4 tile | `Td ← 4 rows of 4 floats` at `ea`, rows 16 bytes apart | M | — |
| `MLOAD Td, [Rs], #stride` | Load strided tile | rows at `Rs + r * stride` | B | — |
| `MSTORE [mem], Td` | Store 4x4 tile | four rows at `ea`, rows 16 bytes apart | M | — |
| `MSTORE [Rs], Td, #stride` | Store strided tile | rows at `Rs + r * stride` | B | — |
| `VLOAD Td, [mem]` | Load vector | row 0 from `ea`; rows 1..3 cleared | M | — |
| `VSTORE [mem], Td` | Store vector | row 0 to `ea` | M | — |

`L` selects the width: `L = 0` is `.W` or a 64-byte matrix, `L = 1` is `.D` or a
16-byte vector. `E = 1` on `MLOAD`/`MSTORE` carries the row stride.

Rules and limits:

- Scalar FP loads and stores may be unaligned; page and protection faults
  follow the normal data rules.
- Tile transfers require a 4-byte-aligned address, and a stride that is a
  multiple of 4, or the instruction raises `#ALIGN`.
- A strided load or store requires the inline displacement to be zero, and
  `VLOAD`/`VSTORE` have no strided form; either violation raises `#UD`.
- **Use the bare register form for a strided transfer.** The encoder stores the
  stride in the extension word, and the machine also reads the payload as the
  displacement, so a form such as `[R2 + 0]` loads from `R2 + stride`, not from
  `R2`. Write `MLOAD Td, [R2], #stride` or `MSTORE [R2], Td, #stride`.
- Faults are not atomic across rows: a fault on row 2 leaves rows 0 and 1
  transferred and `Td` partially written.

### 12.12 FP escape (`0x60`)

The function is the low 11 bits of the payload, `Fd` is the `Rd` field, `Fs1`
is `Rs1`, and `Fs2` is bits 16..13. Bit 8 selects double precision
(`0x100..0x10B`). The disassembler always prints the `.S` or `.D` suffix; the
krc assembler requires it (`FADD` without a suffix is not accepted). The
assembler accepts `FADD`/`FSUB`/`FMUL`/`FDIV` in `.S`/`.D` form, `FEQ`/`FLT`/
`FLE`, every `FCVT` and `FMV.W.X`/`FMV.X.W`; it does not accept `FSQRT`, `FMIN`,
`FMAX`, `FABS`, `FNEG` or `FMOV` (§3.1).

| Mnemonic | Title | Operands | Effect | Flags |
| --- | --- | --- | --- | --- |
| `FADD.S` / `.D` | Add | `Fd, Fs1, Fs2` | `Fd ← Fs1 + Fs2` | — |
| `FSUB.S` / `.D` | Subtract | `Fd, Fs1, Fs2` | `Fd ← Fs1 - Fs2` | — |
| `FMUL.S` / `.D` | Multiply | `Fd, Fs1, Fs2` | `Fd ← Fs1 * Fs2` | — |
| `FDIV.S` / `.D` | Divide | `Fd, Fs1, Fs2` | `Fd ← Fs1 / Fs2` | — |
| `FSQRT.S` / `.D` | Square root | `Fd, Fs1` | `Fd ← sqrt(Fs1)` | — |
| `FMIN.S` / `.D` | Minimum | `Fd, Fs1, Fs2` | `Fd ← min(Fs1, Fs2)` | — |
| `FMAX.S` / `.D` | Maximum | `Fd, Fs1, Fs2` | `Fd ← max(Fs1, Fs2)` | — |
| `FABS.S` / `.D` | Absolute value | `Fd, Fs1` | clear the sign bit | — |
| `FNEG.S` / `.D` | Negate | `Fd, Fs1` | flip the sign bit | — |
| `FEQ.S` / `.D` | Compare equal | `Rd, Fs1, Fs2` | `Rd ← (Fs1 == Fs2) ? 1 : 0` | `Z` from result; `N C V = 0` |
| `FLT.S` / `.D` | Compare less than | `Rd, Fs1, Fs2` | `Rd ← (Fs1 < Fs2) ? 1 : 0` | `Z` from result; `N C V = 0` |
| `FLE.S` / `.D` | Compare less or equal | `Rd, Fs1, Fs2` | `Rd ← (Fs1 <= Fs2) ? 1 : 0` | `Z` from result; `N C V = 0` |

Conversions and moves:

| Mnemonic | Title | Operands | Effect |
| --- | --- | --- | --- |
| `FCVT.S.D` | Double to single | `Fd, Fs` | `Fd ← (float)Fs`, upper half cleared |
| `FCVT.D.S` | Single to double | `Fd, Fs` | `Fd ← (double)Fs` |
| `FCVT.W.S` | Single to signed int | `Rd, Fs` | saturating |
| `FCVT.WU.S` | Single to unsigned int | `Rd, Fs` | saturating |
| `FCVT.S.W` | Signed int to single | `Fd, Rs` | `Fd ← (float)(int)Rs` |
| `FCVT.S.WU` | Unsigned int to single | `Fd, Rs` | `Fd ← (float)Rs` |
| `FCVT.W.D` | Double to signed int | `Rd, Fs` | saturating |
| `FCVT.WU.D` | Double to unsigned int | `Rd, Fs` | saturating |
| `FCVT.D.W` | Signed int to double | `Fd, Rs` | `Fd ← (double)(int)Rs` |
| `FCVT.D.WU` | Unsigned int to double | `Fd, Rs` | `Fd ← (double)Rs` |
| `FMV.W.X` | Bit move to FP | `Fd, Rs` | low 32 bits copied, bits 63..32 cleared |
| `FMV.X.W` | Bit move from FP | `Rd, Fs` | low 32 bits copied |
| `FMOV` | Move FP register | `Fd, Fs` | all 64 bits copied; serves both precisions |

`FMOV` (function `0x032`) copies the complete 64-bit source register and leaves
the integer flags unchanged. It is implemented by the machine and printed by the
disassembler; the krc assembler does not accept it (§3.1).

Semantics:

- Round to nearest, ties to even. There are no FP traps and no FP status flags.
- All NaN results are canonical quiet NaNs: `0x7FC0_0000` for single,
  `0x7FF8_0000_0000_0000` for double.
- `FMIN`/`FMAX` return the non-NaN operand when exactly one is NaN, and the
  canonical NaN when both are.
- Ordered comparisons are false for NaN, so `FEQ` on a NaN writes 0. The result
  is a GPR holding 0 or 1 and the machine sets `Z` from it, so `Z = 1` means the
  predicate was **false**: branch on `JNZ` for true and `JZ` for false.
- Treat the FP unit as flag-free: it never sets `C` or `V`, and every FP
  arithmetic or conversion leaves the integer flags untouched.
- Integer conversions saturate: NaN and `+inf` give the maximum value, `-inf`
  the minimum, and a negative value gives 0 for the unsigned forms.
- Denormals are supported. `float` occupies bits 31..0; `double` uses 64 bits.
- An unknown function raises `#UD`.

### 12.13 Matrix escape (`0x61`)

`Td` is the `Rd` field, `Ta` is `Rs1`, `Tb` is bits 16..13; the function is the
low 11 bits of the payload. Tiles are 4x4 row-major `f32`.

| Mnemonic | Title | Operands | Effect |
| --- | --- | --- | --- |
| `MMUL` | Matrix multiply | `Td, Ta, Tb` | `Td ← Ta * Tb` |
| `MMAC` | Multiply-accumulate | `Td, Ta, Tb` | `Td ← Td + Ta * Tb` |
| `MVEC` | Matrix times vector | `Td, Ta, Tb` | row `r`, column 0 ← dot(`Ta` row `r`, `Tb` column 0); all other elements cleared |
| `MTRANS` | Transpose | `Td, Ta` | `Td ← transpose(Ta)` |
| `VDOT` | Dot product | `Fd, Ta, Tb` | `Fd ← sum(Ta[0][k] * Tb[0][k])` |
| `MPUSH` | Push tile | `Td` | `TSP -= 64; mem[TSP] ← Td` |
| `MPOP` | Pop tile | `Td` | `Td ← mem[TSP]; TSP += 64` |
| `MDROP` | Drop tile | — | `TSP += 64` |

- `MMUL`, `MMAC`, and `MVEC` accumulate with fused multiply-add and round to
  nearest even.
- `Td` may alias `Ta` or `Tb`; sources are read before the destination is
  written.
- Tile and matrix operations leave the integer flags unchanged.
- The transform stack grows down in 64-byte entries. `TSP` must be 64-byte
  aligned; `MPUSH` raises `#ALIGN` on a misaligned `TSP` and `#GP` when
  `TSP < 64`. `TSP` is left unchanged when the access faults.
- `MPOP`/`MDROP` with a bad `TSP` raise `#ALIGN`; a `TSP` outside mapped memory
  faults on the first access.
- `TSP` starts at zero, so the first `MPUSH` requires `WRSP` to install a
  valid, 64-byte-aligned address.
- An unknown function raises `#UD`.

### 12.14 Byte and bit escape (`0x62`)

`Rd` is bits 24..21, `Rs1` is bits 20..17, the payload is
`function << 5 | lsb`, and `width - 1` is in bits 16..13. The krc assembler has
no mnemonics for this escape (§3.1); the machine and disassembler take the
fields as encoded.

| Mnemonic | Title | Operands | Effect | Flags |
| --- | --- | --- | --- | --- |
| `BSWAP` | Byte swap | `Rd, Rs1` | reverse the four bytes of `Rs1` | `Z N`; `C = V = 0` |
| `BFX` | Bit-field extract | `Rd, Rs1, #lsb, #width` | `Rd ← (Rs1 >> lsb) & mask` | `Z N`; `C = V = 0` |
| `BFI` | Bit-field insert | `Rd, Rs1, #lsb, #width` | `Rd ← (Rd & ~(mask << lsb)) \| ((Rs1 & mask) << lsb)` | `Z N`; `C = V = 0` |
| `CLZ` | Count leading zeros | `Rd, Rs1` | 0..32; 32 for zero | `Z N`; `C = V = 0` |
| `CTZ` | Count trailing zeros | `Rd, Rs1` | 0..32; 32 for zero | `Z N`; `C = V = 0` |
| `POPCNT` | Population count | `Rd, Rs1` | number of set bits | `Z N`; `C = V = 0` |

- `mask` is `(1 << width) - 1`, with `width = field + 1`. The 4-bit field
  holds `width - 1`, so `width` is `1..16`; `lsb` is the low five bits of the
  payload, `0..31`, and the machine masks it with 31. The disassembler prints
  both fields.
- `BFI` reads `Rd` as an input as well as a destination.
- `Z` and `N` come from the result, `C` and `V` are cleared. `CLZ`/`CTZ` of
  zero produce 32, so they leave `Z = 0` and `N = 0`; only a result with bit 31
  set raises `N`.
- Functions 6 and 7 are reserved and raise `#UD`.

### 12.15 Encoding summary

| Opcode | Mnemonic | `Rd` | `Rs1` | field 16..13 | `L` |
| --- | --- | --- | --- | --- | --- |
| `0x00` | `MOV` | destination | source | — | 0 = register, 1 = immediate |
| `0x01` | `LOAD` | destination | base | mode | 1 |
| `0x02` | `STORE` | data | base | mode | 1 |
| `0x03` | `LOAD8U` | destination | base | mode | 1 |
| `0x04` | `LOAD8S` | destination | base | mode | 1 |
| `0x05` | `LOAD16U` | destination | base | mode | 1 |
| `0x06` | `LOAD16S` | destination | base | mode | 1 |
| `0x07` | `STORE8` | data | base | mode | 1 |
| `0x08` | `STORE16` | data | base | mode | 1 |
| `0x09` | `LEA` | destination | base | mode | 1 |
| `0x0A` | `POPFP` | — | — | — | — |
| `0x10..0x17` | `LOADX`..`STORE16X` | destination/data | base | index | 1 |
| `0x18` | `SLT` | destination | first source | second source | 0/1 |
| `0x19` | `SLTU` | destination | first source | second source | 0/1 |
| `0x20..0x28` | `ADD`..`MODS` | destination | first source | second source | 0/1 |
| `0x29` | `CMP` | — | first source | second source | 0/1 |
| `0x2A..0x2C` | `AND`, `OR`, `XOR` | destination | first source | second source | 0/1 |
| `0x2D` | `NOT` | destination | source | — | 0 |
| `0x2E` | `NEG` | destination | source | — | 0 |
| `0x30..0x34` | `SHL`..`ROR` | destination | first source | second source | 0/1 |
| `0x38` | `JMP` | — | register target | — | 0 = register, 1 = literal |
| `0x39` | `JCOND` | — | register target | condition | 0/1 |
| `0x3A` | `CALL` | — | register target | — | 0/1 |
| `0x3B` | `RET` | — | — | — | — |
| `0x3C` | `PUSH` | source | — | — | — |
| `0x3D` | `POP` | destination | — | — | — |
| `0x3E` | `ADJSP` | — | — | — | 1 |
| `0x3F` | `SETSP` | — | source | — | — |
| `0x40` | `INT` | — | — | — | 1 |
| `0x41` | `SYSCALL` | — | — | — | 1 |
| `0x42` | `IRET` | — | — | — | — |
| `0x43` | `HALT` | — | — | — | — |
| `0x44` | `BRK` | — | — | — | — |
| `0x45` | `NOP` | — | — | — | — |
| `0x46` | `LL` | destination | base | mode | 1 |
| `0x47` | `SC` | data | base | mode | 1 |
| `0x48` | `FENCE` | — | — | — | — |
| `0x49` | `RDCR` | destination | — | control register | — |
| `0x4A` | `WRCR` | data | — | control register | — |
| `0x4B` | `RDSP` | destination | — | — | — |
| `0x4C` | `WRSP` | data | — | — | — |
| `0x4D` | `PUSHR` | — | — | — | — |
| `0x4E` | `POPR` | — | — | — | — |
| `0x4F` | `PUSHFP` | — | — | — | — |
| `0x50` | `FLOAD` | FP destination | base | mode | 0 = `.W`, 1 = `.D` |
| `0x51` | `FSTORE` | FP source | base | mode | 0 = `.W`, 1 = `.D` |
| `0x52` | `MLOAD` | tile | base | mode | 0 = matrix, 1 = vector |
| `0x53` | `MSTORE` | tile | base | mode | 0 = matrix, 1 = vector |
| `0x60` | FP escape | `Fd` | `Fs1` | `Fs2` | — |
| `0x61` | matrix escape | `Td` | `Ta` | `Tb` | — |
| `0x62` | byte/bit escape | `Rd` | `Rs1` | width-1 | — |

Reserved ranges, all raising `#UD`: `0x0B..0x0F`, `0x1A..0x1F`, `0x2F`,
`0x35..0x37`, `0x54..0x5F`, and `0x63..0x7F`.

`E` is set only by the strided `MLOAD`/`MSTORE` form and by instructions whose
payload needs more than 11 bits; every other instruction leaves it clear. The
extension word is little-endian and always follows the base word.

The table gives the ISA fields; the krc assembler emits the subset in §3.1.
`L` is *decoded* only where it distinguishes something a programmer can write:
`MOV` and the ALU group (register versus immediate), `JMP`/`JCOND`/`CALL`
(register versus literal target), and the `FLOAD`/`FSTORE`/`MLOAD`/`MSTORE` width
selectors. On `LOAD`, `STORE`, `LEA`, `LL`, and `SC` the machine reads the
payload as a displacement regardless of `L`; the assembler sets it to 1 anyway,
and a hand-encoded word with `L = 0` behaves the same.

### 12.16 Verified encodings

The words below are the ISA v1 golden vectors of [isa-v1.md](isa-v1.md) §12. The
emulator decodes every one and `kr32 dis` prints every one. The last column says
whether the krc `kr32` assembler accepts the mnemonic: `yes` rows were assembled
with `krld` and printed back by `kr32 dis`; `no` rows were verified by
disassembling the hand-emitted word and must be emitted as `.word`/`.long`.

| Instruction | Encoding | krc assembler |
| --- | --- | --- |
| `MOV R1, #42` | `0x0020_082A` | yes |
| `ADD R3, R1, R2` | `0x4062_4000` | yes |
| `SLT R1, R2, R3` | `0x3024_6000` | yes |
| `SLTU R1, R2, R3` | `0x3224_6000` | yes |
| `LOAD R4, [R5 + 8]` | `0x028A_6808` | yes |
| `LOAD8U R4, [R5 + 8]` | `0x068A_6808` | yes |
| `STORE [R7], R6` | `0x04CE_4800` | yes |
| `LL R1, [R2]` | `0x8C24_4800` | yes |
| `SC [R2], R1` | `0x8E24_4800` | yes |
| `JMP 0x0040_0000` | `0x7000_1800`, `0x0040_0000` | yes |
| `CALL 0x0040_0000` | `0x7400_1800`, `0x0040_0000` | yes |
| `JZ R7` | `0x720E_0000` | yes |
| `RET` | `0x7600_0000` | yes |
| `HALT` | `0x8600_0000` | yes |
| `ADJSP #-16` | `0x7C00_0FF0` | yes |
| `FADD.S F1, F2, F3` | `0xC024_6000` | yes |
| `FMOV F3, F5` | `0xC06A_0032` | no |
| `MMUL T1, T2, T3` | `0xC224_6000` | yes |
| `BSWAP R1, R2` | `0xC424_0000` | no |
| `PUSHR` | `0x9A00_0000` | yes |
| `POPR` | `0x9C00_0000` | yes |
| `PUSHFP` | `0x9E00_0000` | no |
| `POPFP` | `0x1400_0000` | no |

`MOV R1, #42` decomposes as opcode `0x00`, `Rd = 1`, `L = 1`, inline `42`;
`ADD R3, R1, R2` as opcode `0x20`, `Rd = 3`, `Rs1 = 1`, `field = 2`, `L = 0`;
`FMOV F3, F5` as the FP escape with function `0x032`, `Fd = 3`, `Fs1 = 5`.

---

## 13. Implementation notes

Behaviour a reader of [isa-v1.md](isa-v1.md) should know, verified against the
built executable and the source at this revision:

- A misaligned or overflowing `SP` on `PUSH`, `POP`, `PUSHR`, `POPR`,
  `PUSHFP`, `POPFP`, or `CALL` raises `#GP`, not `#ALIGN`. `RET`, `ADJSP`, and
  `SETSP` raise `#ALIGN`; `IRET` raises it only for an unaligned restored `PC`.
- Strided `MLOAD`/`MSTORE` is meaningful only with the bare register form
  (`[Rs], #stride`); with an explicit displacement the stride is also added to
  the effective address (§12.11).
- With paging off, the device window and framebuffer aperture are not decoded;
  an access there raises `#GP` (§8.4).
- A fault that cannot be delivered halts the core. The runner prints the `FAULT`
  report for the origin fault, the register report, and `HALTED exit=N` where
  `N` is the whole `R0` word; it does not force `exit=1` and does not return the family
  `126` trap status. An image that faults with `R0 = 0` reports `HALTED exit=0`.
  Use `--trace`, `--trace-fault` or `--trace-tail` to see the path (§2.3).
- An unknown opcode is never a no-op: the machine raises `#UD`, and the
  disassembler prints the word as `.word 0x…` rather than inventing a mnemonic.
- The loader takes a `.kr32` executable; a relocatable object is rejected with
  `input is a relocatable object, not an executable`. The container's own type
  field decides, not the file's name. `--flat` forces the raw path; `dis` always
  decodes raw bytes at `0x0001_0000`, and `size` requires a container.
- The krc `kr32` assembler accepts the subset in §3.1. The indexed family, the
  bit operations, `FMOV`/`FSQRT`/`FMIN`/`FMAX`/`FABS`/`FNEG`, `ROL`/`ROR`,
  `PUSHFP`/`POPFP`, `INT` and `RDSP` are implemented by the machine and printed
  by the disassembler but must be hand-encoded for a `.s` input.
- `SYSCALL` and `INT` both enforce `32..255` before the host handler and both
  consult the handler; a handler cannot claim vectors below 32, and an unhandled
  `INT` or `SYSCALL` is delivered through the guest vector table. A verified
  example: `INT #33` with `R0 = 'A'` prints through SYS 33 and retires.
  `SYSCALL` is the documented host-call instruction. [isa-v1.md](isa-v1.md) §10
  and [host.md](host.md) record the same rule.
- The 44–50 thread group is a kernel service in this tree: a raw `kr32 vm` run
  serves only 46 (`thread_yield`) and 50 (`thread_self`); 44, 45, 47, 48 and 49
  fall through to the guest vector table and need a kernel (§10.1). The
  pre-merge `vm::ClusterHost` design is not in this tree; [host.md](host.md)
  marks it historical.
- Version and trait notes: `kr32 --version` reports the family trait `ISA 0.3`,
  while `include/kr32/version.h` reports `kIsaVersion = "1"` and
  [isa-v1.md](isa-v1.md) is the frozen ISA v1 (revision 1.0b). The encodings
  and semantics are ISA v1. `krc` and `krld` are 0.2.0, the root CMake project is
  0.2.0, and `kr32` is 0.3.0.
- `kr32 dbg --headless` renders and prints `frame hash <hash> <w>x<h>`; it does
  not write an image file. `--screenshot` is a `vm` presentation option: on
  `kr32 dbg` the family parser accepts it but it is not forwarded to the
  debugger and writes nothing in this build. Use `vm --screenshot` for the
  guest's presented frame.

## Heap redesign update (2026-12-17; ADR 0083)

The shared heap (`krc/targets/common/runtime/heap.inc`) now keeps an unordered
doubly-linked free list plus a physical-predecessor pointer in each allocated
block: `free` is **O(1)** with immediate coalescing and top absorption, `malloc`
remains lowest-address first-fit **O(n)** over free blocks, and `realloc` grows
into the top/free successor or shrinks in place (otherwise allocate-copy-free).
Moving compaction is not performed: live block addresses may be held anywhere in
C, so immediate coalescing, top reclamation and in-place realloc are the safe
design; external fragmentation can still refuse a request. The block layout,
alignment, first-fit outcomes, `_heapwalk` fields and `_heapwalk`'s
non-validating walk are unchanged. KR232 kernel images reserve a 64 KiB stack
guard band (`__heap_end = __stack_limit = 0x07FF0000`, `__stack_top =
0x08000000`); KR232 user images now include an allocator over
`__heap_start..__heap_end = 0x0FFF0000` with `__stack_top = 0x10000000`.
