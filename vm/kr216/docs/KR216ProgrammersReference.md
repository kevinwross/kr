# KR216 Programmer's Reference

This document is the single entry point for running KR216 programs: how an image
is built and loaded, the machine a program sees, and a reference for every
instruction the emulator implements.

**ISA revision:** v1 (`kr216 --version` reports `ISA 1`). The encodings in §13 are
the ones the emulator decodes and [../kr216-isa.md](../kr216-isa.md) specifies; the
frozen ISA document is authoritative where the two differ. Section 16 records the
places where the emulator, the linker and the older documents disagree.

**Tool version:** `kr216 0.1.0 (ISA 1, container 1, host ABI 1, debug 1)`, under
the family surface `krvm surface 2 (schema 2)`.

**Tool versions in this tree:** `krc 0.2.0`, `krld 0.2.0`, `kr216 0.1.0`. The
repository's root CMake project is `kr 0.2.0`; the release archive is named from
that version and carries the component versions above.

Related documents, each the owner of its subject:

| Subject | Owner |
| --- | --- |
| Instruction encodings, flags, traps, `SYS`, MMIO | [../kr216-isa.md](../kr216-isa.md) |
| Guest ABI: data model, calling convention, frames, aggregates, C++ exceptions and RTTI | [../../../krc/docs/abi-kr216.md](../../../krc/docs/abi-kr216.md); ADRs [0053](../../../krc/docs/decisions/0053-kr216-target-profile.md), [0055](../../../krc/docs/decisions/0055-kr216-exception-descriptor.md), [0056](../../../krc/docs/decisions/0056-kr216-64-bit-calling-convention.md) |
| Text display ABI and the kr216 `SYS 5` binding | [../kr216-display.md](../kr216-display.md); the common command and cell model in [../../../krcm/docs/display-abi.md](../../../krcm/docs/display-abi.md) |
| Host calls, the file sandbox and the guest C wrappers | [../../../krc/docs/host-services.md](../../../krc/docs/host-services.md) |
| `K216` image container, KRO object format and relocations | [../../../krc/docs/object.md](../../../krc/docs/object.md); [ADR 0054](../../../krc/docs/decisions/0054-kr216-image-container.md) |
| Compiler command line, assembler syntax, linker, libc and the C++ standard-library subset | [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) (current; the imported [krc-user-manual.md](../../../krc/docs/krc-user-manual.md) is historical), [stdlib.md](../../../krc/docs/stdlib.md) |
| KDBG symbol and debug format | [../../../krc/docs/symbols.md](../../../krc/docs/symbols.md) |
| Family CLI, exit policy and the intended per-machine differences | [../../../cli-contract.md](../../../cli-contract.md) |
| The living gap register | [../../../gaps.md](../../../gaps.md) |
| Debugging instruments and the trap report | [../debug-instruments.md](../debug-instruments.md) |
| In-VM debugger (`dbg`), loading sources and the debugger window | [KRDbgUserGuide.md](../../../debugger/docs/KRDbgUserGuide.md) (current guide), [dbg-command.md](../../../docs/dbg-command.md) (design), [dap.md](../../../debugger/docs/dap.md) |
| Plan and pre-merge implementation history (historical; not a current-state reference) | [../kr216-plan.md](../kr216-plan.md), [../kr216-impl.md](../kr216-impl.md) |
| Guest tests and fixtures that exercise this document | [../tests/](../tests/), [../src216/](../src216/) |

## Contents

1. [The toolchain](#1-the-toolchain)
2. [Running a program](#2-running-a-program)
3. [Assembly and linking](#3-assembly-and-linking)
4. [C and C++](#4-c-and-c)
5. [Architecture](#5-architecture)
6. [Flags and condition codes](#6-flags-and-condition-codes)
7. [Traps and the exception frame](#7-traps-and-the-exception-frame)
8. [Memory map and image layout](#8-memory-map-and-image-layout)
9. [Calling convention](#9-calling-convention)
10. [Floating point](#10-floating-point)
11. [Host services and the text display](#11-host-services-and-the-text-display)
12. [Programming patterns](#12-programming-patterns)
13. [Instruction reference](#13-instruction-reference)
14. [Debugging, KDBG and the debugger](#14-debugging-kdbg-and-the-debugger)
15. [Examples](#15-examples)
16. [Limitations, gaps and conformance notes](#16-limitations-gaps-and-conformance-notes)

---

## 1. The toolchain

KR216 ships as one host executable, `kr216.exe` on Windows and `kr216` on Linux,
that contains the emulator, the disassembler, the `size` command, the in-process
debugger and the text-display presenter. It does not compile, assemble or link.
Guest C and C++ is compiled by **krc**, assembled by the krc assembler or
`krld`, and linked by **krld** or `krc image`; all five tools are built from this
tree. The Windows executable uses the Win32 window layer; the Linux executable
links the SDL2 window layer. A build configured with `KR216_DISPLAY=OFF` links no
presenter and is the headless path (§2.5).

### 1.1 Building the merged tree

The root presets configure, build and test the whole tree: the host layer
(`krcm`), the compiler and linker (`krc`, `krld`), and the three VMs (`kr32`,
`kr216`, `kr232`). From a Developer PowerShell for VS 18 on Windows:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

```sh
# Linux (from an ext4 checkout or mirror)
cmake --preset linux-gcc-debug
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug
```

Use the `windows-msvc-release` / `linux-gcc-release` presets for release builds.
The default presets fill a canonical collection through the `kr_bin` target:

| Collection | Built by | Contents |
| --- | --- | --- |
| `<repo>/bin` | Release preset | `krc`, `krld`, `kr32`, `kr216`, `kr232`, and `share/krc/sysroot` |
| `<repo>/bin/debug` | Debug preset | the same five executables and staged sysroot |

The canonical collection is a working toolchain root for the debugger: `bin/krc`,
`bin/krld` and `bin/share/krc/sysroot` are the prefix it recognises when it
resolves recorded source paths and passes as `--sysroot` for `--load`. A plain
`krc` invocation does not search `bin/share/krc/sysroot` itself; pass
`--sysroot=bin/share/krc/sysroot` (see
[KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md)). The check and
sanitizer presets set `KR_BIN_COLLECT=OFF` and never overwrite either collection.
The host tests build guest images through the in-tree compiler, so a configure
with all three VMs and the compiler in-tree needs no external prefix.

The release archive built by `scripts/release.ps1` / `scripts/release.sh`
installs the Release prefix and packs it as one deterministic
`kr-<version>-<platform>.zip`; `scripts/verify-release.*` builds it twice,
compares the archives and runs the packaged tools.

### 1.2 Release layout

The archive produced by `scripts/release.*` has this layout:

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
`scripts/verify-release.*` unpacks one archive, checks `--version` and
`dbg --headless` for all three VMs, and compiles, links and runs a guest with the
packaged tools and sysroot. Archives are build output and are not committed.

The next release layout, exercised by the release-layout trial, keeps that host
prefix and adds the guest source trees beside it:

```text
kr/
  bin/                  the five tools
  examples/             portable and target-specific guest examples
  runtime/<target>/     guest runtime sources (crt0, libc, display, syscalls, eh)
  kros/<target>/        OS/kernel/BIOS sources and built images
  include/ lib/         host SDK
  share/krc/sysroot/    headers and prebuilt runtime objects
  share/doc/kr/         release documents, including this reference
```

In that layout the debugger's default source root is the installed prefix
(`bin/` beside `share/krc/sysroot/`), so recorded paths such as
`examples/kr216/virtual.cpp`, `runtime/kr216/libc.c` and `share/krc/sysroot/...`
resolve without `--source-root` even when the VM is started from another working
directory. In the repository the same sources are under `vm/kr216/examples/`,
`krc/targets/kr216/runtime/` and `bin/share/krc/sysroot/`; the `kros/kr216/`
directory is a placeholder in the trial (KR216 has no OS image). Where this
document names `runtime/kr216/...` or `examples/...`, those are the release
paths; the repository equivalents are the paths above.

### 1.3 Command summary

```text
krvm surface 2 (schema 2)
kr216 0.1.0 (ISA 1, container 1, host ABI 1, debug 1)
```

`kr216 --version` prints those two lines; `--help` prints
`Surface 2 - krvm surface 2 (schema 2)` followed by the usage and option table;
`--dump-schema` prints the family document (`schema_version: 2`), byte-identical
from any of the three VMs and recording the `kr216` trait tuple.
There is no `version` command, no `run` alias, no `debug`/`gui`/`dap`/`shell`
command and no separate `kr216-dis` executable. The commands are (plus the
driver-handled `help` form):

| Command | Purpose |
| --- | --- |
| `vm <image>` | load and run a `.kr216` executable |
| `dis <image>` | disassemble the executable sections, no execution |
| `size <image>` | print the section table, entry and image base |
| `dbg [<image>]` | debug an image in the embedded krdbg window; `--load <source>` builds and debugs a source |
| `help [<command>]` | print help; `help <command>` narrows it to that command |

`help`, `--help`, `--version` and `--dump-schema` are handled by the driver. Usage,
option and host errors are one `<vm>: ...` line on stderr with status **125**;
`--help` and `--version` exit 0. The process status policy is one policy on all
three machines: the guest's own status verbatim, **124** for instruction-budget
exhaustion, **125** for a usage or host error, **126** for an unhandled trap.
A guest that exits 124, 125 or 126 is indistinguishable from the corresponding
host stop.

### 1.4 Building a guest image

```text
source.c ──krc -c --target=kr216──> source.kro ──krld──> program.kr216
source.cpp ──krc -c --target=kr216──> source.kro ──krld──> program.kr216
source.s ──krc image / krld──> program.kr216
```

`krld` assembles `.s` input itself, links `.kro` objects, resolves the default
entry symbol `_start`, and writes the `K216` container. `krc image --target=kr216`
uses the same linker and accepts objects, assembly and `ar` archives. There is no
implicit runtime: link the KR216 runtime objects (startup, syscalls, libc, the
selected printf source, display and exceptions) or the link fails with undefined
symbols (§1.5). Runtime objects and the guest program are compiled for
`--target=kr216`; the target defaults to `kr32` otherwise.

The linked image is made of per-function `.text.<name>` sections, so the normal
KR216 link passes `--gc-sections`: only code reachable from `_start` (and from
`.init_array`/`.fini_array`) is loaded. Without GC the whole runtime is loaded;
with a printf/float program that can pass `0x9000`, leaving little heap in the
64 KiB space. The current `LinkRuntime`, `BuildGuestProgram` and
`BuildAndRunKr216` CMake helpers pass `--gc-sections` by default for KR216.

The default image base is **`0x0200`** and the default entry is **`_start`**; the
linker synthesises `.reset` at `0x0100` holding the entry. `krld --help` names
the default as `0x200` for kr216 and kr232, matching the effective default — used
by `krld`, `krc image`, the shipped images and `size`, and recorded by
[KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) — which is the
target-4 default in `krc/src/toolchain/toolchain.cpp`. Pass `--base=ADDR`
explicitly if a test needs a different layout.

### 1.5 Runtime objects and prebuilt objects

The KR216 guest runtime is six sources (the printf source is selectable). They are in
`krc/targets/kr216/runtime/` and copied into
`share/krc/sysroot/kr216/lib/` of the canonical collection:

| Object | Source | Supplies |
| --- | --- | --- |
| startup | `crt0.s` | `_start`, `.init_array`/`.fini_array` walk, `main` call, `SYS 0` exit |
| syscall stubs | `syscalls.s` | `__krc_exit`, `__krc_write`, `__krc_sleep`, `__krc_display`, `__krc_file_*`, `__krc_memory_request` |
| C library | `libc.c` | `malloc`/`calloc`/`realloc`/`free` (shared family heap, first-fit with splitting and coalescing; §8.2), `_heapwalk`, strings, `getchar`, file wrappers, 32/64-bit arithmetic helpers, C++ exception support |
| printf | `printf_standard.c` (default) or `printf_minimal.c` | The public printf family selected by the catalog's required `printf` group; see §4.5 for the Minimal subset |
| display wrappers | `display.c` | `display_*` over `SYS 5` (the C runtime's stdio routing) |
| exception walker | `eh.s` | `__cxa_throw`, `_Unwind_Resume`, the `.cpp_except` walk and landing-pad entry |

Include all six in the normal runtime link, choosing exactly one printf source;
`--gc-sections` then drops whatever
the program does not reach. `libc.c` references the display, syscall and
exception helpers, so omitting an object that a retained function needs is a link
error, not a smaller image. The runtime source recipe for the source tree is:

```powershell
$root = (Get-Location).Path                  # repository root
$sysroot = "$root\bin\share\krc\sysroot"     # canonical collection's sysroot
$rt = "$root\krc\targets\kr216\runtime"
$out = "$root\examples\build\kr216"
New-Item -ItemType Directory -Force $out | Out-Null

$common = @("-c", "--target=kr216", "--source-root=$root", "--sysroot=$sysroot")
& .\bin\krc.exe @common "$rt\crt0.s"     -o "$out\crt0.kro"
& .\bin\krc.exe @common "$rt\syscalls.s" -o "$out\syscalls.kro"
& .\bin\krc.exe @common "$rt\eh.s"       -o "$out\eh.kro"
& .\bin\krc.exe @common "$rt\libc.c"     -o "$out\libc.kro"
& .\bin\krc.exe @common "$rt\display.c"  -o "$out\display.kro"
& .\bin\krc.exe @common "$rt\printf_standard.c" -o "$out\printf_standard.kro"
& .\bin\krc.exe @common "$root\vm\kr216\examples\virtual.cpp" -o "$out\virtual.kro"
& .\bin\krld.exe --target=kr216 --gc-sections "$out\crt0.kro" "$out\syscalls.kro" `
  "$out\eh.kro" "$out\libc.kro" "$out\display.kro" "$out\printf_standard.kro" "$out\virtual.kro" `
  -o "$out\virtual.kr216"
& .\bin\kr216.exe vm "$out\virtual.kr216" --display null --dump display --max-steps 1000000
```

`--source-root=$root` records debug paths relative to the root; the debugger
resolves them from a release prefix or the repository root (§14). `--sysroot`
is needed for the guest headers. In a release layout the same files are at
`share/krc/sysroot`, `runtime/kr216/` and `examples/`; change the first three
path variables and the example source accordingly. For a build that ships
prebuilt runtime objects (the trial release layout stages them at
`share/krc/sysroot/kr216/lib/prebuilt/{crt0,syscalls,eh,libc,display,printf_standard}.kro`),
skip the six compile lines and link those six `.kro` files instead; the rest of
the line, including `--gc-sections`, is unchanged. The trial's portable examples
use that prebuilt recipe; a catalog project selecting `printf-minimal` compiles
`printf_minimal.c` instead of using the Standard prebuilt object.

---

## 2. Running a program

### 2.1 Invoking `kr216`

```powershell
.\bin\kr216.exe --version
.\bin\kr216.exe size .\examples\build\kr216\virtual.kr216
.\bin\kr216.exe dis  .\examples\build\kr216\virtual.kr216
.\bin\kr216.exe vm   .\examples\build\kr216\virtual.kr216 --display null --dump display --max-steps 1000000
```

```sh
./bin/kr216 vm ./examples/build/kr216/virtual.kr216 --display null --dump display --max-steps 1000000
```

The image's own header decides how it is loaded, not its name. A file beginning
with the `K216` magic is read as a container: allocated sections are copied to
their absolute addresses, `.bss` is zeroed, the entry is written to the reset
word at `0x0100`, and the machine is reset. There is no flat-image mode and no
`--base`/`--flat`: a `.s`, `.c`, `.md` or other non-container file passed to
`vm`, `dis` or `size` is rejected with `kr216: image: bad magic, expected K216`
(status 125), and a container for another target or ABI version is rejected by
name. A relocatable object is not an executable and is rejected. Passing a
source file to `vm` does not assemble or compile it.

`dis` prints each executable, allocated, non-`nobits` section as
`; <name> at <addr>, <n> bytes` followed by `ADDR: bytes  mnemonic`; a reserved
encoding prints `.byte` (or `?` for a truncated tail) rather than a guessed
instruction. `size` prints one `container:` line and one line per section:

```text
container: entry=0x0200 base=0x00000200 sections=2
  .reset           addr=0x0100 size=     2 align= 2 type=1 flags=0x0001
  .text            addr=0x0200 size=     4 align= 2 type=1 flags=0x0005
```

`base` is the container's diagnostic image base; sections carry absolute
addresses. `.kdbg` is reported at address `0` with debug flag `0x0008` and is not
loaded.

`--dump disassembly` (on `vm`) prints the executable sections before the run in
the same `ADDR  bytes  mnemonic` shape, for example
`0200  58 00 00  ld r8, #0x0`.

### 2.2 Startup state

Before the first instruction the runner establishes the following, for every
loaded image:

| Item | Value |
| --- | --- |
| `PC` | the container entry, also written to the word at `0x0100`; reset loads it from there |
| `SP` (`R15`) | `0xFEF0` |
| `FP` (`R13`) | 0 |
| `EFP` (`R12`) | 0 |
| `FLAGS` (`R11`) | 0: `Z`, `N`, `C`, `V`, `I` and `T` clear |
| `R0` | constant 0; reads as 0, writes discarded |
| `R1` | constant 1; reads as 1, writes discarded |
| `R2`–`R10` | zero in the emulator; **undefined** architecturally — do not rely on zero |
| `F0`–`F3` | zero in the emulator; **undefined** architecturally |
| control state | no paging, no control registers, no transform stack, no tile file |

The loader copies every allocated section, zeroes every `nobits` section (so
`.bss` is zero before `_start`), writes the entry into `0x0100` and resets the
machine. The reset rule is `PC = [0x0100]`, `SP = 0xFEF0`, `FP = EFP = 0`,
`FLAGS = 0`; the emulator clears the other registers and FP registers rather than
leaving stale values. The ISA calls them undefined; a guest that assumes zero is
depending on the emulator, not the architecture.

A normal C or C++ image links `crt0.s` first at `0x0200`. `_start` (in `crt0.s`)
runs `.init_array` in ascending address order, sets `R2 = 0` and `R3 = 0`, calls
`main`, saves the returned status on the stack, runs `.fini_array`, restores the
status in `R2`, sets `R7 = 0` and executes `SYS` (`exit`). `.bss` is zeroed by
the loader, not by `crt0`; `main` does **not** receive `argc`/`argv` (the
`(void)main` and `argc`/`argv` shapes both see `R2 = 0`, `R3 = 0`). Guest
arguments after `--` are accepted by the grammar and delivered to the driver's
`RunContext`, but KR216 has no guest argument service: the runner ignores them
and `main` sees none.

### 2.3 Output and stop behaviour

**Current common stdio contract (ADR 0091).** `stdin`, `stdout` and `stderr` are
real `FILE` objects with descriptors 0/1/2; `printf` is `fprintf(stdout)`, and
`puts`, `putchar`, `putc(stdout)`, `fputs` and `fwrite(stdout)` use the same
stdout stream. Default stdout and stderr both write the text display as separate
streams, and a normal `vm` run mirrors display-bound stdout to host stdout and
stderr to host stderr. Guest `freopen` redirection suppresses the display copy
and its mirror; `dbg`, DAP and HTTP never host-mirror guest stdio, and direct
`display_put*` calls never use stdout/stderr. The display transcript and report
switches below still control how the run describes that screen.

The text display is also the default destination of guest stdout and stderr
through their `FILE` streams. `getchar`/`getc` poll the host line editor. The
**console** (`SYS 1`/`SYS 2`, the `0xFF00`/`0xFF02`/`0xFF04` registers and
`__krc_debug_write`) is a separate debug serial port. A headless run with only
display output shows nothing on stdout unless you ask for the screen; console
bytes are printed to stdout at the end unless `--console` streams them:

- `--dump display` prints `console:` followed by the console bytes, then
  `display:` followed by the screen rows as text;
- `--screenshot PATH` writes the final screen as a binary P6 PPM;
- `--console` streams console output to stdout as it is produced and reads
  console input from stdin;
- without `--console` or `--dump display`, the console bytes are written to
  stdout once at the end of the run.

For a program that prints `Hello, KR216!`:

```text
console:

display:
Hello, KR216!
kr216: display: null backend 800x630, 1 present, presentation hash 5930505250331255309
```

The `display:` line is a diagnostic on stderr; `console:`/`display:` rows are on
stdout. The backend name is `null`, `win32` or `sdl2` as compiled.

A run does **not** print a register trailer and does not print `HALTED`. The stop
is reported by one of these paths:

| Stop | Output | Process status |
| --- | --- | --- |
| `SYS 0` (`exit`) | no stop line; guest status is returned | the value in `R2` |
| `HALT`, or a store to `0xFF20` | stderr: `kr216: halted after N instructions` | **0** |
| `--max-steps N` exhausted | stderr: `kr216: instruction budget exhausted (N)`; `N` is the budget, not the count | **124** |
| unhandled trap | trap report on stderr (below) | **126** |
| display window closed by the user | stderr: `kr216: display closed after N instructions` | **0** |
| usage or host error | one `<vm>: ...` line on stderr | **125** |
| `--break` stop | break line(s) on stdout; see §14.3 | **124** (see §16) |

`HALT` and the `0xFF20` system word stop the machine but do not carry a status;
only `SYS 0` sets the guest exit status. A run with the default
`--max-steps 0` has no instruction limit; a caller that needs a bound passes one.
Falling off the end of the image is not an exit: execution continues into whatever
bytes follow, or into the null/reserved window, and faults.

A trap report names the first cause, not the handler the machine moved to:

```text
trap 4 (address error) at 0x0000 while reading 2 bytes
  pc 0x4CB3
  fp=0xFEE6 sp=0xFEE0 r2=0x0000 r3=0x0000 r4=0x0002 r5=0x0000
  r6=0x0000 r7=0x0005 r8=0x0000 r9=0x0000
  stack:
    #0 0x4CB3
    #1 0x5983
    #2 0x021B
```

The `pc` line is the instruction that made the failing access. The stack walks
`[FP]`/`[FP+2]`; when that chain yields fewer than two frames, the report scans
the words above the interrupted `SP` and prints every address that lands inside a
known function as `(candidate)`. `--symbols <file>` (the text listing
`krc --dump-symbols image` writes) appends function labels and enables the
candidate names; without it the addresses are unlabelled. `sp=` is the SP before
the trap frame was pushed. A fault that cannot build a frame stops the machine
with the original cause; there is no double-fault path (§7).

`--stats` prints one family-shaped line on stdout after the run:

```text
stats: instructions=1040 cycles=1040 traps=0 steps=1040
```

`instructions` and `steps` are the retired instruction count, `cycles` the
free-running counter (one per retired instruction on this machine), and `traps`
is `1` when the run stopped on a trap and `0` otherwise.

### 2.4 `vm` options

The option table is the family surface 2 table. Defaults and per-machine
support are printed by `--help` and published by `--dump-schema`; every option
below is parsed by this VM. Options take separate words: `--display null`, not
`--display=null`; the equals form is an unknown option (status 125).

| Option | Meaning |
| --- | --- |
| `--max-steps <n>` | instruction budget; `0` (default) means no limit |
| `--trace` | print `0xPC: 0xWORD` before each instruction |
| `--trace-tail` | at the end, print the last instruction addresses, oldest first |
| `--trace-leave` | print a `RET` whose target is outside the executable sections, with the stack words |
| `--trace-sp` | print when `SP` becomes odd or below `0x0100` |
| `--trace-fault` | print `fault pc=... vector=... address=...` on a new trap |
| `--stats` | print the family `stats:` line after the run |
| `--symbols <path>` | function labels for the trap report and break/watch output |
| `--break <addr>`, `--break-max <n>` | stop at `addr`; print `r2`–`r9`, `fp`, `sp`; default max 1 hit |
| `--watch <addr>` | print every step that changes the word at `addr` |
| `--watch-page <addr>` | watch all 4096 bytes of the page containing `addr` (`addr & 0xF000`) |
| `--watch-fp` | print whenever `FP` changes |
| `--console` | stdin becomes the console input and console output streams to stdout |
| `--console-input <text>` | text preloaded for `SYS 2` / the `0xFF02` console register |
| `--console-inputfile <path>` | as above, from a file; CRLF is normalised to LF |
| `--display-input <text>` | text queued for the display line editor, one line at a time |
| `--display-inputfile <path>` | as above, from a file; CRLF is normalised to LF |
| `--display <auto\|window\|null>` | presentation backend; default `window` |
| `--display-font-scale <50..200>` | text cell scale in percent; default `130`; out of range is a named usage error |
| `--screenshot <path>` | write the final display as a binary P6 PPM |
| `--dump <display\|disassembly>` | repeatable; `display` prints the console/display sections, `disassembly` prints executable sections before the run |
| `--fs-root <path>` | sandbox root for guest file paths; default `.` |
| `--fs-quota <size>` | byte quota for guest writes; default `1M`; `0` is unlimited |
| `--fs-read-only` | reject every guest write and write-open |

The family options map to named "not applicable" rejections on this machine,
with status 125 and no run: `--base` (`kr216 images are self-addressed`),
`--flat` (`kr216 images carry their own addresses`), `--user` (no user image),
`--ram` (`kr216 memory is fixed by its image`), `--serial-input`,
`--serial-inputfile`, `--keyboard-input`, `--keyboard-inputfile` (no such
device), `--display-source` (`kr216 presents text only`) and `--fs-disable`
(retired with kr16). `--dump frame-hash` is not a KR216 dump kind and is rejected
with a value error naming `display, disassembly`.

### 2.5 Display, input and presentation

The display is host-owned text memory (`80 x 30` cells by default, XRGB8888
colours, white on black). The guest has no screen memory and no cell-readback
command; it writes cells through `SYS 5` (§11.2). Display is on by default: a
run with no `--display` and no `--screenshot` presents in the platform window.
Automated callers pass `--display null` explicitly; omitting it is neither
headless nor bounded. `--screenshot` without `--display` stays headless and
writes the image without opening a window.

| Value | Effect |
| --- | --- |
| `auto` | the compiled backend (Win32 on Windows, SDL2 on Linux) |
| `window` | require a platform window; the default, and a host error if no window backend is compiled |
| `null` | the null backend: the device still runs, with no window |

`--display headless` is not accepted by the surface parser; use `--display null`.
`--display-source` is not applicable: KR216 presents text only.
`--display-font-scale` is a percentage in `50..200`, default `130`; 130% composes
10x21-pixel cells, so the default 80x30 grid opens at 800x630, while 100% is the
native 8x16 cell. The window opens at the scaled natural size; the value is
validated, not clamped. A window that cannot open is a host error (125), not a
silent fallback to headless. In a build with `KR216_DISPLAY=OFF`, only
`--display null` works; the default window, `auto`, `window` and `--screenshot`
produce `kr216: display support is not built` (125).

Input is split the same way as output:

- **Display input** (`--display-input`, `--display-inputfile`) feeds the host
  line editor, one line at a time, once the guest's `SYS 5 READ_LINE` has armed
  it. When the script is exhausted the host closes the input source, so a
  `getchar` loop observes `-4`/EOF. A final line without a newline is delivered
  as the last line on close. The guest's `getchar`/`getc` sees completed lines;
  the guest never echoes.
- **Console input** (`--console-input`, `--console-inputfile`, `--console`)
  feeds only `SYS 2` and the `0xFF02` register. `--console` reads stdin one line
  at a time when the queued input is exhausted and streams console output to
  stdout. It does not drive stdio or the line editor.
- **Window input** forwards typed printable text, Backspace, Tab, Enter, Escape,
  Left and Right to the display device, and mouse clicks to the click queue.
  Window resize changes the host grid when the guest has not locked it; a guest
  that calls `SYS 5 SET_GRID` with `locked = 1` owns the geometry and the window
  snaps back to it.

At the end of a presented run the emulator prints one diagnostic on stderr:

```text
kr216: display: <backend> backend <W>x<H>, <n> present(s), presentation hash <FNV-1a>
```

The backend is `null`, `win32` or `sdl2`; the hash and any PPM are deterministic.
A `--screenshot` writes the last presented image as a binary P6 PPM; failure to
write it is a host error (125). The screenshot is taken after the final pump, so
it describes the screen the guest left behind.

### 2.6 Debugging front ends

`kr216 dbg <image>` opens the windowed debugger in the same executable;
`kr216 dbg --load <source>` builds the source with krc and loads the result.
`kr216 dbg --headless --frames 1` renders and exits, and `--print-status` prints
the pause state and frame hash. `--symbols` on `vm` is a plain function listing,
not the debugger's KDBG reader; the debugger uses the `.kdbg` section of the
image. See §14 for the options, KDBG, the debug instruments and the trap report.

---

## 3. Assembly and linking

Assembly and linking are not part of `kr216`. `krld` assembles `.s` sources and
links `.kro` objects into the `.kr216` image that `kr216` runs, and `krc` emits
the assembly. The source format, directives, aliases, relocation rules and
linker options are owned by [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md)
(current; the imported [krc-user-manual.md](../../../krc/docs/krc-user-manual.md)
is historical); the container those tools write is [ADR 0054](../../../krc/docs/decisions/0054-kr216-image-container.md)
and [../../../krc/docs/object.md](../../../krc/docs/object.md).

Two consequences matter to a reader of this document:

- The mnemonics and operand forms in §13 are what the emulator decodes and the
  disassembler prints; the assembler is lowercase and accepts most of the same
  spellings. The encodings themselves are [../kr216-isa.md](../kr216-isa.md)'s.
  The current krc assembler emits a subset of the encodings — in particular it
  emits the generic `F0` form only for `LEA`, and it does not accept `set<cond>`,
  `clr`, generic `mov Rd, #imm16`, absolute byte loads/stores or memory-target
  `jmp`/`call`; §13.1 lists the decode-only forms. Where the assembler and the
  disassembler spell an instruction differently, §13 shows the accepted
  assemble form and notes the disassembler's output.
- A flat image is not accepted. Assemble or compile to a `K216` container and
  run that; passing a `.s` file to `vm` loads its text as an image and is
  rejected with `image: bad magic, expected K216`.

`krld` options that matter for a guest build:

| Option | Meaning |
| --- | --- |
| `--target=kr216` | target for `.s` inputs (the linked objects decide the image target); default `kr32` |
| `--entry=NAME` | entry symbol; default `_start` |
| `--base=ADDR` | image base; the KR216 default is `0x0200` (see §1.4) |
| `--gc-sections` | drop sections not reachable from the entry and the `.init_array`/`.fini_array` roots; the normal KR216 link |
| `--source-root=DIR` | rewrite debug source paths still absolute under `DIR`; the compiler can record them relative already |
| `--layout=FILE` | place named sections from `NAME ADDRESS` lines |
| `--print-size` | print section addresses, sizes and alignment |
| `--map=FILE` | deterministic image map (`krc image -l` writes a linked listing) |

`krc image --target=kr216 [--gc-sections] objects... -o image.kr216` runs the
same link from the compiler driver, assembles `.s` inputs, accepts archives and
appends `.kr216` when `-o` has no suffix. A suffix naming another target is
refused (`krc image: 'program.kr216' says kr216 but --target is kr32`). `krld`
never appends a suffix: its `-o` is used exactly.

The default base and entry leave `0x0100`–`0x01FF` for the reset vector and trap
vectors, and put `crt0`/`.text` at `0x0200`. The linker synthesises the `.reset`
section at `0x0100`; a user `.reset` section is the linker's, not yours. KRO
target ID 4 is little-endian, uses 16-bit target addresses and 64-bit canonical
header/relocation fields, and relaxes `CALL rel9` to `CALL addr16` when the
short branch does not reach. A `.s` file that defines `_start` and uses only
architecture instructions needs no runtime; a C or C++ program links the runtime
objects of §1.5.

`krc --dump-symbols image.kr216` decodes the embedded KDBG and prints sources,
lines, functions, types and variables. That text is also the input
`--symbols` expects: the emulator reads only the `function NAME 0xSTART-0xEND`
lines for trap labels. Without KDBG a raw `.kr216` still loads and runs; the
debugger and labelled trap reports need the debug payload, and a sidecar cannot
replace it for `--symbols`.

---

## 4. C and C++

`krc` compiles C11 and the C++17 subset for KR216; `krld` links the result
against the runtime and the shared headers in the krc sysroot. Standard input
and output are the text display; `printf`, `malloc`, the string routines,
32/64-bit arithmetic helpers, exceptions and RTTI are KR216 code running on KR216
instructions. The language surface, headers, optimizations and diagnostics are
owned by [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) (current; the
imported [krc-user-manual.md](../../../krc/docs/krc-user-manual.md) is historical);
the shipped standard-library subset is [../../../krc/docs/stdlib.md](../../../krc/docs/stdlib.md).

### 4.1 Data model

KR216's model is `Ip16Long32`: 16-bit pointers and `int`, 32-bit `long`, 64-bit
`long long`/`intmax_t`, binary32 `float` and binary64 `double`.

| Type | Size | Alignment | Notes |
| --- | ---: | ---: | --- |
| `char`, `signed char`, `unsigned char` | 1 | 1 | plain `char` is signed |
| `short` | 2 | 2 | |
| `int` | 2 | 2 | `INT_MAX` is 32767 |
| `long` | 4 | 4 | two 16-bit words; argument/result in a register pair |
| `long long` | 8 | 8 | four 16-bit words; division is a runtime helper |
| pointer, reference, member pointer | 2 | 2 | 64 KiB address space |
| `float` | 4 | 4 | stored binary32; strict binary32 arithmetic |
| `double` | 8 | 8 | binary64 |
| `long double` | 8 | 8 | alias for `double` |
| `size_t`, `ptrdiff_t` | 2 | 2 | 16-bit; container sizes are capped at 65535 |
| `wchar_t` | 2 | 2 | `char16_t`/`char32_t` are 2/4 |
| `intmax_t` | 8 | 8 | follows `long long` |
| record | sum of fields, rounded to the widest field's alignment | widest field | no packing beyond declared units |
| array | element size x count | element alignment | |

`float` arithmetic is strict binary32: a value is widened to binary64 on load,
the operation runs in the binary64 datapath, and `FRND` rounds the result back to
binary32 precision before it is used. The data model is fixed by
[ADR 0053](../../../krc/docs/decisions/0053-kr216-target-profile.md) and the
[ABI appendix](../../../krc/docs/abi-kr216.md); the target descriptor is the
normative source, and `krc --list-targets` reports
`kr216  register  pointer=16  data=ip16-long32  backend=yes`.

### 4.2 Compiling and linking

```powershell
& .\bin\krc.exe -c --target=kr216 --sysroot .\bin\share\krc\sysroot `
    --source-root=$((Get-Location).Path) .\vm\kr216\examples\containers.cpp `
    -o .\examples\build\kr216\containers.kro
```

- `-c` writes a KRO object; without `-o` the name is the source stem plus
  `.kr216.kro` (`hello.kr216.kro`).
- `-S` writes assembly; `krc` is the assembler driver for `.s` input to
  `krld`/`krc image`. A bare `krc --target=kr216 file.c` with no stage flag writes
  `file.kr216.s` (the KR216 profile's default); use `-c` for an object.
- `-O1` is the default; `-O0` keeps every value in a frame slot and is the
  debugging level; `-O2` and `-Os` are available. `-O2` is not supported for
  source-level debugging on KR216 or KR232; debug at `-O0` or `-O1`.
- `-std=c++17` selects C++ for any source; `-std=c11` is the C default.
- `--sysroot` is the staged sysroot (`bin/share/krc/sysroot` in the canonical
  collection, `share/krc/sysroot` in a release). `--source-root` must be an
  absolute directory; every recorded absolute path must be under it or covered
  by a `--root-map`, or the compile refuses unless `--record-absolute-paths` is
  given.
- `--dump-symbols image.kr216` decodes KDBG; `-fsyntax-only`, `-E` and
  `--dump-ast`/`--dump-ir` are available for compiler work.

The link step is the runtime link in §1.5. `krld`/`krc image` do not inject a
runtime for you; `crt0` supplies `_start`, `libc` supplies the C/C++ helpers,
`syscalls`/`display` the host trampolines and `eh` the exception walker. A
program that links without `crt0` must provide its own `_start` or entry and its
own exit path; the reset `SP` is already `0xFEF0`. With `--gc-sections` the
image keeps only the reachable parts of the per-function runtime.

`main` is `int main(void)` in the usual case; `crt0` passes zeros in `R2`/`R3`
(§2.2) and returns the value from `main` as the exit status. A program can call
`_Exit`/`exit` only if it links an implementation; the kr216 runtime does not
define `exit` — `crt0` exits through `SYS 0` directly.

### 4.3 Language and C++ support

The C++ front end implements the C++17 subset described in the user manual:
classes, single inheritance, virtual functions and dispatch, RTTI, exceptions,
constructors, destructors with block-scope cleanup, `new`/`delete` including
arrays, default copy construction and assignment, references, `nullptr`, `auto`,
`decltype`, range-`for`, scoped enums, `constexpr`, and function, class and
non-type template parameters. Multiple inheritance, virtual bases and `dynamic_cast`
between sibling types are deferred (§16).

C++ runtime behaviour on KR216:

- **`new`/`delete`** lower to `malloc`/`free`; the runtime's `malloc` is the
  shared family heap over `__heap_start`..`__heap_end` (four-byte block headers,
  2-byte-aligned requests, first-fit reuse with splitting and coalescing, and a
  free block that reaches the bump cursor returned to the top; §8.2). The heap
  is not compacted, so external fragmentation can still exhaust it; `new`
  returns null when no block fits and the program should check before using it.
- **Global constructors** run from `.init_array` before `main` and global
  destructors from `.fini_array` after `main`; `crt0` walks both arrays and then
  calls `__krc_run_atexit` on a return from `main`. `atexit`, `exit`, `_Exit`,
  `abort`, `at_quick_exit` and `quick_exit` are provided by the runtime;
  `_Exit`/`abort` skip handlers and `quick_exit` runs only its own handlers.
  There is still no `__cxa_atexit`/`__cxa_guard_*` implementation, so C++
  runtime destructor registration and function-local static guards are not
  provided.
- **RTTI and exceptions** use the table layouts and landing-pad state in §9.6.
  A program that throws links `eh.s`; without it the throw helpers are undefined.
  An uncaught exception exits with status **134**.
- **Templates** are instantiated by the compiler; there is no separate template
  library beyond the shared headers in the sysroot.

### 4.4 C++ standard-library subset

The sysroot ships the freestanding subset documented in
[../../../krc/docs/stdlib.md](../../../krc/docs/stdlib.md). For KR216 the useful
parts are:

- `<string>`: heap-owned byte string with construction, copy/move, assignment,
  `c_str`, `data`, `size`, `operator[]`, `clear`, `reserve`, `push_back`,
  `pop_back`, `append`, `operator+=`, `find`, `compare`, `==`, `!=`, `+`.
  `substr`, `rfind`, `insert`, `erase` and the other relational operators are
  absent; `npos` is an enumerator (`-1`) and `size_type`/`iterator` typedefs are
  absent.
- `<vector<T>>`: default, copy and move construction/assignment, `size`,
  `capacity`, `empty`, `operator[]`, `at`, `front`, `back`, `data`, `begin`/`end`,
  `clear`, `reserve`, `resize`, `push_back`, zero-argument `emplace_back`,
  `pop_back`, the `insert` and `erase` slices. `at` throws `std::out_of_range`
  on KR216; `operator[]` is unchecked. A `vector` element must be
  default-constructible and copy-assignable; growth default-constructs and then
  assigns, and there is no allocator parameter.
- `<array>`, `<memory>` (`unique_ptr`), `<tuple>`, `<functional>`,
  `<stdexcept>`, `<typeinfo>` and `<utility>` (`move`, `swap`) as listed in
  `stdlib.md`. There is no `<iostream>`, `<sstream>`, `<algorithm>`, `<map>`,
  `<deque>`, `<list>`, `optional`/`variant`/`string_view`, filesystem or
  `initializer_list`.
- Containers allocate through the target runtime's `malloc` and release through
  `free`; the same shared family heap applies (§8.2), with splitting, coalescing
  and top absorption, so cleared or destroyed containers return their storage
  for reuse. An example that uses
  `std::string` and `std::vector<int>` is `vm/kr216/examples/containers.cpp` (§15).

### 4.5 C library and stdio

Guest stdio is the display: `putchar`, `puts` and `printf` write the screen;
`getchar` and `getc` read the host line editor. The console is the explicit
debug serial path (`__krc_debug_write`, `SYS 1`/`SYS 2`) and nothing in stdio
uses it.

The KR216 runtime (`libc.c`) defines this subset (plus the helpers it needs):

| Area | Implemented |
| --- | --- |
| Memory | `malloc`, `calloc`, `realloc`, `free` (shared family heap, first-fit with splitting and coalescing, `free(NULL)` safe), `_heapwalk` (`struct heap_info`), `memcpy`, `memmove`, `memset` (family `SYS 6`), `strlen`, `strcpy`, `strcmp`, `strncmp` |
| Formatted output | `printf`, `vprintf`, `fprintf`, `vfprintf`, `snprintf`, `sprintf`, `vsnprintf`, `vsprintf`, `dprintf`, `vdprintf`; flags `- 0 + space #`, decimal or `*` width/precision, length modifiers `h/hh/l/ll/z/j/t/L`, conversions `%% %c %s %d %i %u %o %x %X %p %f %F %e %E %g %G %a %A %n` |
| stdio and FILE streams | `putchar`, `puts`, `getchar`, `getc(stdin)` (one 256-byte display line buffer; `-1` at end of input); `fopen`, `fdopen`, `fclose`, `fread`, `fwrite`, `fseek`, `ftell`, `fgets`, `fputs`, `fputc`, `putc`, `fgetc`, `getc`, `ungetc`, `feof`, `ferror`, `clearerr`, `fflush`, `fgetpos`, `fsetpos`, `fileno`, `setvbuf`, `setbuf` over descriptors |
| Random | `rand`, `srand`, `sys_random` (32-bit LCG) |
| Host file API | `open`, `close`, `read`, `write`, `seek` over `SYS 35`–`39` |
| Time/serial | `sleep(unsigned long)` (milliseconds, `SYS 64`), `__krc_debug_write` |
| 32/64-bit arithmetic | `__krc_udiv32`/`sdiv32`/`urem32`/`srem32`, `shl32`/`shr32`/`sar32`, `negate32`, `__krc_mul64`, the 64-bit division/remainder/shift/negate helpers |
| FP conversion helpers | `__krc_f64_to_i32/u32/i64/u64`, `__krc_i32_to_f64/u32_to_f64/i64_to_f64/u64_to_f64` |
| C++ support | `__cxa_allocate_exception`, `__cxa_free_exception`, `__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow`, `__krc_eh_matches`, `__krc_dynamic_cast` in `libc.c`; `__cxa_throw` and `_Unwind_Resume` in `eh.s` |

The formatter handles the conversions, flags, width/precision forms and length
modifiers listed in the table. `%e`/`%E` and `%g`/`%G` normalize a finite double
to `[1, 10)`, round with the fixed-point digit engine, and spell scientific or
fixed notation; `%a`/`%A` print the exact 13 fraction nibbles by default and
round an explicit precision half-to-even. `%f`/`%e`/`%E`/`%g`/`%G` precision is
capped at 15, while an explicit `%a`/`%A` precision is capped at 20. An unknown
conversion prints its whole specifier. `fprintf`/`vfprintf` write the display
when the stream is the null `stdout`/`stderr` handle and write the file
descriptor otherwise; `dprintf`/`vdprintf` write a descriptor directly.
`FILE` objects from `fopen`/`fdopen` are unbuffered wrappers over SYS 35–39.

The printf family is selectable through the KR216 catalog's required one-of
`printf` group. `printf-standard` (`runtime/printf_standard.c`, default) is the
full formatter described here. `printf-minimal` (`runtime/printf_minimal.c`)
exports the same public entry points but interprets only `%d`, `%i`, `%u`, `%x`,
`%X`, `%s`, `%c` and `%%`; there is no flag, width, precision, length-modifier or
floating-point parsing. Any other `%` form is printed literally and consumes no
argument, and a trailing bare `%` prints one `%`. Projects that omit a `printf`
selection receive `printf-standard`.

The shared headers declare more than the KR216 runtime implements. In particular
`qsort`, `bsearch`, `strtol`/`strtoul`/`atoll`/`strtoll`/`strtoull`, `atoi`/
`atol`/`strtod`, the math functions in `<math.h>` (`fabs`, `fmin`, `fmax`,
`sqrt`, `floor`, `ceil`) and the `scanf` family are declared but not defined by
the KR216 runtime; a program that references them fails to link. In
`<stdio.h>`, `remove`/`rename`, `tmpfile`, `freopen`, `tmpnam` and `perror`
remain declared but not defined. The string/memory helpers (`strcat`,
`strdup`, `strncpy`, `strstr` and their siblings), `exit`/`_Exit`/`abort`/
`atexit`/`quick_exit`/`at_quick_exit`, `getline`/`getdelim` and
`__krc_assert_fail` (used by `<assert.h>`) are implemented.

---

## 5. Architecture

### 5.1 Machine state

| State | Width | Count | Notes |
| --- | ---: | ---: | --- |
| `R0` | 16 | 1 | constant 0; reads as 0, writes discarded |
| `R1` | 16 | 1 | constant 1; reads as 1, writes discarded |
| `R2`–`R10` | 16 | 9 | general registers; ABI roles in §9 |
| `R11` | 16 | 1 | flags: `Z`, `N`, `C`, `V`, `I`, `T` (§6) |
| `R12` | 16 | 1 | exception frame pointer (`EFP`), 0 when no trap is active |
| `R13` | 16 | 1 | frame pointer (`FP`) |
| `R14` | 16 | 1 | program counter (`PC`) |
| `R15` | 16 | 1 | stack pointer (`SP`), full-descending, even under the ABI |
| `F0`–`F3` | 64 | 4 | binary64 registers; not addressable by any address mode |

There are no control registers, no paging mode, no transform stack (`TSP`), no
tile/matrix registers, no atomics and no hardware interrupt sources other than
the timer compare interrupt (§8.3). The machine is a 64 KiB flat machine; the
only enforced windows are the null page, the I/O window and the reserved window
(§8.1).

`R0` and `R1` read as constants and discard writes even through an address mode
or `POP`. `R11`–`R15` are ordinary 16-bit registers with these exceptions:

- Writing `R14` (`PC`) by any instruction other than a jump, call, return, trap
  or `IRET` is discarded; the instruction stream continues with the next
  instruction. This keeps `MOV R2, PC` usable without turning arithmetic into
  control flow.
- Reading `R14` as a **register operand** yields the address of the next
  instruction (`PC + decoded length`). PC-relative memory operands are relative
  to the instruction's own address, as the ISA says (§13.1).
- `R12`, `R13` and `R15` take ordinary writes. `SP` is not hardware-aligned; the
  ABI keeps it even, but the machine accepts an odd value and unaligned accesses
  execute.

`FP` is mandatory in the ABI: there is no omit-frame-pointer profile, because
the unwinder and the debugger read `[FP]` and `[FP+2]`. The hardware does not
require it; a hand-written leaf function can use `FP` as a scratch register if
it does not need to be unwound through.

### 5.2 Datapath

Instructions fall into the variable-length classes of §13:

| Class | Form | Typical operations |
| --- | --- | --- |
| Short | 1 byte | `PUSH`/`POP` register, `INC`/`DEC`, indirect `CALL`, system instructions |
| Register | 3 bytes | `LD` immediate, absolute `LD`/`ST` |
| Compact | 2 bytes | register ALU and memory, short branches, `JMP`/`CALL`/`RET` |
| Normal | 2–3 bytes | 8-bit immediates, `LEA`, absolute `JMP`/`CALL`, `SETcc`, mask push/pop, frames |
| Escape | 2–6 bytes | generic `F0` operands, `F1` long integer, FP `F3`–`F6`, `ENTER` `F7`/`F8` |

All arithmetic is 16-bit with wraparound modulo 65536; 32- and 64-bit values are
pairs and quads of 16-bit words. `long` (32-bit) uses a register pair and
`long long` (64-bit) four registers; the compiler synthesises 32/64-bit
multiply/divide/shift/compare and conversions through the runtime helpers of
§4.5, because the `F2` integer escape is reserved (§16).

### 5.3 Instruction encoding

Instructions are 1 to 6 bytes, little-endian, and need not be aligned; they may
cross any byte boundary. The first byte selects the length class:

| First byte | Class | Length |
| --- | --- | ---: |
| `0x00`–`0x4F` | Short register rows | 1 |
| `0x50`–`0x5F` | `LD Rd, #imm16` | 3 |
| `0x60`–`0x6F` | `LD Rd, [addr16]` | 3 |
| `0x70`–`0x7F` | Short system | 1 |
| `0x80`–`0x9F` | Compact register | 2 |
| `0xA0`–`0xBF` | Compact branch | 2 |
| `0xC0`–`0xDF` | Normal | 3 (except `DIV`/`DIVS`, 2) |
| `0xE0`–`0xEF` | `ST [addr16], Rd` | 3 |
| `0xF0` | Escape: generic two-operand | 4–6 |
| `0xF1` | Escape: long integer | 4 |
| `0xF2` | Escape: reserved | trap |
| `0xF3` | Escape: FP register | 2 |
| `0xF4` | Escape: FP load/store | 3–4 |
| `0xF5` | Escape: FP conversion | 3 |
| `0xF6` | Escape: FP push/pop | 2 |
| `0xF7` | Escape: `ENTER`, 8-bit frame | 4 |
| `0xF8` | Escape: `ENTER`, 16-bit frame | 5 |
| `0xF9`–`0xFF` | Escape: reserved | trap |

Rules:

1. A reserved first byte, a reserved opcode, or a non-zero reserved field is an
   illegal instruction (trap vector 2). It is never a no-op, and the disassembler
   prints `.byte` for it.
2. `DIV` and `DIVS` are the two-byte exceptions in the Normal class: the first
   byte `0xD9`/`0xDA`, the second byte `RRRR BBBB`. Every other Normal
   instruction is three bytes.
3. `F0`'s length is decided by its two specifier bytes: each is `0 MMM RRRR`
   (mode + register), and an operand in mode 1 (immediate) or mode 6
   (`[Rb+d16]`) adds two bytes, while mode 5 (`[Rb+d8]`) adds one. At most one
   operand may carry an extension, so the form is 4–6 bytes; an encoding where
   both do is illegal. The generic operand order is data/destination first,
   source/base/target second; a store names the address first in assembly but
   encodes the data register in specifier 1 and the address in specifier 2.
   Absolute addressing is `[R0 + d16]` because `R0` reads as zero. The current
   krc assembler emits the generic `F0` form only for `LEA`; the other generic
   encodings are decoded by the emulator but are decode-only in the assembler
   (§13.1).
4. `F4`'s length is decided by its mode bits: `[Rb]`, `[Rb]+` and `-[Rb]` are
   three bytes, `[Rb+d8]` is four.
5. A trap saves the address of the faulting instruction, except for the trace
   trap, which is taken after the instruction and saves the next address (§7).
   `BRK` saves its own address; a handler that wants to resume past it adds 1
   before `IRET`.
6. There is no alignment requirement for instructions or data, and no `#ALIGN`
   trap on this machine.

The complete per-class layouts, specifier modes and encodings are in
[../kr216-isa.md](../kr216-isa.md) §3–§8 and in the tables of §13.

### 5.4 Execution model

One step:

1. If the machine is stopped, stop.
2. If `PC` is not a valid fetch address, raise `#ADDR` (vector 4) with the fetch
   flag set.
3. Fetch and decode the instruction. An invalid encoding raises `#ILL` (vector
   2) with `PC` unchanged.
4. Execute. A retiring instruction sets `PC` to the next instruction or a branch
   target; a trap or halt stops before the next instruction.
5. On a retired instruction (while the machine is still running), increment the
   retired and cycle counters, increment the timer counter, and set the compare
   latch when the new counter equals `COMPARE` (COMPARE = 0 matches the wrap to
   0). If `T` is set, raise the vector-1 trace breakpoint with the next `PC`;
   otherwise, if the latch is pending, `CONTROL` bit 1 is set, and `I` is set,
   deliver the timer interrupt (vector 6). Faults and the trace breakpoint take
   precedence over the timer and leave its latch pending.

`cycles` and `retired` are equal on this machine (one per retired instruction);
`RDCYCLE` returns the low word of `cycles` before the instruction retires. There
is no instruction cache, no branch predictor and no speculative state; a fault
is precise. `SYS` is a hypercall, not a trap: it enters the host dispatcher
directly and does not push a trap frame or change flags (§11). The timer
compare interrupt is the only interrupt source: `EI`/`DI` set and clear `I`, which
gates delivery along with `CONTROL` bit 1. Vectors 5 and 7 and 8–15 are reserved
and have no source.

Trap priority is lowest vector first after the ordering illegal instruction
(2) < illegal operand (3) < address error (4); the first cause recorded wins, so
a cascade of fetch faults does not replace the original fault. The timer
interrupt (vector 6) is delivered only after a retired instruction; a fault from
the instruction or the vector-1 trace breakpoint takes precedence and leaves the
timer pending.

### 5.5 Endianness and data

The machine is little-endian: a 16-bit load is `b0 | b1<<8`, a 32-bit value is
two little-endian words, a 64-bit value four. Byte loads zero- or sign-extend
into the 16-bit register (`LDBU`/`LDBS`). An FP load/store moves 8 bytes as four
little-endian words; `FLDS`/`FSTS` move 4 bytes and convert between binary32 and
binary64. In RAM, unaligned accesses execute correctly; the ABI still aligns multi-byte
objects to 2 bytes and records to their widest field.

---

## 6. Flags and condition codes

`R11` holds the flags:

| Bit | Name | Meaning |
| ---: | --- | --- |
| 0 | `Z` | the result was zero |
| 1 | `N` | result bit 15 |
| 2 | `C` | carry out, or "no borrow" for a subtraction |
| 3 | `V` | signed overflow; `FCMP` sets it when the operands are unordered |
| 4 | `I` | interrupts enabled: gates timer interrupt delivery (§8.3) |
| 5 | `T` | single-step trace: raise the breakpoint trap after each instruction |
| 6–15 | — | reserved; the ISA says read as zero and writes ignored, but see §16 |

`C` on a subtraction (`SUB`, `SUBB`, `CMP`, `NEG`, `DEC`) is *no borrow*: it is
set when the left operand is at least the right operand as unsigned, so `JCS`
after `CMP` means "unsigned greater or equal". `V` is signed overflow. `ADD`,
`ADDC`, `SUB`, `SUBB`, `CMP`, `INC`, `DEC` and `NEG` set `Z N C V`; logic
instructions set `Z N` and clear `C`/`V`; `MUL`/`MULH`/`DIV`/`DIVS`/`SXTB` set
`Z N` and clear `C`/`V`; shifts set `Z N`, clear `V`, and set `C` from the last
bit out except for a zero count. `SETcc`, `LEA`, branches, `ENTER`/`LEAVE`,
`PUSH`/`POP`, `FPUSH`/`FPOP`, `SYS` and the FP arithmetic leave the integer
flags unchanged. `FCMP` is the one FP instruction that writes flags: `N` for
less-than, `Z` for equal, `V` for unordered, `C = 0` (§10).

Conditions are tested as on ARM:

| # | Name | Test | # | Name | Test |
| ---: | --- | --- | ---: | --- | --- |
| 0 | `EQ` | `Z = 1` | 8 | `HI` | `C = 1 and Z = 0` |
| 1 | `NE` | `Z = 0` | 9 | `LS` | `C = 0 or Z = 1` |
| 2 | `CS` | `C = 1` | 10 | `GE` | `N = V` |
| 3 | `CC` | `C = 0` | 11 | `LT` | `N != V` |
| 4 | `MI` | `N = 1` | 12 | `GT` | `Z = 0 and N = V` |
| 5 | `PL` | `N = 0` | 13 | `LE` | `Z = 1 or N != V` |
| 6 | `VS` | `V = 1` | 14 | — | `CALL rel9` |
| 7 | `VC` | `V = 0` | 15 | — | `BRA rel9` |

The branch mnemonics are the condition with a `b` prefix (`beq`, `bne`, `bcs`,
`bcc`, `bmi`, `bpl`, `bvs`, `bvc`, `bhi`, `bls`, `bge`, `blt`, `bgt`, `ble`),
and `bra` is the unconditional relative branch. `SETcc` writes 1 when the
condition holds and 0 otherwise; the ISA and the disassembler name it
`set<cond>` (`seteq`, `setne`, …, `setle`) and it accepts conditions 0–13 only.
Conditions 14 and 15 exist only in the Compact branch class. The disassembler
prints `beq`/`setlt`; the ISA's tables call them `Bcc`/`SETcc`. The current krc
assembler does not emit `SETcc`; it is decode-only (§13.1).

Test flags after `CMP`, `ADD`, `SUB`, `AND`, `SLT`-style compares, a shift, or
`FCMP`. The FP comparison has a trap for the unwary: with NaN, `V = 1` and
`N = 0`, so a bare `blt`/`ble`/`bgt`/`bge` can be taken even though the ordered
comparison is false. Test `V` (for example `bvs unordered`) before relying on
an ordered predicate.

---

## 7. Traps and the exception frame

KR216 traps are a hardware mechanism for faults and breakpoints. C++ exceptions
are a separate software mechanism (§9.6) and do not use `EFP`.

### 7.1 Vectors

| Vector | Name | Cause |
| ---: | --- | --- |
| 0 | reset | not a trap: `PC = [0x0100]` |
| 1 | breakpoint | `BRK`, or the single-step trap when `T` is set |
| 2 | illegal instruction | reserved/unallocated encoding, non-zero reserved field |
| 3 | illegal operand | divide by zero, invalid float↔integer conversion, unknown `SYS` number |
| 4 | address error | access in the null page, the reserved window, an undefined I/O register, or an I/O access that is not aligned 16-bit to a listed register |
| 5 | external interrupt | reserved; no source in v1 |
| 6 | timer interrupt | pending timer compare match, delivered after a retired instruction (§8.3) |
| 7 | console interrupt | reserved; no source in v1 |
| 8–15 | reserved | no source in v1 |

The vector table is 16 16-bit words at `0x0100`: word 0 is the reset vector and
words 1–15 are the trap vectors, so vector `n` is at `0x0100 + 2*n`. The loader
writes the container entry into word 0. A vector word of 0 makes the machine
fetch from 0 and trap there; a handler that wants to resume must provide a
non-zero handler address.

### 7.2 Delivery and return

Delivery, in order:

1. For a fault or the trace breakpoint, record the cause (`Trap` record: vector,
   faulting PC, access address, width, direction, fetch) if none is recorded
   yet; the first cause wins. The timer interrupt is delivered without claiming
   that record, so a later fault in its handler still reports normally.
2. Compute `frame = SP - 6`. If any of the six bytes of the frame lies in the
   null page, the I/O window or the reserved window, stop the machine as
   `Faulted`; there is no double-fault path.
3. Store `{previous EFP, faulting PC, flags}` at `frame+0`, `frame+2`, `frame+4`.
4. Set `EFP = frame`, `SP = frame`, clear `I`.
5. Set `PC` to the word at `0x0100 + 2*vector`.

After the pushes the frame at `SP`/`EFP` is:

| Offset | Contents |
| ---: | --- |
| `[SP + 0]` | previous `EFP` |
| `[SP + 2]` | saved `PC` |
| `[SP + 4]` | saved `FLAGS` |

`IRET` reverses it: it restores all flags (including `I` and `T`) from
`[EFP+4]`, `PC` from `[EFP+2]`, `EFP` from `[EFP]`, sets `SP = EFP + 6` and
clears the machine's trap record. With `EFP = 0` there is no frame to return
through and `IRET` stops the machine as `Faulted`; with a non-zero `EFP` the
restored `PC` is not alignment-checked (there is no alignment fault). `IRET` is
not privileged: the machine has no user/kernel mode or privilege split. For
that reason the KR216 project catalog deliberately has no `section: "boot"`
group and the editor shows no Boot card (see §16.3).

The saved `PC` depends on the cause:

| Cause | Saved `PC` | `IRET` resumes |
| --- | --- | --- |
| `#ILL`, `#OPERAND`, `#ADDR` | the faulting instruction | retries it |
| `BRK` | the `BRK` instruction itself | retries `BRK` unless the handler advances it by 1 |
| trace trap (`T`) | the instruction that would run next | continues after the traced instruction; `T` is restored, so the trace re-arms |
| timer interrupt (vector 6) | the instruction that would run next | continues after the interrupted instruction; the pending latch was cleared on delivery |
| `SYS` unknown call | the `SYS` instruction (after the call's operand check) | retries it |

`BRK`'s saved PC is its own address; a handler that returns `IRET` without
adding 1 to `[EFP+2]` will trap again. The trace trap and the timer interrupt are
raised after the instruction completes, so their saved PC is already the next
address and `IRET` resumes there. A trap handler that uses `F0`–`F3` must save
them itself: the hardware frame saves only `EFP`, `PC` and flags. A handler that wants
`T`-stepping to continue into the handler should be aware that `IRET` restores
`T`; a traced `IRET` immediately re-enters the handler.

A fault that cannot deliver (`SP` too low, or frame bytes in a protected window)
stops as `Faulted` with the original cause retained; the CLI prints the trap
report for the original access rather than the frame failure. An unknown `SYS`
number traps vector 3 unless the host dispatcher claims it; `SYS` does not push
a trap frame when it succeeds.

---

## 8. Memory map and image layout

### 8.1 Enforced map

The machine is 64 KiB, byte-addressable, with all address arithmetic modulo
65536. It enforces four regions:

| Range | Region | Access |
| --- | --- | --- |
| `0x0000`–`0x00FF` | null guard | any read, write or fetch raises `#ADDR` (vector 4) |
| `0x0100`–`0xFEFF` | RAM / data window | read, write, execute; 64 KiB flat backing |
| `0xFF00`–`0xFF7F` | I/O window | defined registers in §8.3; only aligned 16-bit accesses to listed registers are valid, anything else raises `#ADDR` |
| `0xFF80`–`0xFFFF` | reserved | any access raises `#ADDR` |

RAM is the whole `0x0100`–`0xFEFF` range; there is no paging and no protection
between code, data, heap and stack. The 16-bit address wraps: `0xFFFF + 1` is
`0x0000`, which is in the null guard. In RAM, unaligned 8/16-bit accesses execute; an
instruction fetch may cross any byte boundary. The I/O window is different: only an
aligned 16-bit access to a listed register is defined, and every other access whose
span touches `0xFF00`–`0xFF7F` traps `#ADDR` (§8.3). The data window used by `SYS 5`,
`SYS 6` and the loader is exactly `0x0100`–`0xFEFF`: a guest buffer must satisfy
`address + length <= 0xFF00` (`0x0100 <= address`); a zero length touches
nothing and is valid at any address.

### 8.2 Default link and runtime layout

The linker places `crt0`/`.text` at the default base `0x0200` and allocates
upward. A C or C++ program has this default layout:

| Range | Use |
| --- | --- |
| `0x0000`–`0x00FF` | null guard |
| `0x0100`–`0x011F` | reset word and 15 trap vectors (`0x0100` + 2*n) |
| `0x0120`–`0x01FF` | boot information / runtime data area; not machine-reserved, usable by an image |
| `0x0200`–`0xDFFF` | program image (`.text`, `.rodata`, `.data`, `.bss`, `.cpp_except`, `.init_array`, `.fini_array`), then the heap |
| `0xE000`–`0xFEFF` | stack region; reset `SP = 0xFEF0`, growing down |
| `0xFF00`–`0xFF7F` | I/O window |
| `0xFF80`–`0xFFFF` | reserved |

The linker defines these synthetic symbols for a KR216 image:

| Symbol | Value |
| --- | --- |
| `__heap_start` | end of the loaded image, aligned up to 2 bytes |
| `__heap_end` | `0xE000` (the linker's `__stack_limit`) |
| `__stack_top` | `0xF000` |
| `__stack_limit` | `0xE000` |
| `__init_array_start` / `__init_array_end` | bounds of `.init_array` |
| `__fini_array_start` / `__fini_array_end` | bounds of `.fini_array` |
| `__krc_eh_start` / `__krc_eh_end` | bounds of `.cpp_except` |

The runtime's `malloc` is the shared family heap
(`krc/targets/common/runtime/heap.inc`, also used by KR32 and KR232): the first
block starts at `__heap_start`, each block begins with a four-byte header (a
16-bit payload size and a 16-bit `next` pointer), and requests round up to a
multiple of 2 so returned pointers are 2-byte aligned. The free list is a single
linked list kept in address order. `malloc` is first-fit: a free block large
enough is split when the remainder can hold another header plus one aligned
payload, and the remainder becomes a free block at the split address; otherwise
the whole block is used. When the list cannot serve the request, a fresh block is
carved from the bump cursor. `free(NULL)` is a no-op; `free` finds the insertion
point by address, merges the block with a physically adjacent free predecessor
and successor, and returns a merged block that reaches the bump cursor to the top
of the heap. There is no previous pointer, footer or boundary tag, so `free` is
O(n) in the number of free blocks. `calloc` zeroes its block, using the family
`memset` hypercall (`SYS 6`) above 32 bytes and the byte loop at or below it, and
refuses a 16-bit `count * size` overflow. `realloc` allocates a new block, copies
the smaller of the old recorded size and the new requested size, frees the old
block, and returns null without freeing the original when the new block cannot
be obtained; `realloc(pointer, 0)` allocates a zero-size block, frees the old
block and returns the new non-null pointer. A request whose rounded size plus the
header does not fit before `__heap_end` returns null; the request `0xFFFF`, whose
+1 rounding would wrap in 16 bits, is always refused. The heap is not compacted,
so external fragmentation can still make a request fail even though enough free
bytes exist across separate blocks.

`<stdlib.h>` declares `struct heap_info` and `int _heapwalk(struct heap_info *)`
on every target; the KR216 runtime provides it. It fills `heap_start` and
`heap_limit` from `__heap_start`/`__heap_end`, `total_bytes` with their
difference, `top_bytes` with the unallocated region from the bump cursor (or the
start before the first allocation) to `heap_limit`, and the free-list fields
`free_blocks`, `free_bytes` (the sum of free payload sizes), `smallest_free`,
`largest_free` and `average_free` (the integer mean). The free-list fields count
only blocks on the list; a block merged into the top cursor leaves the list and
appears in `top_bytes` instead. All free fields are 0 when the list is empty.
`_heapwalk` returns 0, or -1 for a null pointer; it walks the list without
validating it.

The heap therefore stops at `0xE000`; the current `SP` starts at `0xFEF0`, above
the linker's `__stack_top` of `0xF000`. This is a real mismatch between the ISA
reset state (`SP = 0xFEF0`), the linker's synthetic stack symbols
(`0xF000`/`0xE000`) and the ABI appendix's map (stack `0xE000`–`0xEFFF`); see
§16. In practice the stack grows down from `0xFEF0` and the heap stops at
`0xE000`, so a program must keep its image plus heap below `0xE000` and its stack
above `0xE000`. There is no guard band or `sbrk`; the machine does not police the
heap/stack boundary. A program that overfills the image can leave
`__heap_start > __heap_end`; the first allocation then fails with null and
`_heapwalk` reports `total_bytes = 0`.

`0x0120`–`0x01FF` is not reserved by the machine or the loader; it is simply
unused by the default layout. The loader accepts allocated sections anywhere in
`0x0100`–`0xFEFF` as long as they do not overlap; `--layout` can move named
sections. An image that places code or data above `0xE000` can collide with the
initial stack.

### 8.3 Memory-mapped I/O

Registers are 16-bit. Only aligned 16-bit accesses to the listed even registers in
`0xFF00`–`0xFF7F` are defined; any other access to the window raises `#ADDR`. Reads
of `OUT`, `CONTROL`, `COMPARE` and the halt/reset words return 0; `IN` returns the
next queued console byte or 0.

| Address | Device | Register |
| --- | --- | --- |
| `0xFF00` | Console | `OUT`: write-only; a 16-bit store writes the low byte to the console output stream once |
| `0xFF02` | Console | `IN`: a 16-bit load consumes the next console input byte, zero-extended; writes are ignored |
| `0xFF04` | Console | `STATUS`: a 16-bit load returns bit 0 `RX_READY`, bit 1 `TX_READY` (always 1), bit 2 `OVERRUN` (not set by this implementation); writes are ignored |
| `0xFF10` | Timer | 16-bit counter; readable, a write sets it; free-running |
| `0xFF12` | Timer | 16-bit compare; write-only, reads 0 |
| `0xFF14` | Timer | control: bit 1 interrupt enable, bit 0 reserved (no effect); write-only, reads 0 |
| `0xFF20` | System | write any value to stop the machine as `Halted` |
| `0xFF22` | System | write any value to reset registers and devices and resume at the reset vector `[0x0100]` |
| `0xFF24` | System | free-running cycle counter, low word |
| `0xFF26` | System | free-running cycle counter, high word |
| `0xFF30`–`0xFF7F` | future | reserved; traps |

The console is the debug serial port: its bytes are the CLI `console:` stream
and the debugger's COM view; they are not stdio. The timer compare interrupt is
the only interrupt source (§14.1 of the ISA):

- `COUNTER` increments by one after every retired instruction while the machine
  is running, regardless of `CONTROL` bit 0; a write sets the counter and that
  instruction's own increment still follows it.
- A compare event occurs when the new counter is equal to `COMPARE` after a
  retired increment; `COMPARE = 0` therefore matches when the counter wraps to
  0. The event sets one pending latch, regardless of the masks; repeated matches
  while the latch is set coalesce into it.
- The latch is delivered as vector 6 after a retired instruction when
  `CONTROL` bit 1 and `I` are both set, and is cleared on delivery. A fault from
  the instruction or the vector-1 trace breakpoint takes precedence and leaves
  the latch pending. Reset clears the counter, compare, control and latch.
- `COMPARE` and `CONTROL` read as 0; `COUNTER` remains readable.

The cycle counter is the same `cycles` count reported by `--stats`; `RDCYCLE`
writes its low word into `R2`.

A store to `0xFF22` resets the machine at the end of the instruction and resumes at the
reset vector, `PC = [0x0100]` (ISA §2.4). The resetting store does not retire, and the
cycle, retired-instruction and timer counters are zero in the reset state.

Only aligned 16-bit accesses to the listed even registers in `0xFF00`–`0xFF7F` are
defined. A byte access, an odd or unlisted address, a 32- or 64-bit access, or an
access straddling either window boundary traps `#ADDR` (vector 4) with the requested
base address, width and direction before any register side effect. A 16-bit access
calls the register handler once: a store to `OUT` emits its low byte once, and a
load of `IN` consumes one input byte. Reads of `OUT`, `CONTROL`, `COMPARE` and the
halt/reset registers return 0; `COUNTER` and `STATUS` remain readable.

### 8.4 The `K216` container

The loadable image is the `K216` container of
[ADR 0054](../../../krc/docs/decisions/0054-kr216-image-container.md). It is a
64-byte little-endian header, 32-byte section records and a string table:

| Header offset | Size | Field | Value |
| ---: | ---: | --- | --- |
| 0 | 4 | magic | `K216` |
| 4 | 2 | container version | `1` |
| 6 | 2 | kind | `2` = executable |
| 8 | 4 | flags | bit 0: a debug payload is present |
| 12 | 4 | header size | `64` |
| 16 | 2 | entry | absolute 16-bit entry address |
| 18 | 2 | ABI version | `1` |
| 20 | 2 | section count | |
| 22 | 2 | target ID | `4` (kr216) |
| 24 | 4 | image base | the linker's load base (diagnostic) |
| 28 | 4 | section table offset | |
| 32 | 4 | reserved | zero |
| 36 | 4 | string table offset | |
| 40 | 4 | string table size | bytes |
| 44 | 4 | file size | bytes |
| 48 | 4 | CRC32 | of the file with this field zeroed; `0` means absent |
| 52 | 12 | reserved | zero |

Each 32-byte section record holds the name's string-table offset, type (`1`
progbits, `8` nobits), flags (`1` alloc, `2` write, `4` execute, `8` debug), a
16-bit absolute address, reserved fields, payload file offset, size, alignment
(power of two) and reserved fields. `.text` is executable and allocated,
`.rodata`/`.data` are allocated, `.bss` is `nobits` with no payload, and the
embedded `.kdbg` is an unallocated debug section selected by flag bit 0 of the
header. The linker also writes a `.reset` section at `0x0100` (type progbits,
alloc) holding the entry word.

The loader validates everything before copying: magic, container version, kind,
header size, ABI version, target ID 4, file-size field, optional CRC32, the
section table's and string table's bounds, every section's payload bounds,
section type, alignment, names, the allocated window `0x0100`–`0xFEFF`, no
overlap between allocated sections, and that the entry lies inside an executable
allocated non-`nobits` section. A debug section must not be allocated. It then
copies allocated sections in file order, zeroes `nobits` sections, writes the
entry to `0x0100`, and resets the machine. A malformed image fails with a named
error, never a partial load. `.kdbg` is not loaded into the 64 KiB space; the
debugger reads it from the file.

### 8.5 Sections, symbols and the linker

The linker ranks allocated sections as `.text` (Text), `.rodata` (Rodata),
`.data` (Data), `.bss` (Bss), then the remaining allocated sections; within a
rank, names sort. In practice a linked C++ image reads `.reset`, `.text` and its
per-function `.text.<name>` sections, `.rodata`, `.cpp_except`/`.data`, `.bss`,
then `.fini_array`/`.init_array`, with `.kdbg` unallocated at the end. The image
writer maps KRO section types to the K216 types/flags above; `.cpp_except` is
allocated writable, `.init_array`/`.fini_array` are allocated writable, and the
`.kdbg` section is unallocated debug.

`--gc-sections` is section-level. The roots are the entry symbol and every
`.init_array`/`.fini_array`; a relocation from a reachable section keeps the
section of the definition it resolves to. A `.cpp_except` record whose function
section was collected is pruned and surviving records are rebased; debug records
for collected functions are dropped, and a GC link trims KDBG detail that no
retained function can use. With GC off every debug record is merged unchanged.
The default KR216 test/runtime recipes pass GC; `GC_SECTIONS=OFF` (CMake) keeps
the full runtime.

The linker also synthesises the symbols of §8.2 and `_start` is the default
entry. `krc --dump-symbols` prints the KDBG summary and records (§14.2).

---

## 9. Calling convention

The full contract is [../../../krc/docs/abi-kr216.md](../../../krc/docs/abi-kr216.md);
this is the part a hand-written assembly routine or a C++ runtime author needs.
The data model is §4.1. `this_register` is unset: a member function's `this` is
integer argument 0 in `R2`.

### 9.1 Registers and preservation

| Register | Role |
| --- | --- |
| `R0`, `R1` | constants 0 and 1; never arguments or destinations |
| `R2` | argument 0; 16-bit result (low word of a 32-bit result) |
| `R3` | argument 1; high word of a 32-bit result |
| `R4`, `R5` | arguments 2 and 3; words 2/3 of a 64-bit result |
| `R6` | scratch; aggregate-return destination, loaded just before `CALL` |
| `R7` | scratch; indirect-call target and the `SYS` call number |
| `R8`, `R9` | callee-saved general registers |
| `R10` | scratch; `this` travels as argument 0, not in `R10` |
| `R11` | flags; not preserved across calls |
| `R12` | `EFP`; not preserved across calls |
| `R13` | frame pointer (`FP`); mandatory, preserved |
| `R14` | `PC`; not a value register |
| `R15` | stack pointer (`SP`); even under the ABI |
| `F0`, `F1` | first two floating-point arguments; `F0` is the scalar FP return register |
| `F2`, `F3` | caller-saved FP scratch |
| `F0`–`F3` | all caller-saved |

Nine registers are allocatable: `R2`–`R10`. Caller-saved: `R2`–`R7`, `R10` and
`F0`–`F3`. Callee-saved: `R8`, `R9`, `FP` and `SP`. Flags and `EFP` are not
preserved. A callee that uses `R8`/`R9` saves them through the `ENTER` mask (or
its own pushes); a leaf may use `R2`–`R7` and `R10` freely without saving.
`FP` is mandatory in every function in the compiler's output; the debugger and
unwinder read `[FP]`/`[FP+2]`. A hand-written leaf that is never unwound through
may omit the frame, but any function on an exception path must keep the chain.

### 9.2 Arguments and results

1. `this` is argument 0 in `R2`. No register is reserved for it.
2. Integer and pointer arguments occupy one two-byte slot each, in `R2`, `R3`,
   `R4`, `R5` in order. A 32-bit value occupies two slots; a 64-bit value
   occupies four slots. An argument that does not fit is pushed; the pushed area
   is ordered so argument 4 is at `FP + 4` and each later argument at the next
   higher address. A 64-bit value that does not fit is pushed as an eight-byte
   little-endian area, with its low word at the first free slot and its high
   words following.
3. Floating-point arguments go in `F0` and `F1`; a further floating-point
   argument is pushed in an eight-byte slot. The integer and FP argument files
   are independent, so a function can take four integers and two doubles without
   conflict.
4. A direct call is `CALL addr16`; an indirect call loads the target into `R7`
   and executes the one-byte `CALL R7` (or F0's register target). The return
   address is pushed by `CALL`; `RET` pops it.
5. Results: 16-bit scalar/pointer in `R2`; 32-bit in `R2:R3` (low word `R2`); a
   64-bit value in `R2`–`R5` (low word `R2`, high word `R5`, i.e. little-endian
   low-to-high); a scalar `float`/`double` in `F0`; a memory-class aggregate
   through the destination the caller loaded into `R6`.
6. Variadic or unprototyped calls pass **every** argument on the stack,
   including floating point, each in its natural size: two bytes for integers,
   pointers and the hidden aggregate pointer, eight bytes for a `double`. The
   callee reads the first stack argument at `FP + 4`, and `va_start` yields a
   pointer to it; `<stdarg.h>` advances by the size of the type being read. The
   caller keeps `SP` two-byte aligned.

The ABI does not require 16-byte stack alignment; `SP` is two-byte aligned (even)
throughout. The machine does not enforce evenness, but an odd `SP` violates the
ABI and will break code that assumes word slots.

### 9.3 Frames

A normal function is:

```asm
        enter #frame, #mask      ; save FP, set FP, push mask, allocate frame
        ...                      ; locals at negative offsets from FP
        leave #mask              ; SP = FP - 2*popcount(mask), pop mask, restore FP
        ret                      ; pop return address
```

`ENTER` saves the caller's `FP` at the new `SP`, points `FP` at that slot,
pushes the mask registers (ascending register order, descending addresses) and
subtracts the even `frame` size. `LEAVE` computes `SP` from `FP`, which is what
makes `alloca` and variable-length frames unwindable; it pops the mask, restores
`FP` and leaves the return address on top of stack for `RET` or a tail-call
`JMP`. The mask is the same immediate in both instructions; mask bits 13, 14 and
15 are illegal, and the frame size must be even. A leaf with no locals and no
saved registers can use `push fp; mov fp, sp` and `pop fp; ret`. A tail call is
`leave #mask; jmp target` (or `call` where a return is needed). `ENTER` is
atomic with respect to interrupts (the timer is delivered only between
instructions) and neither instruction touches flags or exception state.

Frame layout (higher addresses at the top):

```text
   +----------------------+
   | caller's frame       |
   +----------------------+
   | arg 4                |  <- FP + 4
   | arg 5                |  <- FP + 6
   +----------------------+
   | return address       |  <- FP + 2   (pushed by CALL)
   +----------------------+
   | saved caller FP      |  <- FP       (saved by ENTER)
   +----------------------+
   | saved R8, R9         |  (ascending push order; R9 is below R8)
   | locals, spills       |
   | outgoing arguments   |
   +----------------------+  <- SP
```

Locals and incoming stack arguments are at offsets from `FP`; a callee's own
outgoing arguments are below its frame at `SP` (the caller writes them before
the call). `[FP]` is the caller's `FP` and `[FP+2]` the return address; the
debugger's frame record is `frame = 0` with the return PC at `FP + 2`, which is
exactly what `ENTER`/`LEAVE` produce. The interpreter does not enforce the frame
shape; a hand-written function that may be unwound through must keep it.

### 9.4 Aggregates and variadic calls

`aggregate_rules` is `MemoryOnly`: every by-value aggregate is memory class,
whatever its size.

- A by-value aggregate argument is passed as a hidden pointer naming the
  parameter object; the pointer consumes one integer argument word (`R2`–`R5`
  in order, or a stack slot past the fourth). The caller builds that object
  once: an lvalue argument is copy-constructed into it (nested copies included)
  and a prvalue is materialised into it directly, as C++17 elision requires. The
  callee owns the object for its whole body, writes to the parameter change only
  that object, and its destructor runs at exit, normal or during unwinding. The
  caller's source object is untouched.
- An aggregate return destination is loaded into `R6` by the caller just before
  the `CALL`, so `R2`–`R5` stay argument registers. The callee copies the result
  to that address in two-byte words. `R6` is an ordinary caller-saved scratch at
  all other times. Register returns for small aggregates are out of scope.
- Variadic calls are all-stack as in §9.2; the hidden aggregate pointer is one
  two-byte stack slot. 64-bit arguments are four words (eight bytes), and
  `va_arg` reads them with the same eight-byte layout.

### 9.5 Function pointers and virtual calls

A function value is its 16-bit address; an indirect call loads it into `R7` and
uses `call r7`. A virtual call is:

```asm
        ld r7, [r2]             ; vptr (offset 0 of the object)
        ld r7, [r7+2k]          ; virtual slot k; slot 0 is [r7]
        call r7
```

The vptr layout is in §9.6. `R6` is untouched by this sequence, so an aggregate
return destination loaded before the virtual slot load survives; load `R6`
before the call if needed.

### 9.6 C++ exceptions and RTTI

The compiler emits 16-bit exception descriptors in `.cpp_except`; the runtime
walker is `krc/targets/kr216/runtime/eh.s`, with helpers in `libc.c`. This is a
software mechanism separate from the hardware `EFP` trap frame.

**Descriptor layout** (little-endian two-byte words):

```text
u16 magic          0xE216
u16 function_start
u16 function_end    exclusive
u16 frame_size      the ENTER operand
u16 region_count
region[]            region_count records of three words:
  u16 start_pc
  u16 end_pc        exclusive
  u16 landing_pad
```

Descriptors are emitted one per function that contains a protected call; a
function with no `invoke` has no descriptor. The linker patches the absolute
addresses and defines `__krc_eh_start`/`__krc_eh_end`.

**Lookup.** The walk holds `(frame, pc)`, starting at the throwing function's
`FP` and the return address of the `__cxa_throw` call. It scans descriptors for
one whose `[function_start, function_end)` contains `pc`, then regions for
`[start_pc, end_pc)` containing `pc`. If no descriptor or region matches, the
exception is uncaught and the runtime exits with status **134** (through
`__krc_eh_terminate`). If a region matches, it continues at its `landing_pad`
with:

- `FP` = the frame of the function that owns the region,
- `SP` = `FP - frame_size`,
- `R2` = the thrown object pointer,
- `R3` = the thrown typeinfo pointer.

The landing pad stores the pair in an eight-byte frame scratch area (object at
offset 0, typeinfo at offset 4), matching the IR's `+0` and `+4` loads, and
returns a pointer to that area.

**Resume.** `_Unwind_Resume(object)` continues the walk from the current frame
and return address. The runtime keeps the current exception header in a global;
the header is `{typeinfo, destructor, previous}` at three two-byte words before
the thrown object. `__cxa_throw` is the entry point; `__cxa_begin_catch`,
`__cxa_end_catch`, `__cxa_rethrow`, `__cxa_allocate_exception` and
`__cxa_free_exception` are in `libc.c`; `eh.s` supplies `__cxa_throw` and
`_Unwind_Resume`.

**Type matching.** `__krc_eh_matches(thrown_type, catch_type)` walks the thrown
typeinfo's base link at `+6` and returns 1 on an exact match, 0 otherwise.

**Vtables and typeinfo** (the layout is ADR 0025's, scaled to two-byte words):

| Object | Layout |
| --- | --- |
| vptr | first word of a polymorphic object; 2 bytes |
| `_ZTV<C>` | weak global: `[typeinfo address, virtual slot 0, virtual slot 1, ...]` |
| vptr value | `_ZTV<C> + 2`, so slot *k* is `vptr + 2k` and typeinfo is at `vptr - 2` |
| `_ZTI<C>` | weak global: `[0, name address, flags, base typeinfo address]`, four two-byte words |
| `_ZTS<C>` | NUL-terminated class name |

`typeid` is a load from `[vptr - 2]` for a polymorphic operand and the `_ZTI`
address otherwise. `dynamic_cast` calls `__krc_dynamic_cast(object, &_ZTI<T>)`,
which walks the thrown typeinfo's base chain; single inheritance means no
address adjustment. A unit compiled with `-fno-rtti` clears the reserved
`vptr - 2` word and omits `_ZTI`/`_ZTS` for a class that no `throw`/`catch`
names; the layout and virtual slots are unchanged. `__krc_dynamic_cast` returns
null for a failed cast.

**Limits.** Multiple inheritance, virtual bases and `dynamic_cast` between
sibling types are not supported; RTTI across library boundaries and
threads/atomics/TLS are deferred (§16). A program that never throws still pays
for the descriptor table only where the compiler emits one; the runtime's
`eh.s` is linked as part of the normal runtime, and `--gc-sections` drops it if
the program never reaches it.

### 9.7 Startup, globals and the heap

- `crt0` is linked first at `0x0200`: it walks `.init_array`, calls `main` with
  `R2 = R3 = 0`, runs `.fini_array` with the status saved, and exits with
  `SYS 0`. The loader has already zeroed `.bss`.
- The heap starts at `__heap_start` (the end of the loaded image, 2-byte aligned)
  and stops at `__heap_end` (`0xE000`); `malloc`/`calloc`/`realloc`/`free` are
  the shared family first-fit free-list allocator with splitting, coalescing and
  top absorption (§8.2), so freed blocks are reused and a block at the top
  returns to the bump cursor. `_heapwalk` reports the free list and the top
  region. `new` lowers to `malloc` and `delete` to `free`; there is no separate
  `operator new` in the KR216 runtime.
- `atexit`/`exit`/`_Exit`/`abort`/`quick_exit`/`at_quick_exit` are implemented by
  `libc.c` (fixed 32-entry and 16-entry registries); `crt0` runs the atexit
  handlers on a return from `main`. There is no `__cxa_atexit`
  implementation; global destructors run from `.fini_array`, which `crt0` walks.
- Function-local statics and their guards follow the shared front end; the
  KR216 runtime does not define `__cxa_guard_acquire`/`__cxa_guard_release`, so
  do not rely on the ABI appendix's guard wording for this target (§16).

---

## 10. Floating point

KR216 has four 64-bit binary64 FP registers, `F0`–`F3`, a binary64 datapath and
a strict binary32 contract for `float`. There is no FP status register, no FP
trap enable and no `long double` beyond `double`.

| Property | Value |
| --- | --- |
| Registers | `F0`–`F3`, 64 bits each; not addressable by any address mode |
| Values | binary64; `float` is stored as binary32 and widened on load |
| Arithmetic | binary64, round-to-nearest-even, no traps |
| Overflow / invalid / divide by zero | infinity / quiet NaN / infinity |
| NaN payloads and signed zero | IEEE-754; payload not specified beyond IEEE |
| Flags | FP arithmetic and conversions leave integer flags unchanged; `FCMP` writes `Z N V` |
| Calling convention | `F0`/`F1` first two FP arguments, `F0` scalar return; all caller-saved |
| Trap saves | none: a trap handler that uses `F0`–`F3` saves them itself |

The instructions are in §13.7. `fadd`, `fsub`, `fmul`, `fdiv`, `fneg`, `fabs`,
`fsqrt`, `fmov`, `fcmp`, `frnd`, `fld`, `fst`, `flds`, `fsts`, `fpush`, `fpop`,
`i2f`, `u2f`, `f2i`, `f2u`. `FADD`/`FSUB`/`FMUL`/`FDIV`/`FMOV` are binary:
`fadd f0, f1` means `f0 = f0 + f1`; `fneg`/`fabs`/`fsqrt`/`frnd` are unary;
`fcmp f0, f1` writes flags and no register. There is no `fmin`/`fmax` or
`fcvt`-style opcode family: `float`/`double` conversions are `flds`/`fsts` and
`frnd`, and integer conversions are `i2f`/`u2f`/`f2i`/`f2u` for 16-bit integers.
Conversions of 32-bit `long` and 64-bit `long long` are runtime helpers
(`__krc_f64_to_i32`, `__krc_f64_to_i64`, `__krc_i32_to_f64`, …), not single
instructions.

**Strict binary32.** `float` arithmetic is widened to binary64 on load, computed
in binary64, and `FRND` rounds the result to binary32 precision before it is
used; the backend emits that sequence for `float` operations. `FLDS` widens a
binary32 value exactly; `FSTS` narrows the binary64 value to binary32 with
round-to-nearest-even. A plain `double` operation does not need `FRND`.

**Comparisons.** `FCMP` sets `N = (Fd < Fs)`, `Z = (Fd == Fs)`, `V = unordered`,
`C = 0`. For NaN, `V = 1` and `N = 0`; the ordered condition tests alone do not
distinguish NaN from an ordered result, so check `V` first:

```asm
        fcmp f0, f1
        bvs unordered
        beq equal
        blt less
        bra greater_or_equal
```

**Conversions.** `F2I`/`F2U` truncate toward zero and trap vector 3 for NaN or a
value outside the 16-bit signed/unsigned range; `F2I` of `-32768` is in range,
and `-32768.5` truncates to `-32768`. `I2F`/`U2F` convert a 16-bit integer.
Invalid FP operations produce quiet NaNs; there are no FP exceptions, and NaN
payloads are not specified beyond IEEE-754. Conversions to 32/64-bit integers
use the runtime helpers of §4.5 rather than a single instruction.

**No math library.** `<math.h>` declares `fabs`, `fmin`, `fmax`, `sqrt`, `floor`
and `ceil`, but the KR216 runtime does not define them; a program that calls
them fails to link unless it supplies an implementation or uses the FP
instructions (`fabs`, `fsqrt`) directly.

**Calling and traps.** FP registers are caller-saved. `fpush`/`fpop` move one
8-byte register through the stack (`SP -= 8` / `SP += 8`); they are not the
`PUSH #mask` mechanism and do not involve `R13`. A trap, `BRK` or interrupt does
not save FP registers; save `F0`–`F3` yourself in a handler that uses them.
`FRND` makes strict binary32 arithmetic possible on a binary64 datapath; it is
the only FP operation whose purpose is rounding rather than an arithmetic
result.

---

## 11. Host services and the text display

`SYS` (byte `0x73`) enters the emulator's host dispatcher directly. It is a
hypercall, not an architectural trap: it does not use the vector table, push an
exception frame or change flags. `R7` carries the call number and is not
preserved; `R2` is argument 0 and the result; `R3`–`R5` are the next arguments.
A call the dispatcher does not know raises an illegal-operand trap (vector 3).
The runner installs the host filesystem for `SYS 35`–`39`; the base calls are
built into the machine.

| Call | Number | Arguments | Result |
| ---: | --- | --- | --- |
| `exit` | 0 | `R2` = status | never returns; `StopReason::Exited`, status passed to the process |
| `write` | 1 | `R2` = fd (ignored), `R3` = address, `R4` = length | bytes appended to the console, `R2` = length, or `-14` EFAULT for a bad buffer |
| `read` | 2 | `R2` = fd (ignored), `R3` = address, `R4` = length | bytes from the console input queue, `R2` = count, or `-14` EFAULT for a bad buffer |
| `time` | 3 | — | `R2:R3` = the machine's 32-bit time value, low word `R2` |
| `debug_write` | 4 | `R2` = address, `R3` = length | `R2 = 0`, or `-14` EFAULT for a bad buffer; bytes go to the debug buffer, not the CLI stream |
| `display` | 5 | `R2` = command, `R3` = block, `R4` = block bytes | status/result; §11.2 |
| `memory` | 6 | `R2` = request block, `R3` = 12 | byte count or `-1`; §11.3 |
| file API | 35–39 | `R2`–`R4`; §11.4 | result or negative error |
| `sleep` | 64 | `R2:R3` = 32-bit milliseconds (low `R2`) | `R2:R3 = 0` after the host releases the CPU |

Calls 7–34 and 40–63, and any other unlisted number, are reserved and trap
vector 3. `SYS 1` ignores the file
descriptor because this machine has no file descriptors for the console; `SYS 2`
reads the console input queue (preloaded by `--console-input*`, or stdin under
`--console`), not the display line editor. `SYS 1` output is the CLI `console:`
stream and the debugger COM view; it is not the display's stdio. `SYS 4` appends
to `Machine::debug_output()`, which the CLI does not print; use `SYS 1` for
visible serial output. `SYS 3` returns `Machine::time_`, which the CLI leaves at
0; the CLI does not seed it from the host clock. A host or debugger can set it
through the machine API, but a plain `vm` run observes 0.

### 11.1 Error convention

A failed host call returns a negative value in `R2`. The file calls use the low
16 bits of kr32's codes: `0xFFFF` = `-1` I/O failure, `0xFFFC` = `-4` invalid
argument, `0xFFFB` = `-5` quota exhausted. `SYS 6` answers `-1` for a malformed
request and the byte count on success. `SYS 5` answers 0, a positive result, or
`-1`–`-5` as listed in §11.2. A `display` call validates its guest block and
every pointer inside it before touching memory; a bad block is `-1`, never a
trap.

A guest buffer for `SYS 1`, `2`, `4`, `37` or `38` must lie wholly inside the
data window `0x0100`–`0xFEFF`, with no wrap at the top of memory (a zero length
touches nothing and is valid at any address). A range outside that window is
answered with `0xFFF2` = `-14` (`EFAULT`) in `R2` before any console, debug,
file or quota side effect, and raises no trap.

### 11.2 The text display (`SYS 5`)

The display is host-owned text memory; the guest has no screen memory and no
cell-readback command. The device is the shared `krcm::display` `TextDisplay`
and `DisplayService`; this section gives the kr216 binding. The full command
semantics and cell model are [../../../krcm/docs/display-abi.md](../../../krcm/docs/display-abi.md)
and the binding is [../kr216-display.md](../kr216-display.md).

`SYS 5` uses `R2` = command, `R3` = guest block address, `R4` = block byte
length, `R5` unused; `R7 = 5`. A command with a block must state its exact byte
length in `R4`; a shorter or longer block is `-1`. All values in a block are
16-bit little-endian words; a 32-bit colour is two words (low first). Guest
ranges must be in `0x0100`–`0xFEFF`; a zero length is valid at any address.

| # | Command | Block | Result in `R2` |
| ---: | --- | --- | --- |
| 0 | `INFO` | out: 8 bytes | 0; block written (ABI version, rows, cols, reserved) |
| 1 | `CLEAR` | none | 0 |
| 2 | `SET_COLOR` | in: 8 bytes (fg lo/hi, bg lo/hi) | 0 |
| 3 | `GET_COLOR` | out: 8 bytes | 0; block written |
| 4 | `PUT_CHAR` | in: 2 bytes (code) | 0 |
| 5 | `PUT_STRING` | in: 4 bytes (address, byte count) | 0 |
| 6 | `CURSOR` | in: 6 bytes (row, column, visible) | 0 or `-1` |
| 7 | `READ_LINE` | in: 4 bytes (buffer, capacity) | length, `-2`, `-4` or `-1` |
| 8 | `GET_KEY` | none | key code, `-2` or `-4` |
| 9 | `GET_CLICK` | out: 6 bytes (row, column, buttons) | 0 or `-2` |
| 10 | `SET_GRID` | in: 6 bytes (rows, cols, locked) | 0, `-1` or `-5` |
| 11 | `CLEAR_CELLS` | in: 2 bytes (count) | 0 |
| 12 | `CLEAR_TO_EOL` | none | 0 |
| 13 | `GET_CURSOR` | out: 6 bytes (row, column, visible) | 0; block written |
| 14 | `READ_LINE_PREFILL` | in: 6 bytes (buffer, capacity, prefill) | length, `-2`, `-4` or `-1` |
| 15 | `SET_VIEWPORT` | in: 8 bytes (row, col, rows, cols) | 0 or `-1` |
| 16 | `GET_VIEWPORT` | out: 8 bytes (row, col, rows, cols) | 0; block written |
| 17 | `RESET_VIEWPORT` | none | 0 |
| 18 | `CHANGE_COLOR_BG` | in: 12 bytes (row, col, rows, cols, color lo/hi) | 0 or `-1` |
| 19 | `CHANGE_COLOR_FG` | in: 12 bytes (row, col, rows, cols, color lo/hi) | 0 or `-1` |

Statuses: `0` success; `-1` bad block/pointer/length/value (including an invalid
viewport); `-2` not ready (no key or click queued, or a line is still being edited);
`-3` unknown command; `-4` end of input (`READ_LINE`/`GET_KEY` only); `-5` grid
fixed (`SET_GRID` only). Any other command number is `-3`, and a version-3 host
answers `-3` for the version-4 viewport commands; a version-4 host answers `-3` for
the version-5 range-colour commands.

- **Text and colours.** The default grid is 80 columns by 30 rows; a cell is
  `{u16 code, u32 fg, u32 bg}`, XRGB8888; the high byte of a colour is stored and
  not interpreted. Cell code 0 renders blank; codes `0x08` (Backspace), `0x09` (Tab),
  `0x0A` (Line feed) and `0x0D` (Carriage return) are control actions, not cells.
  Writing past the viewport's last column moves to its first column of the next row;
  writing past its last row scrolls its rows up one. `CLEAR` clears the active
  viewport with the current colours, cancels an active line editor and homes the cursor
  to the viewport's top-left; cells outside it are unchanged. `PUT_STRING` takes a
  byte address and count; each byte is a 16-bit cell
  code, and the bytes need not be NUL-terminated.
- **Cursor and grid.** `CURSOR` sets row/column/visible; row and column are relative to
  the active viewport's top-left (`0..viewport.rows-1`, `0..viewport.cols-1`), and an
  out-of-range value is `-1` and changes nothing. `SET_GRID` asks for rows, columns and a lock flag; the host may
  refuse a geometry change with `-5` when its grid policy is fixed, while a lock-only
  change is accepted. `INFO` reports the actual geometry; a guest can always unlock
  with `locked = 0`. `CLEAR_CELLS` erases up to count cells from the cursor in the
  current row, clipped at the active viewport's last column; `CLEAR_TO_EOL` erases
  to that column; neither moves the cursor or wraps. `GET_CURSOR` returns the stored
  relative position, always inside the viewport, and visibility. Moving, resetting or
  resizing the viewport preserves that relative cell and clamps only to a smaller new
  viewport. A grid resize keeps a full-grid viewport full; a custom viewport becomes
  the intersection with the new grid, or the full new grid when that intersection is empty.
  Version 6 makes `CURSOR`/`GET_CURSOR` coordinates relative to the active viewport and
  keeps that relative cell across viewport/grid changes; viewport and range-colour
  rectangles and clicks remain absolute. Version 7 makes `CLEAR` cancel an active line
  editor and home the cursor to the viewport's top-left.
- **Input.** The host owns a line editor. The first `READ_LINE` that finds no
  completed line arms it and returns `-2`; while it is active every call returns
  `-2`; once a line is complete, the next call copies the bytes (no terminator),
  returns the length and forgets the line. The editor echoes printable ASCII,
  Backspace, Left/Right, Enter (complete), Escape (cancel); a capacity of 0 or a
  bad range is `-1` without arming. If the host closes its input source (a
  scripted `--display-input` runs out, or the window's close gesture), a
  non-empty draft is delivered first and then `READ_LINE`/`GET_KEY` answer `-4`.
  `READ_LINE_PREFILL` seeds the editor with a NUL-terminated printable string
  bounded by capacity and the columns left in the active viewport row; the editor's
  echo and Enter scroll stay inside the viewport. `GET_KEY` returns queued key codes
  (`0x08`, `0x09`, `0x0D`, `0x1B`, printable ASCII, `0x0102` Left, `0x0103`
  Right) or `-2`/`-4`; `GET_CLICK` returns absolute screen cell row/column and a
  button mask (left 1, right 2, middle 4) or `-2`. Input is polled: no input
  device raises an interrupt (the timer compare interrupt is separate, §8.3).
- **Viewport.** Version 4 adds `SET_VIEWPORT` (15), `GET_VIEWPORT` (16) and
  `RESET_VIEWPORT` (17): an absolute rectangle `row, col, rows, cols` in 0-based
  screen cells, default the full grid. A zero extent or a rectangle outside the
  grid is `-1` and changes nothing; setting the identical rectangle is a no-op, and
  a different valid rectangle cancels an active line editor and preserves the cursor's
  relative row/column, clamping it to the new extents. `CLEAR`, erase, text output and
  its controls, `CURSOR` validation and the line editor's row width are viewport-local;
  cursor coordinates are viewport-relative, while click coordinates remain absolute.
  `INFO` still reports the full grid and `GET_VIEWPORT` the rectangle, and
  `SET_COLOR`/`GET_COLOR`, `GET_KEY` and the input queues are unaffected.
  `RESET_VIEWPORT` — and a device reset — restores the full grid. The full rules are
  `krcm/docs/display-abi.md` §6.17–§6.20 and `../kr216-display.md` §4.15–§4.18.
- **Range colour.** Version 5 adds `CHANGE_COLOR_BG` (18) and `CHANGE_COLOR_FG`
  (19): a 12-byte block of six 16-bit words `row, col, rows, cols, color lo,
  color hi`. The rectangle is absolute grid coordinates; the active viewport is
  ignored and only the full grid clips it (parts outside the grid are ignored and the
  call succeeds). Every cell in the clipped rectangle changes, blank cells included,
  keeping its code and the other colour: `CHANGE_COLOR_BG` changes only the
  background and `CHANGE_COLOR_FG` only the foreground. A zero rows or cols, or a
  rectangle wholly outside the grid, is a success no-op. `row`, `col`, `rows` and
  `cols` are 16-bit quantities (a canonical value above `0xFFFF` is `-1`); the colour
  is a 32-bit XRGB8888 word stored verbatim, split low word first. The C wrappers
  take `const struct display_viewport *range` and `uint32_t color`; a `NULL` range is
  `-1`. The cursor, line editor, viewport, current colours and input queues are
  unchanged.
  The full rules are `krcm/docs/display-abi.md` §6.21 and `../kr216-display.md`
  §4.19–§4.20.
- **No readback, no UTF-8.** There is no command that returns a cell; every
  write is a hypercall, and the host renders. Cell codes are 16-bit, but guest
  strings are 8-bit bytes today; UTF-8 strings are deferred.
- **Capability probe.** A guest that wants to detect the display issues `INFO`
  and compares the ABI version (5 for this binding) or treats a failed call as
  "no display". An old host traps `SYS 5` as an unknown call; a new host and an
  old image are unaffected. A version-3 host answers `-3` to `SET_VIEWPORT`,
  `GET_VIEWPORT` and `RESET_VIEWPORT`; a version-4 host answers `-3` to
  `CHANGE_COLOR_BG` and `CHANGE_COLOR_FG`. A guest reads `INFO` before using them.

### 11.3 The family memory hypercall (`SYS 6`)

`memcpy`, `memmove` and `memset` are one host call on every KR machine. The guest
builds a six-word (12-byte) request block; the host validates it and performs the
operation with its own library (no guest loop). `R2` = block address, `R3` = 12;
a different length is `-1`. The block is:

| Word | Bytes | Field | Meaning |
| ---: | ---: | --- | --- |
| 0 | 0–1 | `operation` | 0 copy, 1 move, 2 fill |
| 1 | 2–3 | `destination` | guest address |
| 2 | 4–5 | `source` | guest address; unused by fill |
| 3 | 6–7 | `count` | byte count |
| 4 | 8–9 | `value` | fill pattern; unused by copy/move |
| 5 | 10–11 | `element_size` | fill unit: 1, 2 or 4; ignored by copy/move |

The request block, operation, fill element size, destination range and (for
copy/move) source range are validated before anything is written. Each range
must lie in `0x0100`–`0xFEFF`; a zero count touches nothing and is valid at any
address. A rejected request answers `-1` and writes nothing; success answers the
byte count. Copy and move both use an overlap-safe move; fill repeats the low
byte of `value` for an element size of 2 or 4. The guest trampoline is
`__krc_memory_request` in `syscalls.s`; `krc/targets/common/runtime/memory.inc`
defines the three wrappers once for every target.

### 11.4 Host filesystem (`SYS 35`–`39`)

The file calls use kr32's host-service numbers so a guest runtime source reads
the same on both machines; the argument ABI is KR216's (`R2` first, `R3`–`R5`
next, result in `R2`). The `vm` runner installs the sandboxed host filesystem.

| Call | Number | Arguments | Result |
| --- | ---: | --- | --- |
| `open` | 35 | `R2` = NUL-terminated path, `R3` = flags | descriptor (>= 3), or negative error |
| `close` | 36 | `R2` = descriptor | 0 or negative error |
| `read` | 37 | `R2` = descriptor, `R3` = address, `R4` = length | bytes read, 0 at end, or negative error |
| `write` | 38 | `R2` = descriptor, `R3` = address, `R4` = length | bytes written, or negative error |
| `seek` | 39 | `R2` = descriptor, `R3` = signed offset, `R4` = whence (0/1/2) | position or negative error |

Open flags are kr32's: bits 0–1 select read (0), write (1) or read/write (2);
bit 2 creates; bit 3 truncates; bit 4 appends. Errors are the low 16 bits of
kr32's values: `0xFFFF` = `-1` I/O failure, `0xFFFC` = `-4` invalid argument
(e.g. a bad descriptor or an unreadable/unwritable descriptor), `0xFFFB` = `-5`
quota exhausted, `0xFFF2` = `-14` (`EFAULT`) for a `read`/`write` guest buffer
outside `0x0100`–`0xFEFF`. The path is a NUL-terminated guest string in the same
window; a bad path pointer is `-4` in `R2`, not a trap. `read` and `write`
validate the complete buffer before moving bytes or consuming quota, so a
rejected call leaves the file position and contents unchanged. The sandbox is
the same as kr32's:

- every path is relative to one root (`--fs-root`, default `.`); absolute paths
  and `..` components are rejected, and the canonical target must remain inside
  the root;
- `--fs-read-only` rejects every open that would write;
- `--fs-quota` (default `1M`, `0` = unlimited) bounds the total bytes the run
  may write; a write that would pass the quota is rejected with `-5` and writes
  nothing;
- a rejected path or quota returns the negative code and never writes outside or
  past the limit.

The five thin C wrappers `open`, `close`, `read`, `write`, `seek` in `libc.c`
forward to the `__krc_file_*` trampolines, so a guest including `<unistd.h>` or
`<krc/host.h>` links. The same runtime builds unbuffered `FILE` streams
(`fopen`/`fdopen`, `fread`/`fwrite`, `fgets`/`fputs`, `fseek`/`ftell` and the
character/flags calls), file-backed `fprintf`/`vfprintf`, and `dprintf`/
`vdprintf` on those descriptors. The file calls are installed by the `vm` runner;
a `dbg` session does not install the host filesystem, so a guest that calls
`SYS 35`–`39` under the debugger traps (§14.5).

### 11.5 `sleep` (`SYS 64`)

`void sleep(unsigned long milliseconds)` is a krc extension declared in
`<stdlib.h>`: milliseconds, not the POSIX seconds of `<unistd.h>`'s `sleep`
(which is not provided). `unsigned long` is 32 bits in the C ABI's `R2:R3`
register pair, low word in `R2`; the call carries the duration there and answers
`0` in `R2:R3`. The host blocks for the requested time (`Sleep` on Windows,
`nanosleep` on Unix), so the guest retires no instructions while it waits; `0`
returns immediately. The trampoline is `__krc_sleep` in `syscalls.s`; the C
wrapper is `sleep` in `libc.c`. A debugger session may schedule the wait as a
recoverable yield rather than blocking the surface, but the guest sees the same
call.

---

## 12. Programming patterns

The assembler accepts the lowercase forms shown here; the disassembler prints
the same mnemonics. Symbolic immediates are 16-bit addresses; there is no
32-bit immediate load, and 32/64-bit constants are built from words or loaded
from `.rodata`.

**Load an address and read a global.** `LD Rd, #imm16` is three bytes; an
absolute load is one three-byte instruction. Remember that `R0` and `R1` are
constants: use `R2`–`R10` for addresses and data.

```asm
        ld r2, #table            ; 3 bytes: 16-bit address
        ld r3, [r2]              ; 2 bytes: load word
        ld r3, [counter]         ; 3 bytes: absolute load
```

**Use the stack.** There is no push-immediate; push a register or a mask:

```asm
        ld r2, #7
        push r2
        ...
        pop r2
```

`PUSH Rd`/`POP Rd` are the one-byte short forms of the single-bit mask.
`PUSH #0x0300`/`POP #0x0300` save `R8` and `R9` in one instruction each; the
push stores lowest-numbered first (so `R9` is at the lower address) and the pop
reverses it. Bits 13, 14 and 15 are rejected in every `#mask` form (§16); the
short `push fp`/`pop fp` are legal. Save `R11` or `R12` with a mask or explicit
moves if a routine needs them; `PUSH R0`/`POP R0` move the constants, not a
saved value.

**Make and unwind a frame.** `ENTER`/`LEAVE` with the same mask is the normal
prologue/epilogue; `alloca` is safe because `LEAVE` recovers `SP` from `FP`:

```asm
        enter #16, #0x0300       ; 16-byte frame, save R8 and R9
        ...
        leave #0x0300
        ret
```

**Index an array.** There is no scaled index mode (mode 7 is reserved). Shift
the index and add:

```asm
        shl r2, #1               ; word index -> byte offset
        add r2, r6               ; address = base (r6) + offset
        ld r3, [r2]
```

**Walk a byte string and print it.** Use `LDBU` (or `LDBS` for signed bytes) and
the runtime's `putchar` (which writes the display). `putchar` may clobber
caller-saved registers, so keep the pointer in `R8` and save it round the loop:

```asm
        push r8                  ; preserve the callee-saved pointer
        ld r8, #message
next:   ldbu r2, [r8]
        cmp r2, #0
        beq done
        call putchar
        add r8, #1
        bra next
done:   pop r8
```

A direct `SYS 5` `PUT_CHAR` or `PUT_STRING` avoids the call when code size
matters; `SYS 1` writes the console instead.

**Add a 64-bit value.** A 64-bit value occupies four words; add with carry
across all four. (`R8`/`R9` are callee-saved; save them in the frame if the
routine is called.)

```asm
        add  r2, r6              ; low word
        addc r3, r7
        addc r4, r8
        addc r5, r9              ; high word
```

`SUBB` borrows the same way; compare the high words first and the low words only
when the high words are equal. The 32/64-bit multiply, divide, remainder, shift
and conversion helpers live in `libc.c` and are emitted by the compiler; there is
no 32/64-bit ALU instruction (the `F2` escape is reserved).

**Use the FP unit.** `double` values are 8 bytes; `float` values are 4 bytes and
need `FLDS`/`FSTS` and `FRND`. Pointers come in `R2`–`R5`:

```asm
        fld  f0, [r2]            ; double
        fld  f1, [r3]
        fadd f0, f1
        fst  f0, [r4]
```

```asm
        flds f0, [r2]            ; float -> binary64
        fadd f0, f1
        frnd f0                  ; round to binary32 precision
        fsts f0, [r4]            ; binary64 -> float
```

**Compare floating point.** `FCMP` writes flags; check `V` first for unordered:

```asm
        fcmp f0, f1
        bvs unordered
        beq equal
        blt less
```

**Call a virtual function.** The vptr is at object offset 0 and points at the
first virtual slot:

```asm
        ld r7, [r2]              ; vptr
        ld r7, [r7]              ; slot 0; slot k is [r7+2k]
        call r7
```

**Exit.** Two forms; only `SYS 0` sets a status:

```asm
        ld r7, #0
        ld r2, #0
        sys                      ; exit(0), status 0
```

```asm
        halt                     ; stops the machine; the CLI returns status 0
```

Falling off the end of the image is not an exit: execution continues into
whatever bytes follow, or into the null/reserved window, and traps.

**A trap handler.** Vector 1 is at `0x0102`; the saved PC is at `[EFP+2]`. To
resume after `BRK`, advance the saved PC by 1 before `IRET`:

```asm
        ; install handler at 0x0102 (for example, store its address there)
handler:
        ld  r2, [r12+2]          ; saved PC = address of BRK
        add r2, #1
        st  [r12+2], r2
        iret                     ; restore flags/PC/EFP, SP += 6
```

A handler that uses `F0`–`F3` must save them itself; the hardware frame does not.

**Allocate memory.** `malloc` returns null when no free block or heap space can
satisfy the request (the heap stops at `__heap_end`, `0xE000`, and a request
larger than the 16-bit heap is refused); check it. `free` merges the block with
free neighbours and returns a block that reaches the top to the bump cursor, so a
loop that frees can allocate repeatedly:

```asm
        ld r2, #64
        call malloc
        cmp r2, #0
        beq out_of_memory
```

---

## 13. Instruction reference

### 13.1 Legend and addressing modes

| Symbol | Meaning |
| --- | --- |
| `Rd`, `Ra`, `Rb`, `Rs` | general registers `r0`–`r15` (disassembler names `r0`–`r10`, `flags`, `efp`, `fp`, `pc`, `sp`) |
| `Fd`, `Fs` | FP registers `f0`–`f3` |
| `#imm` | immediate; `#s8`/`#u8` are 8-bit, `#imm16` 16-bit, `#mask16` a register mask |
| `[mem]` | an address mode from the table below |
| `FP`, `SP`, `PC`, `EFP` | the ABI names for `r13`, `r15`, `r14`, `r12` |
| **Flags** | flags written; `—` means none; flags not listed keep their value |
| **Faults** | exceptional traps other than a bad encoding: `#BRK` (1), `#ILL` (2), `#OPERAND` (3), `#ADDR` (4) |

Address modes:

| Mode | Syntax | Extension | Forms |
| ---: | --- | --- | --- |
| 0 | register direct `Rb` | — | register operands, ALU, `JMP`/`CALL` target |
| 1 | immediate `#imm8`/`#imm16` | 1 or 2 bytes | ALU, loads, generic |
| 2 | register indirect `[Rb]` | — | loads/stores, generic, FP |
| 3 | auto-increment `[Rb]+` | — | loads/stores, generic, FP |
| 4 | auto-decrement `-[Rb]` | — | loads/stores, generic, FP |
| 5 | 8-bit displacement `[Rb+d8]` | 1 byte | Normal, generic, FP |
| 6 | 16-bit displacement `[Rb+d16]` | 2 bytes | generic only |
| 7 | reserved (`[Rb+Ri]`) | — | traps |

The step of `[Rb]+`/`-[Rb]` is the operand size: 1 for byte accesses, 2 for word,
4 for `FLDS`/`FSTS`, 8 for `FLD`/`FST`. A branch displacement is relative to the
**next** instruction; a data displacement (`[PC+d8]`, `[PC+d16]`) is relative to
the **instruction's own** address. Mode 6 with base `r0` is absolute addressing
(`[r0+d16]`), because `r0` reads as zero; the Register class also has direct
absolute `LD`/`ST` forms. `LEA` accepts the full address set. Auto-increment and
auto-decrement do not check alignment; the machine has no alignment fault.

Instruction classes and encodings are in §5.3 and the encoding summary in
§13.9. `F0` is the generic form: each of its two operands is a specifier
(`0 MMM RRRR`), at most one carries an extension, the first is the
data/destination register and the second the source/base/target. The `F0` op
bytes are in §13.9.

**Assembler coverage.** The tables below describe what the emulator decodes. The
current krc assembler accepts the compact, Normal, Register and FP forms, the
`LEA` forms (including the generic `F0` and `F1` LEA forms), and labels; it does
**not** currently accept `set<cond>`, `clr`, generic `mov Rd, #imm16`, the
absolute byte forms `LDBU`/`LDBS`/`STB [addr16]`, memory-target `jmp`/`call`, or
the non-`LEA` generic `F0` ALU/load/store spellings. The compiler emits only
forms the assembler accepts. The emulator and disassembler still decode these
encodings; where a row below says "decode-only", use the equivalent accepted
spelling (for example `ld`/`st` instead of `mov`/absolute byte forms, or the
Normal/Compact branch instead of `set<cond>`) or let the compiler emit it. The
assembler accepts `bal` as the mnemonic for `CALL rel9`; the disassembler prints
that encoding as `call <target>`. `#` introduces an immediate, not a label; a
label is written without `#`.

### 13.2 Data movement

| Mnemonic | Forms | Effect | Flags | Faults |
| --- | --- | --- | --- | --- |
| `MOV` | `MOV Rd, Rb` (compact); `MOV Rd, #imm16` (generic, decode-only) | `Rd ← Rb` / `Rd ← imm16` | — | `#ILL` reserved fields |
| `LD` | `LD Rd, #imm16`; `LD Rd, [addr16]`; `LD Rd, [Rb]`/`[Rb]+`/`-[Rb]`/`[Rb+d8]`; generic `[Rb+d16]` (decode-only) | load word; `LD #imm` is `Rd ← imm16` | — | `#ADDR` |
| `LDBU` | `LDBU Rd, [addr16]` (F1, decode-only); `[Rb]`/`[Rb]+`/`-[Rb]`/`[Rb+d8]`; generic (decode-only); `[PC+d8]` | load byte, zero-extend | — | `#ADDR` |
| `LDBS` | same forms as `LDBU` | load byte, sign-extend | — | `#ADDR` |
| `ST` | `ST [addr16], Rd`; `ST [Rb], Rd`; `[Rb]+`, `-[Rb]`, `[Rb+d8]`; generic (decode-only) | store word | — | `#ADDR` |
| `STB` | `STB [addr16], Rd` (F1, decode-only); `STB [Rb], Rd`; `[Rb]+`, `-[Rb]`, `[Rb+d8]`; generic (decode-only) | store low byte | — | `#ADDR` |
| `LEA` | `LEA Rd, [mem]`; `LEA Rd, [PC+d16]`; `LEA Rd, [SP+d16]` | `Rd ← effective address` | — | — (a malformed mode is `#ILL`; no memory access) |
| `SXTB` | `SXTB Rd` | `Rd ← sign_extend8(low byte)` | `Z N`; `C = V = 0` | — |

Notes:

- `LD Rd, #imm16` is the Register-class form `0x50–0x5F` (three bytes); Normal
  `LD Rd, #s8`/`#u8` and generic `MOV Rd, #imm16` are decode alternatives. The
  assembler emits the three-byte Register form for any 16-bit immediate, and a
  `ld` to an absolute address as the Register-class `[addr16]` form.
- The assembler's `mov` is the two-byte Compact `MOV Rd, Rb`; it has no
  immediate form. Use `ld Rd, #imm16` for a 16-bit constant.
- `LD`/`ST` are byte-granular and need no alignment in RAM. The I/O window accepts
  only aligned 16-bit accesses to its listed registers; any other access traps
  `#ADDR` (§8.3).
- `ST [Rb+d8], Rs` names the address first in assembly; the data register is
  the `Rd` field. In the generic `F0` store, the data register is specifier 1
  and the address specifier 2.
- `[Rb]+` reads the base before the access; when the destination register is
  also the base, the emulator writes the destination first and then applies the
  post-increment to that newly written value rather than to the old base:
  `ld r2, [r2]+` leaves the loaded word plus the step, and `lea r2, [r2]+`
  leaves the effective address plus 1 (§16). Use a different register when the
  base update matters.
- `LEA` never checks that the computed address is backed; an address computed by
  `LEA` is valid to produce and may fault on first use.

### 13.3 Integer arithmetic and logic

| Mnemonic | Forms | Effect | Flags | Faults |
| --- | --- | --- | --- | --- |
| `ADD` | `ADD Rd, Rb`; `ADD Rd, #s8`; generic `ADD Rd, #imm16` or `Rb` | `Rd ← Rd + x` | `Z N C V` | — |
| `ADDC` | `ADDC Rd, Rb`; generic register/immediate | `Rd ← Rd + x + C` | `Z N C V` | — |
| `SUB` | `SUB Rd, Rb`; `SUB Rd, #s8`; generic | `Rd ← Rd - x` | `Z N C V` | — |
| `SUBB` | `SUBB Rd, Rb`; generic | `Rd ← Rd - x - C` | `Z N C V` | — |
| `CMP` | `CMP Rd, Rb`; `CMP Rd, #s8`; `CMP Rd, #u8`; generic | flags from `Rd - x`; no destination write | `Z N C V` | — |
| `INC` | `INC Rd` (short) | `ADD Rd, #1` | `Z N C V` | — |
| `DEC` | `DEC Rd` (short) | `SUB Rd, #1` | `Z N C V` | — |
| `NEG` | `NEG Rd` (compact) | `Rd ← 0 - Rd` | `Z N C V` | — |
| `AND` | `AND Rd, Rb`; `AND Rd, #u8`; generic | `Rd ← Rd & x` | `Z N`; `C = V = 0` | — |
| `OR` | `OR Rd, Rb`; `OR Rd, #u8`; generic | `Rd ← Rd \| x` | `Z N`; `C = V = 0` | — |
| `XOR` | `XOR Rd, Rb`; `XOR Rd, #u8`; generic | `Rd ← Rd ^ x` | `Z N`; `C = V = 0` | — |
| `NOT` | `NOT Rd` (compact) | `Rd ← ~Rd` | `Z N`; `C = V = 0` | — |
| `MUL` | `MUL Rd, Rb` (compact); generic register form | `Rd ← low word(Rd * Rb)` | `Z N` from low word; `C = V = 0` | — |
| `MULH` | `MULH Rd, Rb` (compact); generic | `Rd ← high word(signed Rd * signed Rb)` | `Z N` from high word; `C = V = 0` | — |
| `DIV` | `DIV Rd, Rb` (Normal, two bytes) | `Rd ← unsigned Rd / Rb` | `Z N`; `C = V = 0` | `#OPERAND` if `Rb = 0` |
| `DIVS` | `DIVS Rd, Rb` (Normal, two bytes) | `Rd ← signed Rd / Rb`, truncating toward zero | `Z N`; `C = V = 0` | `#OPERAND` if `Rb = 0` |
| `SETcc` | `set<cond> Rd` (Normal 19; decode-only in the current assembler) | `Rd ← condition holds ? 1 : 0`; conditions 0–13 only | — | `#ILL` for condition 14/15 or non-zero second payload byte |

Notes:

- `C` on `SUB`/`SUBB`/`CMP`/`DEC`/`NEG` is *no borrow*: set when the left operand
  is at least the right as unsigned. `V` is signed overflow. `ADDC` adds the
  carry bit; `SUBB` subtracts it.
- `MULH` is the **signed** high word. The unsigned high word of a 16x16 product
  is `MULH(a,b) + (a < 0 ? b : 0) + (b < 0 ? a : 0)` because a value with bit 15
  set is negative as signed; there is no `MULHU` opcode. `MUL`'s overflow is not
  trapped; `MULH`/`MUL` treat operands as signed for the high word.
- `DIV`/`DIVS` produce the quotient only; there is no remainder instruction. The
  compiler synthesises `a - (a / b) * b` for `%`. `DIVS` of `-32768 / -1` wraps to
  `-32768` and does not trap; `DIV`/`DIVS` by zero trap `#OPERAND`.
- `CMP` writes no register. Immediate forms in Normal are signed `#s8` for
  `ADD`/`SUB`/`CMP` and unsigned `#u8` for `CMP`/logic; the assembler uses the
  generic `F0` immediate when the value needs 16 bits. `AND`/`OR`/`XOR` Normal
  immediates are `#u8`.
- `SXTB` sign-extends the low byte of `Rd` and sets `Z N`, clearing `C`/`V`.

### 13.4 Shifts

| Mnemonic | Forms | Effect | Flags |
| --- | --- | --- | --- |
| `SHL` | `SHL Rd, Rb`; `SHL Rd, #n` (0–15); generic | `Rd ← Rd << n` | `Z N`; `V = 0`; `C` = last bit out |
| `SHR` | `SHR Rd, Rb`; `SHR Rd, #n`; generic | `Rd ← Rd >> n`, zero fill | `Z N`; `V = 0`; `C` = last bit out |
| `SAR` | `SAR Rd, Rb`; `SAR Rd, #n`; generic | `Rd ← signed Rd >> n`, sign fill | `Z N`; `V = 0`; `C` = last bit out |

The count is 0–15. A register count uses its low four bits (so 16 behaves as 0);
the assembler rejects an immediate of 16–255, while the decoder masks such a
hand-encoded immediate to its low four bits. With `n = 0` the result is unchanged,
`Z`/`N` come from the unchanged value, `V` is cleared and `C` is unchanged. `C`
for a non-zero count is bit `16 - n` of the source for `SHL` and bit `n - 1` for
`SHR`/`SAR`. There are no rotate instructions on this machine; synthesize one
from shifts and `OR`/`AND`. A 32/64-bit shift is emitted as a call to the
runtime's `__krc_shl32`/`shr32`/`sar32` and 64-bit helpers.

### 13.5 Branches, calls and returns

| Mnemonic | Forms | Effect | Flags | Faults |
| --- | --- | --- | --- | --- |
| `Bcc` (`BEQ`, `BNE`, `BCS`, `BCC`, `BMI`, `BPL`, `BVS`, `BVC`, `BHI`, `BLS`, `BGE`, `BLT`, `BGT`, `BLE`) | `b<cond> rel9` | if condition, `PC ← next + disp` | — | — |
| `BRA` | `bra rel9` | `PC ← next + disp` | — | — |
| `JMP` | `jmp r3`; `jmp addr16`; `jmp [mem]` (generic target, decode-only) | `PC ← target` | — | `#ADDR` if fetching the target faults |
| `CALL` | `call r3`; `call rel9`; `call addr16`; `call [mem]` (generic, decode-only) | push `next_pc`; `PC ← target` | — | `#ADDR` on stack or fetch |
| `RET` | `ret` | `target ← mem16[SP]`; `SP += 2`; `PC ← target` | — | `#ADDR` |

Notes:

- A branch target is a signed 9-bit displacement (`rel9`, relative to the next
  instruction, range −256..+255); the assembler also accepts a label. A register
  target is the register value; a generic memory target is the word loaded from
  that address. `call rel9` and `bra rel9` are the Compact branch class's
  condition codes 14 and 15; the assembler spells `call rel9` as `bal` and
  `bra rel9` as `bra`.
- `CALL` decrements `SP` by 2 and stores the return address (the address after
  the `CALL`) at the new `SP`. `RET` loads the word at `SP` and adds 2. Neither
  touches flags. The machine has no alignment check on branch targets; an
  unaligned target is fetched from that byte address (instructions may be
  unaligned).
- An indirect `JMP`/`CALL` may name any register, including `r0`/`r1` (target 0
  or 1); in practice target 0 traps on fetch.
- A `RET` whose target is outside the executable sections is not a fault by
  itself; it will fault when the next instruction is fetched. `--trace-leave`
  reports such a return with the stack words (§14.3).

### 13.6 Stack and frames

| Mnemonic | Forms | Effect | Flags | Faults |
| --- | --- | --- | --- | --- |
| `PUSH` | `push Rd` (short); `push #mask16` (Normal) | `SP -= 2`; `[SP] ← Rd` / push each masked register in ascending order | — | `#ADDR` |
| `POP` | `pop Rd` (short); `pop #mask16` (Normal) | `Rd ← [SP]`; `SP += 2` / pop in descending order | — | `#ADDR` |
| `PUSH`/`POP` | short forms of the single-bit mask | `PUSH R0`/`R1` push constants 0/1; `PUSH R14`/`R15` and `POP R14`/`R15` are illegal | — | `#ILL` for `R14`/`R15` short forms |
| `ENTER` | `enter #frame8, #mask16` (`F7`, 4 bytes); `enter #frame16, #mask16` (`F8`, 5 bytes) | save `FP`, set `FP`, push mask, `SP -= frame` | — | `#ADDR` on a stack access |
| `LEAVE` | `leave #mask16` (Normal) | `SP = FP - 2*popcount(mask)`; pop mask; restore `FP`; `SP += 2` (return address remains) | — | `#ADDR` |

`PUSH #mask16` stores one word per set bit in ascending register order (`R0`
first, `R15` last), so the highest-numbered register ends at the lowest address;
`POP #mask16` reads in descending order and exactly reverses it. Bits 14 and 15
(`PC`, `SP`) are illegal in a mask; bits 0 and 1 are legal and move constants.
The current emulator also rejects bit 13 (`FP`) in `PUSH #mask`/`POP #mask`
(§16), although the short `push fp`/`pop fp` forms are legal. `ENTER`/`LEAVE`
masks must have bits 13–15 clear and an even frame size. `ENTER` saves `FP` at
the new `SP`, points `FP` there, pushes the mask and subtracts the frame size;
`LEAVE` recomputes `SP` from `FP` (so `alloca`/variable frames unwind), pops the
mask, restores `FP` and leaves the return address on top of stack for `RET` or a
tail-call `JMP`. `ENTER` and `LEAVE` do not touch flags. The short `PUSH`/`POP`
form is one byte; the mask form is three bytes (`0xD7`/`0xD8` + 16-bit mask).
There is no alignment check on `SP`; the ABI keeps it even.

### 13.7 Floating point

`F3` register-register (binary operations read `Fd` as the left operand;
unary operations require `Fs = 0`):

| Mnemonic | Operands | Effect | Flags |
| --- | --- | --- | --- |
| `FADD` | `Fd, Fs` | `Fd ← Fd + Fs` | — |
| `FSUB` | `Fd, Fs` | `Fd ← Fd - Fs` | — |
| `FMUL` | `Fd, Fs` | `Fd ← Fd * Fs` | — |
| `FDIV` | `Fd, Fs` | `Fd ← Fd / Fs` | — |
| `FNEG` | `Fd` | flip the sign bit | — |
| `FABS` | `Fd` | clear the sign bit | — |
| `FSQRT` | `Fd` | correctly rounded square root | — |
| `FMOV` | `Fd, Fs` | `Fd ← Fs` | — |
| `FCMP` | `Fd, Fs` | `N = Fd < Fs`; `Z = Fd == Fs`; `V = unordered`; `C = 0` | `Z N C V` |
| `FRND` | `Fd` | round to the nearest binary32 value, widened back to binary64 | — |

`F4` FP load/store (mode `[Rb]`, `[Rb+d8]`, `[Rb]+`, `-[Rb]`; step 4 for the
4-byte forms, 8 for the 8-byte forms):

| Mnemonic | Operands | Effect | Flags |
| --- | --- | --- | --- |
| `FLD` | `Fd, [mem]` | load 8 bytes into `Fd` | — |
| `FST` | `Fd, [mem]` (assembled `fst f1, [r2]`) | store 8 bytes of `Fd` | — |
| `FLDS` | `Fd, [mem]` | load 4 bytes, binary32 → binary64 | — |
| `FSTS` | `Fd, [mem]` | store 4 bytes, binary64 → binary32 (round-to-nearest-even) | — |

`F5` conversions (`Fd` and `Rb` both appear; the first operand is the
destination):

| Mnemonic | Operands | Effect | Faults |
| --- | --- | --- | --- |
| `I2F` | `Fd, Rb` | signed 16-bit → binary64 | — |
| `U2F` | `Fd, Rb` | unsigned 16-bit → binary64 | — |
| `F2I` | `Rb, Fd` | binary64 → signed 16-bit, truncating toward zero | `#OPERAND` on NaN/out of range |
| `F2U` | `Rb, Fd` | binary64 → unsigned 16-bit, truncating toward zero | `#OPERAND` on NaN/out of range |

`F6` stack moves: `fpush Fd` (`SP -= 8`; store 8 bytes), `fpop Fd` (`SP += 8`;
load 8 bytes). `F2` is reserved for a future 32/64-bit integer escape and traps;
`F9`–`FF` are reserved. All FP arithmetic uses round-to-nearest-even, has no
traps and no status flags; NaN results are quiet NaNs, overflow is infinity,
divide-by-zero is infinity. `FCMP` is the only FP instruction that writes flags.
The hardware trap frame does not save `F0`–`F3`; a handler that uses them saves
them itself. For strict binary32, `float` is loaded with `FLDS`, operated on in
binary64, rounded with `FRND`, and stored with `FSTS`; `double` uses `FLD`/`FST`.

### 13.8 System and trap instructions

| Mnemonic | Encoding | Effect | Flags | Faults |
| --- | --- | --- | --- | --- |
| `NOP` | `0x71` | nothing | — | — |
| `EI` | `0x74` | set `I` | `I` | — |
| `DI` | `0x75` | clear `I` | `I` | — |
| `HALT` | `0x76` | stop the machine as `Halted` | — | — |
| `BRK` | `0x72` | breakpoint trap (vector 1), saved PC = `BRK`'s address | — | `#BRK` |
| `SYS` | `0x73` | host hypercall (§11) | — | `#OPERAND` for an unknown call |
| `IRET` | `0x77` | restore `PC`, `FLAGS`, `EFP` from the frame; `SP += 6` | restored | `Faulted` if `EFP = 0` |
| `RDCYCLE` | `0x78` | `R2 ← low word(cycles)` | — | — |
| `RET` | `0x70` | pop `PC` | — | `#ADDR` |

`BRK` raises the breakpoint trap and saves its own address as the saved `PC`, so
a handler must advance the saved PC to resume after it. `SYS` executes the host
call with `PC` still at the `SYS` instruction; on a normal return the instruction
retires to the next one, and it never pushes a trap frame. `HALT` and the
`0xFF20` system word stop the machine without an exit status (`0`); `SYS 0` sets
the exit status. `IRET` restores every flag bit, including `I` and `T`, and
clears the machine's trap record; with `T` set, a traced `IRET` immediately
re-enters the breakpoint handler. `SYS` is not a trap and leaves flags alone.
There is no `INT` instruction and no `RETI`; the trap return is `IRET`.

### 13.9 Encoding summary and verified vectors

The first-byte map:

| First byte | Class | Length |
| --- | --- | ---: |
| `0x00`–`0x0F` | `push rd` | 1 |
| `0x10`–`0x1F` | `pop rd` | 1 |
| `0x20`–`0x2F` | `inc rd` | 1 |
| `0x30`–`0x3F` | `dec rd` | 1 |
| `0x40`–`0x4F` | `call rd` | 1 |
| `0x50`–`0x5F` | `ld rd, #imm16` | 3 |
| `0x60`–`0x6F` | `ld rd, [addr16]` | 3 |
| `0x70`–`0x77` | system | 1 |
| `0x78` | `rdcycle` | 1 |
| `0x79`–`0x7F` | reserved | trap |
| `0x80`–`0x9F` | compact register | 2 |
| `0xA0`–`0xBF` | compact branch | 2 |
| `0xC0`–`0xDF` | normal (`0xD9`/`0xDA` = `div`/`divs`, 2 bytes) | 3 (2) |
| `0xE0`–`0xEF` | `st [addr16], rd` | 3 |
| `0xF0` | generic | 4–6 |
| `0xF1` | long integer | 4 |
| `0xF2` | reserved | trap |
| `0xF3` | FP register | 2 |
| `0xF4` | FP load/store | 3–4 |
| `0xF5` | FP conversion | 3 |
| `0xF6` | FP push/pop | 2 |
| `0xF7` | `enter` short | 4 |
| `0xF8` | `enter` long | 5 |
| `0xF9`–`0xFF` | reserved | trap |

The generic `F0` operation bytes: `0x00` `MOV`, `0x01` `ADD`, `0x02` `ADDC`,
`0x03` `SUB`, `0x04` `SUBB`, `0x05` `AND`, `0x06` `OR`, `0x07` `XOR`,
`0x08` `CMP`, `0x09` `MUL`, `0x0A` `MULH`, `0x0B` `SHL`, `0x0C` `SHR`,
`0x0D` `SAR`, `0x0E` `LD`, `0x0F` `ST`, `0x10` `LDBU`, `0x11` `LDBS`,
`0x12` `STB`, `0x13` `LEA`, `0x14` `NEG`, `0x15` `NOT`, `0x16` `SXTB`,
`0x17` `DIV`, `0x18` `DIVS`, `0x19` `JMP`, `0x1A` `CALL`; `0x1B`–`0xFF` are
reserved. `F1` ops: 0 `LDBU [addr16]`, 1 `LDBS [addr16]`, 2 `STB [addr16]`,
3 `LEA Rd,[PC+d16]`, 4 `LEA Rd,[SP+d16]`; 5–15 reserved. `F3` ops: 0 `FADD`,
1 `FSUB`, 2 `FMUL`, 3 `FDIV`, 4 `FNEG`, 5 `FABS`, 6 `FSQRT`, 7 `FMOV`, 8 `FCMP`,
9 `FRND`; 10–15 reserved. `F4` ops: 0 `FLD`, 1 `FST`, 2 `FLDS`, 3 `FSTS`;
4–15 reserved. `F5` ops: 0 `I2F`, 1 `U2F`, 2 `F2I`, 3 `F2U`; 4–15 reserved.
`F6` ops: 0 `FPUSH`, 1 `FPOP`; 2–63 reserved. `F7`/`F8` are `ENTER` with an
8-bit/16-bit frame. `F2` and `F9`–`FF` trap.

The words below are produced by the current krc assembler and accepted by this
emulator; [../kr216-isa.md](../kr216-isa.md) Appendix A carries all 60 vectors
and `tests/vector_test.cpp` runs them. A representative assembler-produced set:

| Instruction | Encoding |
| --- | --- |
| `push fp` | `0D` |
| `ret` | `70` |
| `nop` | `71` |
| `brk` | `72` |
| `sys` | `73` |
| `halt` | `76` |
| `iret` | `77` |
| `rdcycle` | `78` |
| `inc r2` | `22` |
| `call r3` | `43` |
| `mov r3, r0` | `80 30` |
| `add r3, r4` | `81 34` |
| `cmp r4, r0` | `88 40` |
| `ldbu r4, [r2]` | `90 42` |
| `jmp r3` | `9F 30` |
| `mov fp, sp` | `80 DF` |
| `beq +6` | `A0 06` |
| `bra -9` | `BF F7` |
| `ld r4, [r5+3]` | `C0 45 03` |
| `ld r4, #0x34` | `54 34 00` |
| `shl r2, #3` | `D4 20 03` |
| `div r2, r3` | `D9 23` |
| `sxtb r4` | `DB 40 00` |
| `call 0x0200` | `D0 00 02` |
| `push #0x0300` | `D7 00 03` |
| `pop #0x0300` | `D8 00 03` |
| `leave #0x0300` | `DC 00 03` |
| `ld r2, #0x1234` | `52 34 12` |
| `ld r6, [0x4000]` | `66 00 40` |
| `st [0x4000], r6` | `E6 00 40` |
| `lea r2, [sp+6]` | `F1 42 06 00` |
| `fadd f0, f1` | `F3 01` |
| `fcmp f0, f1` | `F3 81` |
| `frnd f1` | `F3 94` |
| `fld f0, [r2+8]` | `F4 01 20 08` |
| `fst f1, [r2]` | `F4 14 20` |
| `fsts f1, [r2+4]` | `F4 35 20 04` |
| `i2f f0, r2` | `F5 00 20` |
| `f2i r2, f0` | `F5 20 20` |
| `fpush f1` | `F6 01` |
| `fpop f1` | `F6 05` |
| `enter #8, #0x0300` | `F7 08 00 03` |
| `enter #300, #0` | `F8 2C 01 00 00` |

Those encodings are the ones the assembler emits for the source spelling. The
emulator also decodes the ISA Appendix A forms the assembler does not emit; these
are decode-only in this tree:

| Instruction (decode-only) | Encoding |
| --- | --- |
| `setlt r2` | `D3 2B 00` |
| `ldbu r2, [0x4000]` | `F1 02 00 40` |
| `mov r2, r3` (generic; assembles compact as `80 23`) | `F0 00 02 03` |
| `ld r2, [r3+4]` (generic; assembles Normal as `C0 23 04`) | `F0 0E 02 53 04` |
| `mov r2, #0x4000` (generic; use `ld r2, #0x4000` = `52 00 40`) | `F0 00 02 10 00 40` |
| `ld r2, [r3+6]` (generic; assembles Normal as `C0 23 06`) | `F0 0E 02 63 06 00` |
| `st [r3+2], r2` (generic; assembles Normal as `C1 23 02`) | `F0 0F 02 53 02` |

For example, `ld r2, #0x2A` is `52 2A 00` (Register class, `0x50 | 2`) and
`mov r2, r3` is `80 23` (Compact); the assembler picks the shortest form it
supports. In `push #0x0300` the mask is `0x0300`; the emulator's decoder rejects
bit 13 in mask instructions (§16).

---

## 14. Debugging, KDBG and the debugger

`kr216` hosts the krdbg surface in process: `kr216 dbg <image>` opens the
windowed debugger, `--load <source>` builds a source first, and `--headless`
renders and exits. There is no separate debugger executable in the release
`bin/`; `krdbg_demo` remains the screenshot/headless test harness in the
debugger component.

### 14.1 The `dbg` command

```powershell
.\bin\kr216.exe dbg .\examples\build\kr216\virtual.kr216
.\bin\kr216.exe dbg --load .\examples\virtual.cpp --toolchain .\bin --headless --frames 1 --print-status
```

Session options: `--load <path>` (source to build and load), `--toolchain <dir>`
(default: a collection beside the executable, or an installed prefix with `krc`,
`krld` and `share/krc/sysroot`), `--source-root <dir>` (default: the
collection/prefix root owning the executable — `bin/`, `bin/debug/` or an
installed prefix — else the checkout root), `--break-line <n>`, `--run <n>`,
`--frames <n>`, `--headless`, `--no-stop-at-main`, `--print-status`, `--dap`
(DAP over stdio; accepted by all three VMs, see
[`debugger/docs/dap.md`](../../../debugger/docs/dap.md)), `--http <port>`,
`--no-viewer` and `--http-allow-writes` (the loopback HTTP debug API; mutually
exclusive with `--dap`, see
[`debugger/docs/http-debug-api.md`](../../../debugger/docs/http-debug-api.md)).
`dbg` takes either an
image or `--load`, not both. A
headless smoke run on an image prints the settings source, then the pause state
and the frame hash, for example:

```text
status: paused at 0200
frame hash A179ADC0486D25DA 1440x900
```

The debugger loads a `.kr216` executable (a raw image has no KDBG, sections or
source records). It stops at `main` (or the entry) unless `--no-stop-at-main`;
`--frames N` runs and exits 0 when the window closes or the frame budget is
reached. An unreadable image, failed build or failed load is status 125. A
source build uses the same krc/krld and runtime as §1.5; the toolchain's
defaults find the runtime sources and sysroot. The debugger's default source root
is the collection/prefix root owning the executable (`bin/`, `bin/debug/`, or an
installed prefix); a tree-built `krdbg_demo` defaults to the checkout root.

Source paths in KDBG are what `--source-root` recorded at compile/link time.
Compile with `--source-root=<root>` so the records are `examples/...`,
`runtime/kr216/...`, `share/krc/sysroot/...`; the debugger resolves them under its
default source root. In the repository the same files are at
`vm/kr216/examples/...` and `krc/targets/kr216/runtime/...`; a VM run from `bin/`
needs `--source-root <repo>` to resolve repository-root-relative records.

The debugger's DISPLAY tab is the same `TextDisplay` the guest writes; its COM
tab is the console/debug serial stream (`SYS 1`/`SYS 2`, `0xFF00`–`0xFF04`).
`SYS 5` display calls and the runtime's stdio travel to the DISPLAY view, while
console bytes stay on COM. The debugger's frame walk reads `[FP]`/`[FP+2]`
(`frame = 0`, return PC at `FP + 2`) and locals at negative offsets, matching
`ENTER`/`LEAVE`.

### 14.2 KDBG

The `.kdbg` section is unallocated debug data in the `K216` container; the loader
does not copy it into the 64 KiB space. `krc --dump-symbols image.kr216` decodes
it:

```text
KDBG target=4 abi=1 sources=1 lines=6 functions=2 symbols=0 variables=2 types=3 minor=1 pointer=2 locations=0 scopes=2 varinfo=2 indirectVariables=0
source 0 examples\hello-class.cpp
line 0x236 source=0 line=6 column=9
function Point::sum 0x236-0x256 frame=8 type=i16
function main 0x25a-0x274 frame=6 type=i16
type ptr<Point> size=2 kind=pointer target=Point
variable main.point offset=4 type=Point size=4
```

`target=4` is KR216, `pointer=2` is the 16-bit pointer width; `function` lines
carry the address range and ENTER frame size, `source`/`line` records carry the
debug paths and line table, and `type`/`variable`/`scope`/`varinfo` records
carry the debugger's locals and frames. The format is owned by
[../../../krc/docs/symbols.md](../../../krc/docs/symbols.md) and
[ADR 0009](../../../krc/docs/decisions/0009-kdbg-v1-freeze.md).

`--symbols <path>` on `vm` does not parse KDBG: it reads only the
`function NAME 0xSTART-0xEND` lines of a text listing, which is exactly what
`krc --dump-symbols` prints. Use it to label the trap report and the debug
instruments; the debugger itself reads the embedded `.kdbg` for variables, line
breakpoints and source resolution. A GC link trims KDBG records of collected
functions and coalesces redundant line runs, so a GC image has fewer line
records than a no-GC image; source-level breakpoints still resolve.

### 14.3 Debug instruments

`--trace`, `--trace-tail`, `--trace-leave`, `--trace-sp` and `--trace-fault`
share one trace stream with these line shapes:

```text
0x0200: 0x0058                                  # --trace, base word before each instruction
fault pc=0x4CB3 vector=4 address=0x0000         # --trace-fault, new trap
sp-lost at pc=0x0237: 0xFEF0 -> 0x0002          # --trace-sp, SP odd or below 0x0100
leave at pc=0x02C2 -> pc=0x0000 sp=0xFEE0       # --trace-leave, RET outside executable sections
  [sp+ 0] = 0x0000                              #   followed by seven stack words
tail: last 2 instruction addresses, oldest first # --trace-tail, at the end
  pc=0x0200
  pc=0x0203
```

The watch instruments print on stdout:

```text
watch 0xFEC2 at pc=0x0237: 0x0000 -> 0x035E
page 0xFE00 at pc=0x0237: 0x00 -> 0x5E
fp 0x0000 -> 0xFEEE at pc=0x0200
break at 0x0200: r2=0x0000 r3=0x0000 r4=0x0000 r5=0x0000 r6=0x0000 r7=0x0000 r8=0x0000 r9=0x0000 fp=0x0000 sp=0xFEF0
```

`--watch-page` watches the 4096-byte page containing its argument (the argument
is masked to a 4 KiB base, `addr & 0xF000`); `--watch` watches one 16-bit word.
`--break <addr>` prints the registers at each hit and stops at the `--break-max`
hit (default 1). The stop is taken inside the step loop and maps through the
budget path: the run returns **124**, not a clean 0, and with an explicit
`--max-steps` the budget message also prints; with the default unlimited budget
no message prints. The breakpoint output itself is correct and the registers are
the machine's state at the instruction whose address matched. `--break-max` with
a budget larger than the number of hits lets the program run to its normal end.
`--watch-page` costs one read per byte per instruction, so use it on short runs.

`--symbols` labels trap-report addresses (`function+0xoffset`); without it the
same addresses are printed unlabelled. `--dump display` runs before the stop
switch, so a faulting run still prints the console/display sections. `--stats`
is printed after the stop and counts `traps=1` for a fault. The trap report and
`--trace-fault` show the first cause's vector, address, width and direction;
a fetch fault says `while fetching an instruction` and a word access says
`while reading 2 bytes` / `while writing N bytes`.

### 14.4 Trap reports, breakpoints and the stack walk

`vm`'s trap report is described in §2.3. The stack walk follows `R13`:
`[FP]` is the caller's FP and `[FP+2]` the return address (`ENTER` stores `FP`
and `CALL` left the return address two bytes above). It is bounded to 16 frames,
requires an even, in-range, strictly rising `FP`, and prints `(unwindable at
0x...)` instead of looping. When the chain yields fewer than two frames, the
top 256 bytes above the interrupted `SP` are scanned and each word that lands in
a known function is printed as `(candidate)`; a local can hold a code address
too, which is why candidates are kept separate from `#n` frames. A hand-written
helper without a frame or a zeroed `FP` therefore still gets useful labels if
`--symbols` is supplied.

### 14.5 Debugger limits

- The file host services (`SYS 35`–`39`) are installed by the `vm` runner, not by
  a `dbg` session; a guest that calls them under the debugger traps. `SYS 3`
  still returns the machine's time value (0 in the CLI), and `SYS 4` still goes
  to the debug buffer.
- `--symbols` is a function-label listing, not KDBG; line breakpoints and
  variables need embedded KDBG and the debugger.
- The display is text only; the debugger's DISPLAY view is a host text grid, not
  a framebuffer.
- The debugger is a GUI session on a platform window; `--headless` is the
  automated path. `--dap` is accepted and serves DAP over stdio (all three VMs;
  see [`debugger/docs/dap.md`](../../../debugger/docs/dap.md)).

---

## 15. Examples

The in-tree examples are under `vm/kr216/examples/`:

| Source | Demonstrates | Expected display output | Exit |
| --- | --- | --- | --- |
| `virtual.cpp` | abstract base, override, virtual dispatch, `double`, `new`/`delete` | `area_x100=625` | 42 |
| `exceptions.cpp` | `throw` inside `try`, local destructor during unwinding, catch by reference | `caught 42, cleaned=1` | 42 |
| `containers.cpp` | `std::string`, `std::vector<int>`, `push_back`, `append`, `printf` | `kr216 ready: 4 values, last=9` | 42 |

Build and run one with the §1.5 recipe (replace `virtual` with `exceptions` or
`containers`), then:

```powershell
.\bin\kr216.exe vm .\examples\build\kr216\virtual.kr216 --display null --dump display --max-steps 1000000
```

```text
console:

display:
area_x100=625
kr216: display: null backend 800x630, 1 present, presentation hash ...
```

`--dump display` shows the screen; the `display:` diagnostic is on stderr. The
examples are also a quick check of the runtime link: without `display.kro` the
stdio path reports its missing display symbols, a throwing program needs `eh.s`,
and without `--gc-sections` the image loads the whole runtime and may leave
little heap.

The proposed release layout (§1.2) is expected to carry a flat portable example
set (`helloworld.cpp`, `hello-class.cpp`, `hello.c`, `members.cpp`,
`balanced-tree.cpp`, `sleep-print.cpp`, `types.c`, `floats.c`, `varargs.c`,
`cxx_libc.cpp`, `exceptions.cpp`) plus target-specific and pending groups; the
release-layout trial ran those on all three targets. They are proposed release
content, not files in this repository at this revision; the three in-tree
examples above are the KR216 sources the tree ships for this target.

The guest tests under `vm/kr216/src216/` are larger worked examples of the
features described here: `hello.c`, `abi.c`/`abi_callee.s`, `long_literal.c`,
`long_long_*.c`, `float_*.c`/`double_*.c`, `display.c`, `stdio.c`,
`cpp_containers.cpp`, `cpp_exceptions*.cpp`, `cpp_rtti.cpp`, `cpp_m4.cpp`,
`trap_null.c`/`trap_frameless.c`, `memory.c` and `init_array.s`;
`tests/guest_file_io.c` is the file-API guest. `vm/kr216/benchmarks/` holds the fixed
density corpus (`string_copy.c`, `printf.c`, `container.cpp`, `recursive.c`,
`fp_loop.c`), measured by the development tool `tools/kr216-bench`; neither the
corpus nor the bench tool is installed in a release.

For a quick smoke test of the installed tools, `krc --dump-symbols` on the
C++ example shows the KDBG records, and `kr216 dis` shows the per-function
sections. The debugger (`kr216 dbg`) loads the same image with source, variables
and frames.

---

## 16. Limitations, gaps and conformance notes

This section collects the limits a programmer is likely to hit and the places
where the current implementation differs from the older ISA/ABI text. The
frozen ISA is authoritative for the architecture; where the emulator differs,
the difference is listed here so a program can be written for the machine that
runs it.

### 16.1 Memory, stack and code size

- **64 KiB is the whole address space.** The image, heap and stack share
  `0x0100`–`0xFEFF`. `malloc` stops at `__heap_end = 0xE000`; reset `SP` is
  `0xFEF0`; the image must stay below the heap/stack. There is no paging,
  banking or more-than-64 KiB mode; the `F2` escape is reserved.
- **The stack and linker symbols disagree.** The ISA reset state sets
  `SP = 0xFEF0`; the linker emits `__stack_top = 0xF000` and
  `__stack_limit = __heap_end = 0xE000`; the ABI appendix says the stack is
  `0xE000`–`0xEFFF` growing down from `0xF000`. The machine starts at `0xFEF0`
  and the heap stops at `0xE000`. Do not assume the ABI's `0xE000`–`0xF000`
  range is the whole stack, and do not place an image above `0xE000` unless you
  account for the initial stack.
- **`--gc-sections` is effectively required** for small heap/stack. The runtime
  is per-function sections, but without GC the whole `libc`/`display`/`eh`
  runtime is loaded; a printf/float program can pass `0x9000` before any user
  data. The CMake recipes and the release example recipe pass GC; a hand link
  should too. GC is section-level and keeps `.init_array`/`.fini_array` roots;
  it drops unreferenced functions and their debug records.
- **The heap does not compact.** The runtime's `malloc` is the shared family
  heap: first-fit over an address-ordered single-linked free list, splitting a
  freed block when the remainder can hold a header and an aligned payload,
  coalescing physically adjacent free blocks in both directions on `free`, and
  returning a merged block that reaches the bump cursor to the top. There is no
  previous pointer, footer or boundary tag, so `free` is O(n) in the number of
  free blocks, and no compaction or moving of live blocks, so external
  fragmentation can still make a request fail even though enough free bytes exist
  across separate blocks. `free(NULL)` is a no-op, `calloc` zeroes its block
  (through the family `memset` above 32 bytes) and refuses a 16-bit
  `count * size` overflow, and `realloc` copies the smaller of the old recorded
  size and the new request, then frees the old block; a failed `realloc` leaves
  the original allocated. `new`/`delete`, `std::string` growth and `std::vector`
  growth allocate from the same heap. `_heapwalk` reports the free list and the
  separate unallocated top region (`top_bytes`), which is where a freed top block
  goes; a long-running or allocation-heavy program can still exhaust
  `__heap_end = 0xE000` through fragmentation or through a request larger than
  the remaining top space. There is no `sbrk` and no guard band between the heap
  and the stack. Check allocation results.
- **Unbuffered file stdio.** The file API (`open`/`close`/`read`/`write`/`seek`)
  ships, and `fopen`/`fdopen` build an unbuffered `FILE` wrapper over a
  descriptor; `fread`/`fwrite`, the character and line functions, the seek/tell
  pair, `fgetpos`/`fsetpos`, the error/eof flags, `fileno` and the no-op
  buffering calls use it. `fprintf`/`vfprintf` write a real `FILE` through its
  descriptor; `dprintf`/`vdprintf` write a descriptor directly. `getline` and
  `getdelim` are defined. `remove`, `rename`, `tmpfile`, `freopen`, `tmpnam`,
  `perror` and the `scanf` family are not defined; `tmpfile`/`tmpnam`/`freopen`
  remain deferred because the host file API has no unlink, so `tmpfile` cannot
  honour delete-on-close.
- **Density/code-size history.** The plan's G2 goal is at most 2.5 bytes per
  static instruction on compiled C++. The last recorded corpus measurement was
  **2.57** at `-O1` (2.53 without branch-relaxation overhead, 2.47 at `-O0`),
  above the goal; an earlier measurement was 2.4286. The merged tree's CTest
  suite does not currently register the `density_benchmark` row; the corpus and
  `tools/kr216-bench` remain for measuring an image. Treat the target as a
  tracked code-size goal, not a guarantee: measure the image you ship with
  `kr216-bench --max-density 2.5` if density matters.

### 16.2 Host services and runtime surface

- **Guest arguments are not implemented.** The grammar accepts `--`, but the
  runner ignores the words and `crt0` passes `R2 = R3 = 0`; there is no
  `argc`/`argv` or `SYS 42/43` on this machine.
- **Guest file stdio uses the vm runner's filesystem.** Display stdio, the five
  file wrappers and the unbuffered `FILE`/`dprintf` layer ship. The file calls are
  installed by the `vm` runner; a `dbg` session does not install the host
  filesystem, so a guest that calls `SYS 35`–`39` under the debugger traps.
- **`SYS 3` (`time`) is not wired to the host clock** in a plain `vm` run: it
  returns `Machine::time_`, which the CLI leaves at 0. A host/debugger can set
  it. `SYS 4` (`debug_write`) appends to `Machine::debug_output()`, which the CLI
  does not print; use `SYS 1` for visible console bytes.
- **`printf` and `FILE` streams.** The supported conversions and flags are listed
  in §4.5 including `%f`/`%F`, `%e`/`%E`, `%g`/`%G`, `%a`/`%A`, `%o`, `%x`/`%X`,
  `%p`, `%n`, width, precision and the `h/hh/l/ll/z/j/t/L` modifiers; an unknown
  conversion is printed literally. A null `FILE*` (`stdin`/`stdout`/`stderr`)
  is the display/line-editor handle; a `FILE*` from `fopen`/`fdopen` is a file
  descriptor wrapper.
- **Shared headers over-declare the runtime.** `qsort`, `bsearch`,
  `strtol`/`strtoul`/`atoll`/`strtoll`/`strtoull`, `atoi`/`atol`/`strtod`, the
  `<math.h>` functions, `remove`/`rename`, `tmpfile`/`tmpnam`/`freopen`,
  `perror` and the `scanf` family are declared but not defined by the KR216
  runtime; referencing them fails at link. The string/memory helpers and the
  `exit`/`atexit`/`quick_exit`/`getline` family are now defined (see §4.5). The compiler
  headers and the runtime's six objects (with one selected printf source) are the
  contract.
- **No `__cxa_atexit` and no guard runtime.** Global destructors run from
  `.fini_array` and C `atexit`/`quick_exit` are implemented, but the runtime has
  no `__cxa_atexit`/`__cxa_guard_*` implementation; C++ runtime destructor
  registration and function-local static guards are not provided. The ABI
  appendix's wording about `atexit` and function-local static guards does not
  describe this runtime's shipped support.

### 16.3 Architecture and C++ limits

- **No 32/64-bit integer instructions.** `F2` is reserved; `long`/`long long`
  arithmetic beyond what the 16-bit ALU covers is compiled into calls to the
  runtime helpers (`__krc_udiv32`, `__krc_udiv64`, shifts, conversion helpers).
  The instruction set has `MUL`/`MULH` (signed high word), `DIV`/`DIVS` (quotient
  only) and `ADDC`/`SUBB`; there is no `MULHU`, remainder or 32/64-bit ALU.
- **No indexed addressing** (`[Rb+Ri]` is mode 7, reserved); shift and add.
- **No bit operations** (`BTST`/`BSET`/`BCLR`), no block-move instruction (the
  family `SYS 6` hypercall performs copy/move/fill), and no I/O-driven devices
  that raise an interrupt: the timer compare interrupt is the only source
  (§8.3). Timer `COMPARE`/`CONTROL` read as 0 and the free-running `COUNTER`
  remains readable.
- **No `MULHU` and no remainder instruction**; the ISA's deferred list names
  both, and neither is an instruction on this machine. There are no rotate
  instructions either; the KR32 shift set's `ROL`/`ROR` do not exist here.
- **FP limitations.** No `FMIN`/`FMAX`, no FP status/traps, no math library, and
  conversions are 16-bit in hardware; 32/64-bit conversions use runtime helpers.
  `FCMP` sets `V` for unordered and a bare ordered condition can treat NaN as
  ordered; test `V` first.
- **C++ limits.** Single inheritance, `dynamic_cast` down a single base chain,
  and catch by reference are supported; multiple inheritance, virtual bases,
  sibling `dynamic_cast`, RTTI across library boundaries, threads, atomics and
  TLS are deferred. `new`/`delete` are `malloc`/`free`; no `operator new` is
  shipped separately.
- **Stock-library limits** are in §4.4 and `stdlib.md`: no iostream, algorithm,
  map, `string_view`, `optional`/`variant`, `initializer_list`; `string::substr`
  and the other missing members; `vector` has no iterator typedefs, count/range
  constructors or argument-taking `emplace_back`; `at` throws on KR216.
- **No OS/BIOS loading, no boot group, no flat images, no guest arguments, no
  `--base`/`--flat`, no `--ram`, no keyboard/serial devices.** Those family
  options are named rejections (§2.4), not silent fallbacks. KR216 has no
  kernel/privilege split and deliberately declares no `section: "boot"` catalog
  group: the editor shows no Boot card and every project build is a single
  ordinary image. This is an owner-decided documented limitation (G-263(c)), not
  missing catalog data. `kros/` is a proposed release addition for OS images; the VM has
  no OS loader command.

### 16.4 Implementation deviations from the older documents

Verified against the current emulator; these are the places to know when
reading [../kr216-isa.md](../kr216-isa.md) or the ABI appendix:

| Area | ISA/ABI text | Current emulator |
| --- | --- | --- |
| `PUSH #mask` / `POP #mask` bit 13 | only bits 14 and 15 are forbidden; FP is a general register | the decoder rejects bits 13, 14 and 15 in every mask (`mask & 0xE000`), so `push #0x2000`/`pop #0x2000` trap; `push fp`/`pop fp` short forms work |
| Same-register post-increment | the base is read before the data register is written | `ld rN, [rN]+` writes the loaded word to `rN` and then adds the step to that loaded value; `lea rN, [rN]+` leaves the effective address plus 1. Use a different base register when the base update matters |
| `R11` reserved bits | bits 6–15 read as zero, writes ignored | a direct write (`ld r11,#...`, `pop`, `iret`) stores all 16 bits; condition tests read only `Z`, `N`, `C` and `V`; reserved bits can be read back |
| Reading `R14` as a register | `PC` is the current instruction's address | register reads yield the next instruction's address; PC-relative memory operands use the current instruction's address |
| Guest buffers for `SYS 1`/`2`/`4` and file `read`/`write` | §13: a failed call returns a negative value in `R2`; §13.1 names `-1`/`-4`/`-5` | a buffer outside `0x0100`–`0xFEFF` is `-14` (`0xFFF2`, `EFAULT`) in `R2`, with no side effect and no trap; zero length is valid at any address |
| `DIV`/`DIVS` length | Normal class is three bytes | they are two bytes (`0xD9`/`0xDA`, then `RRRR BBBB`) |
| Assembler coverage | the ISA's Appendix A presents its encodings as assembler input | the current krc assembler emits compact/Normal/Register/FP forms and `LEA` generic/F1 forms, but not `set<cond>`, `clr`, generic `mov Rd,#imm16`, absolute `LDBU`/`LDBS`/`STB`, memory-target `jmp`/`call`, or non-`LEA` generic `F0` forms; those are decode-only (§13.1). `bal` is the assembler spelling for `CALL rel9` |
| `BRK` saved PC | saved PC is the faulting instruction | matches: `BRK` saves its own address; add 1 in the handler to resume after it |
| `--break` stop status | a breakpoint is not a budget stop | the step loop's break maps through the budget path: status **124**; with an explicit `--max-steps` the budget message also prints, with the default unlimited budget it does not. Output and registers are correct |
| `--display` values | some older docs mention `headless` and `--display=null` | the surface accepts only `auto`, `window`, `null`, as separate words; `headless` and the `=` form are usage errors |
| `crt0` startup | ABI appendix says `crt0` sets SP, zeroes `.bss`, passes `argc`/`argv` | `crt0` does none of those: the loader zeroes `.bss`, reset sets `SP = 0xFEF0`, and `main` is called with `R2 = R3 = 0`; `.init_array`/`.fini_array` are walked |
| Heap | ABI appendix says first-fit free list and `sbrk` guard | `malloc` is the shared family heap: four-byte headers, 2-byte alignment, address-ordered first-fit free list with splitting and coalescing, top absorption and an O(n) `free`; `_heapwalk` reports free-list and top bytes; `free(NULL)` is safe, `calloc`/`realloc` are provided; no `sbrk`; the limit is `__heap_end = 0xE000` |
| `enter`/`leave` masks | bits 13–15 must be zero | matches (`mask_is_legal` rejects 13–15) |
| `PUSH`/`POP` short forms | `R14`/`R15` illegal | matches (`0x0E`, `0x0F`, `0x1E`, `0x1F` trap) |

The `--symbols` listing and KDBG records are separate mechanisms: `--symbols`
reads only `function` lines, while the debugger reads the full `.kdbg` payload.
`--dump disassembly`/`dis` show the emulator's decoding; `.byte` marks a reserved
encoding rather than a guessed mnemonic.

The KR216 default image base is **`0x200`** on every current path (`krld`, `krc
image`, `size`, and the krc/krld user guide). The Q2/H-08 review decision of
2026-12-27 kept that effective default; the `0x100` value in the imported
`krc-user-manual.md` was corrected to `0x200`, so the former discrepancy row was
removed.

---

*This reference is maintained with the VM and its tests. Where it and the frozen
ISA or ABI documents disagree, the difference is recorded in §16; where the
instruction set itself is in question, [../kr216-isa.md](../kr216-isa.md) is the
owner.*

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

## Printf subset update (2026-12-17)

KR216 `printf`/`snprintf`/`sprintf` now accept the non-`l`/`ll` length modifiers
`h`, `hh`, `z`, `j`, `t` and `L` (including `%hhd/%hhu/%hhx/%hho`, `%Lf` and the
matching `%n` target widths), and the runtime provides `fprintf`, `vfprintf` and
`vprintf` over the display console with `stdout`/`stderr` stubs. At that
revision `%e/%E/%g/%G/%a/%A` were still unsupported: measured safe versions
exceeded the 64 KiB image budget (startrek at 0xE0BE for `%e/%E` and 0xE866 for
`%g/%G`) and echoed literally; `dprintf`/`vdprintf` and open `FILE` streams were
also absent. The 2026-12-23 update below adds all of them.
`snprintf` returns the would-be length, truncates and terminates;
`sprintf` is unbounded by C contract. KR32/KR232 now count converted fields in
the `printf` return value and match KR216's integer sign/zero/alternate forms
(G-251/G-252).

## Printf/stdio update (2026-12-23)

KR216 `printf`/`snprintf`/`sprintf` now support `%e/%E/%g/%G` and `%a/%A` as
well as the integer, string, `%f/%F`, `%n` and `%p` forms listed in §4.5.
`%e/%E` and `%g/%G` normalize a finite double to `[1, 10)`, round the mantissa
with the exact fixed-point digit engine and spell scientific or fixed notation;
`%g/%G` trim trailing fraction zeros unless `#` and choose scientific style
outside `[-4, precision)`. `%a/%A` print the exact 13 fraction nibbles by
default, round an explicit precision half-to-even, and support `#`, width,
zero/left padding, subnormals and `inf`/`nan`. Precision is capped at 15 for
`%f/%e/%E/%g/%G` and at 20 for an explicit `%a/%A` precision; an unknown
conversion still prints its whole specifier.

The float and integer paths were split into small helpers for code size:
decimal normalization, multiply/scale/round, digit extraction, field padding,
sign selection, format-spec parsing and the integer collector. Repeated padding
and character loops across the formatter now share `emit_repeat`/`emit_chars`/
`emit_reverse`. Startrek's KR216 image ends at `__heap_start = 0xDFAE`, 82
bytes below the `0xE000` heap limit (the integer-path refactor first moved it
from `0xDD9A` to `0xD0FA`; the completed float implementation plus the helper
splits finish at `0xDFAE`). The updated runtime fixtures are
`krc/tests/fixtures/c/kr216_runtime_strings_printf.c` (all six
`%e/%E/%g/%G/%a/%A` forms, precision, flags, width, alternate/trim, subnormal
and special values, with a 48-row display grid so the full transcript remains
visible) and `krc/tests/fixtures/c/float_ebg_negative_zero.c` (also run on KR216;
its `-0.000000e+00`/`-0` transcript matches).

The integer conversion paths in `format_output` share one signed/unsigned
vararg taker and the 64-bit collector instead of duplicating the three length
branches per conversion; signed magnitude selection uses the sign bit of the
collected 64-bit high word rather than a 64-bit less-than comparison (the latter
misread zero after a negative argument under the current codegen and produced
`-0`).

`dprintf`/`vdprintf` format through the shared engine and write the bytes to a
host descriptor. `fopen`/`fdopen` return unbuffered `FILE` wrappers over
descriptors; `fread`/`fwrite`, `fseek`/`ftell`, `fgets`/`fputs`, the character
functions, `ungetc`, the EOF/error flags, `fgetpos`/`fsetpos`, `fileno` and
no-op buffering calls are defined. `fprintf`/`vfprintf` write the display for
the null `stdout`/`stderr` handles and write a real `FILE`'s descriptor
otherwise. `getline` and `getdelim` are defined. `remove`, `rename`, `tmpfile`,
`freopen`, `tmpnam`, `perror` and the `scanf` family remain undefined
(`tmpfile`/`tmpnam`/`freopen` are deferred: the host file API has no unlink, so
`tmpfile` cannot honour delete-on-close).
