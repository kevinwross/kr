# KR232 Programmer's Reference

This document is the single entry point for running KR232 programs: how an image
is built and loaded, the machine a program sees, the ABI the compiler and C++
runtime use, and a reference for every instruction the emulator implements.

**ISA revision:** 1 (`kr232 --version` reports `ISA 1`). The encodings in §13 are
the ones the emulator decodes and [kr232-isa.md](../kr232-isa.md) specifies; the
frozen document is authoritative where the two differ, and §16 records the
differences verified against the built executable.

**Tool version:** `kr232 0.1.0 (ISA 1, container 1, host ABI 1, debug 1)`.

**Toolchain and release:** the guest toolchain is `krc`/`krld` 0.2.0, built from
the same merged tree; the release archive is `kr-0.2.0-<platform>.zip` and its
VMs print the `krvm surface 2 (schema 2)` tuple. `container 1` is the K232
container format version; the current container header's ABI version is **3**
(§8.4). `host ABI 1` is the host-service surface; `debug 1` is the debug
payload's contract. Current images carry KDBG major 1, minor 1.

Related documents, each the owner of its subject:

| Subject | Owner |
| --- | --- |
| Instruction encodings, flags, traps, memory map, `SYS` | [kr232-isa.md](../kr232-isa.md) (`vm/kr232/kr232-isa.md`) |
| Device registers, display, framebuffer, keyboard, terminal, graphics, blitter, block device | [kr232-devices.md](../kr232-devices.md) (`vm/kr232/kr232-devices.md`) |
| Guest ABI: data model, registers, calling convention, frames, aggregates, vtables, exceptions | [abi-kr232.md](../../../krc/docs/abi-kr232.md) (`krc/docs/abi-kr232.md`) |
| Compiler, assembler, linker, sysroot and runtime recipes | [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) (current); [krc-user-manual.md](../../../krc/docs/krc-user-manual.md) is the imported pre-merge manual; [object.md](../../../krc/docs/object.md), [symbols.md](../../../krc/docs/symbols.md) |
| Common display ABI (v6) and family memory hypercall | [display-abi.md](../../../krcm/docs/display-abi.md), [memory-abi.md](../../../krcm/docs/memory-abi.md) |
| CLI surface 2: grammar, option table, exit policy | [cli-contract.md](../../../cli-contract.md) |
| In-VM debugger command, window, DAP endpoint | [KRDbgUserGuide.md](../../../debugger/docs/KRDbgUserGuide.md) (current guide), [dbg-command.md](../../../docs/dbg-command.md) (design), [dap.md](../../../debugger/docs/dap.md) |
| Migration plan, gap register, release layout trial | [migration.md](../../../migration.md), [gaps.md](../../../gaps.md), the release tree's `examples/README.md`, `runtime/README.md`, `kros/README.md` and `docs/release-layout-trial.md` |
| KR232 implementation log and milestone plan (history) | [kr232-impl.md](../kr232-impl.md), [kr232-plan.md](../kr232-plan.md) |

Paths are relative to this file in the repository (`vm/kr232/docs/`). The
release tree ships the release documents — the root `README.md`, `migration.md`,
`cli-contract.md` and `gaps.md`, `docs/dbg-command.md`, and the five guides and
references, including this one — in its `docs/` directory; the archive installs
the same set under `share/doc/kr/`. That install is flat and is normalized at
install time: a link between installed documents names the target's installed
basename, and a link into `vm/`, `krc/docs/`, `krcm/docs/` or `debugger/docs/`
becomes a `(source tree: \`path\`)` reference. The installed copies are LF on
every host; the source-tree links here stay resolves-in-tree links.
`krc/docs/` and `debugger/docs/` were imported with
their components: `krc/docs/KrcKrldUserGuide.md` and
`debugger/docs/KRDbgUserGuide.md` are current, `debugger/docs/dap.md` owns the
DAP endpoint, and the rest is history. Where imported history disagrees with the
root documents or the current guides, the root documents win.

## Contents

1. [The toolchain](#1-the-toolchain)
2. [Running a program](#2-running-a-program)
3. [Assembly, linking and runtime](#3-assembly-linking-and-runtime)
4. [C and C++](#4-c-and-c)
5. [Architecture](#5-architecture)
6. [Flags and condition codes](#6-flags-and-condition-codes)
7. [Traps, kernel mode and protection](#7-traps-kernel-mode-and-protection)
8. [Memory map and image layout](#8-memory-map-and-image-layout)
9. [Calling convention and ABI](#9-calling-convention-and-abi)
10. [Host services, console and display](#10-host-services-console-and-display)
11. [Debugging and KDBG](#11-debugging-and-kdbg)
12. [Programming examples](#12-programming-examples)
13. [Instruction reference](#13-instruction-reference)
14. [Source, kernel, BIOS and build layout](#14-source-kernel-bios-and-build-layout)
15. [Known limitations and gaps](#15-known-limitations-and-gaps)
16. [Implementation notes](#16-implementation-notes)

---

## 1. The toolchain

KR232 ships as one executable, `kr232.exe` on Windows and `kr232` on Linux. It
contains the emulator, the disassembler, the section-table command, the debugger
window, the DAP server and the host filesystem. It does not compile, assemble or
link. Guest C and C++ is compiled by `krc`, assembled and linked by `krld` (or
`krc image`, which calls the same linker), and the resulting `.kr232` image is
what `kr232` loads. The runtime objects are not linked implicitly: a link line
names the startup and the library it needs (§3.2).

The debugger is linked into the VM executable: `kr232 dbg <image>` runs the krdbg
surface in process, and `kr232 dbg --load <source>` builds the source with the
`krc`/`krld` beside it. There is no separate `kr232-dis` executable, no `shell`
command and no `os`/BIOS command. `dis` and `size` are commands of `kr232`.

### 1.1 Building the tree

The presets are the supported build commands. They configure the whole merged
tree, including the compiler, the shared host layer, the debugger and all three
VMs. Guest images used by the tests are built from source by the in-tree `krc`;
no test invokes a compiler from another checkout.

```powershell
# Developer PowerShell for VS 18; CMake and ctest are not on a plain PATH.
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

```sh
# WSL / Linux, from the ext4 mirror
cmake --preset linux-gcc-debug && cmake --build --preset linux-gcc-debug && ctest --preset linux-gcc-debug
```

`windows-msvc-release`, `linux-gcc-release`, `linux-clang-debug` and
`linux-sanitize` are the other family presets. `scripts/gate-windows.ps1`,
`scripts/gate-linux.sh` and `scripts/gate-x64.ps1` are the gate entry points;
`scripts/release.ps1` / `release.sh` build the deterministic release archive, and
`scripts/verify-release.ps1` / `.sh` build it twice, compare the archives and
unpack and run one.

Each build fills a canonical collection through the root `kr_bin` target:

| Configuration | Collection | Contents |
| --- | --- | --- |
| Release | `<repo>/bin` | `krc`, `krld`, `kr32`, `kr216`, `kr232`, `share/krc/sysroot`, `.revision` |
| Debug | `<repo>/bin/debug` | the same five executables and sysroot, Debug |
| Build tree | `build/<preset>/vm/kr232/` | the component binary (`Debug/kr232.exe` on Windows, `kr232` on Linux), libraries and fixtures |

The collection is a working toolchain root: `bin/kr232.exe dbg --load
<source>` compiles with the `krc`/`krld` beside it and the sysroot under
`bin/share/krc/sysroot`. The `.revision` stamp records the git revision,
configuration, versions and artifact hashes. `KR_BIN_COLLECT=OFF` builds a
temporary configuration without overwriting `bin/` or `bin/debug/`.

Component options that matter to a reader:

| Option | Effect |
| --- | --- |
| `KR232_WITH_PRESENTER` (default `ON`) | Link the shared presenter and build the host display. With it off, `kr232` builds but a guest run reports that the build has no display. |
| `KR_WITH_DEBUGGER` (default `ON`) | Link the embedded debugger and its adapter into the VM. With it off, `dbg` reports that the build has no debugger. |
| `KR232_BUILD_KERNEL` (default `ON`) | Build the guest kernel and the test fixtures with `krc`. With it off, the fixture target and the kernel/package rows are not registered; the unit rows remain, and the CLI rows that read fixture images need those images supplied from elsewhere. |
| `KR232_WARNINGS_AS_ERRORS` (default `ON`) | Treat host warnings as errors (`/W4 /WX` on MSVC, `-Wall -Wextra -Wpedantic -Werror` on GCC/Clang). |

On Linux the VM executables link the SDL2 window layer, so a release archive
needs the host SDL2 runtime (`libSDL2-2.0.so.0`); the Windows executables use the
Win32 window layer. The guest toolchain is compiled with the same presets; the
runtime sources under `krc/targets/kr232/runtime` are compiled by `krc`, never by
the host compiler.

### 1.2 Release layout

The release archive (`kr-<version>-<platform>.zip`, version 0.2.0 at this
revision) installs:

| Path | Contents |
| --- | --- |
| `bin/` | `krc`, `krld`, `kr32`, `kr216`, `kr232`; the VMs include the debugger |
| `include/`, `lib/` | host SDK headers and CMake packages (`krcm`, `krc`) for consumers |
| `share/krc/sysroot/` | guest headers and staged runtime objects (`kr232/lib/`, `debug-runtime/`, `far/`) |
| `share/doc/kr/` | installed contracts and guides: licence, notices, README, migration plan, CLI contract, gap register, the debug command design, and the five guides and references (including this document); the release tree stages the same set under `docs/` |
| `share/krcm/presenter/fonts/` | the presenter's embedded text font and its licence |
| `LICENSE`, `THIRD_PARTY_NOTICES.md` (and `VERSION` in the release-layout trial) | the release notices and identity |

The release-layout trial stages three further source trees beside those, and the
release tree is expected to carry them:

| Path | Contents | Status |
| --- | --- | --- |
| `examples/` | portable sources at the top, target directories and `pending/`, with build outputs under `examples/build/<target>/` | staged by the release-layout trial; not produced by `scripts/release.ps1` |
| `runtime/<target>/` | guest runtime sources; `runtime/build.ps1` rebuilds the prebuilt objects in the sysroot | staged by the trial; the trial's `runtime/README.md` owns it |
| `kros/<target>/` | kernel/BIOS sources and `images/`; `kros/kr232/` holds the minimal test kernel and `images/kernel.kr232` | staged by the trial; there is no full KR232 OS or BIOS |

`examples/`, `runtime/` and `kros/` are sourced from the repository's `krc/` and
`vm/` trees by the staging scripts. The canonical repository keeps runtime
sources at `krc/targets/kr232/runtime`, guest headers at
`krc/sysroot/kr232/include`, the kernel at
`vm/kr232/targets/kr232/kernel/kernel.s`, and KR232 examples at
`vm/kr232/examples/` and `krc/examples/`. The repository paths are used for the
build recipes in this document; the release-tree equivalents are `bin/`,
`share/krc/sysroot/`, `runtime/kr232/` and `examples/`.

### 1.3 Command summary

| Command | Purpose |
| --- | --- |
| `vm <image>` | load and execute a `.kr232` container or a flat image |
| `dis <image>` | disassemble an image without executing it |
| `size <image>` | print the container header and section table, or the flat image size |
| `dbg [<image>]` | run the debugger on an image, or build and debug `--load <source>` |
| `help [<command>]`, `--help` | print help; `help <command>` narrows it to that command |
| `--version` | print the surface and version tuples |
| `--dump-schema` | print the family schema document (schema version 2) |

Exit codes follow one policy: the guest's status verbatim for a normal exit,
`124` when `--max-steps` is exhausted, `125` for a usage or host error (including
an unreadable image, symbols, screenshot or failed load), and `126` for a trap
that stops the machine. A `dbg` session exits `0` when its window closes or
`--frames` is reached and `125` for a failed load or build; the guest's status is
not the debug session's status. Driver and host diagnostics are one line
prefixed `kr232: ` on stderr; the embedded debugger's own log lines use `krdbg: `
or `krdbg: settings: `. The guest status is returned as the process status in
full; a host operating system that narrows a process status to eight bits
(POSIX) narrows it at the process boundary.

### 1.4 How a guest image is built

```text
source.c ──krc -c──> source.<target>.kro ──krld──> program.kr232
source.c ──krc -S──> source.<target>.s ──krld──> program.kr232
source.s ────────────────────────────────krld──> program.kr232
```

`krld` accepts `.kro` objects, `.s` assembly and archives; `krc image` performs
the same link from the same linker with target-aware defaults. The entry symbol
is `_start` and the default link base for KR232 is `0x00000200` (the kernel image
sits above the reset word and vectors at `0x0100`). A user image is linked at
`0x08000000`.

```powershell
# Repository paths; in a release tree use share\krc\sysroot and runtime\kr232.
$root = (Get-Location).Path
$krc  = "$root\bin\krc.exe"
$krld = "$root\bin\krld.exe"
$vm   = "$root\bin\kr232.exe"
$sys  = "$root\bin\share\krc\sysroot"
$rt   = "$root\krc\targets\kr232\runtime"
```

The sysroot is the installed `share/krc/sysroot` (or `bin/share/krc/sysroot` in a
canonical collection). `krc` searches `<sysroot>/include` and
`<sysroot>/kr232/include`; the `--sysroot` option selects the tree explicitly,
and an installed `krc` falls back to `<exe>/../share/krc/sysroot` when its
build-time path is absent. `--source-root <dir>` records debug source paths
relative to a root (use the repository root or the release root) so the debugger
can resolve them later.

No runtime is linked implicitly by `krc -c` or `krc image`. §3.2 lists the
runtime tiers and the objects each link line names; §12 gives complete verified
commands for a kernel-mode console program, the full C library, a user-mode
program, a framebuffer drawing and a throwing C++ program.

---

## 2. Running a program

### 2.1 Invoking `kr232`

```powershell
$KR232 = ".\bin\kr232.exe"     # or .\bin\debug\kr232.exe in a Debug collection
& $KR232 --version
& $KR232 vm build\windows-msvc-debug\vm\kr232\fixtures\display-stdio.kr232 `
          --display-input Z --display null --dump display
& $KR232 dis build\windows-msvc-debug\vm\kr232\fixtures\user-exit42.kr232
& $KR232 size build\windows-msvc-debug\vm\kr232\fixtures\user-exit42.kr232
```

The `build\windows-msvc-debug\...` fixtures exist after a Windows Debug build;
the recipes in §12 build their own images. The `display-stdio` example is a
kernel-mode C program whose `main` reads two bytes of display input and prints
`first=Z second=eof` (the scripted source closes after `Z`).

The grammar is `<vm> <command> [<image>] [options] [-- guest args]`. Options may
appear in any order after the command; `--` ends option parsing. Values are a
separate argv word: `--display null`, `--max-steps 1000`, `--base 0x08000000`.
The `--name=value` spelling is not accepted and is reported as an unknown option.
`--help` prints the full option table; `help vm` prints the command-specific
page. `--version` prints:

```text
krvm surface 2 (schema 2)
kr232 0.1.0 (ISA 1, container 1, host ABI 1, debug 1)
```

`--` words are parsed as guest arguments by the family grammar but KR232 has no
argument block: the runner does not pass them to the guest and there is no
`argc`/`argv` startup ABI. Declare `int main(void)`; `--arg` does not exist.

### 2.2 Loading an image

The bytes decide how an image is loaded, not the file extension:

- A file beginning with the container magic `K232` is a `.kr232` executable. It
  is validated, its allocated sections are loaded at their linked addresses,
  `PC` is set to the header entry, and a kernel image's entry is also written to
  the reset word at `0x0100` (§8.4). A user image (image base `0x08000000`) is
  entered in user mode only through `--user`; passed as the primary image it
  loads at `0x08000000` and runs in kernel mode (`K = 1`), which is not a user
  run.
- Anything else is a flat image: the whole file is copied to `--base`
  (default `0`) and executed from there. A flat image at base `0` must contain
  the reset word at `0x0100`; the entry is read from it. A flat image at any
  other base starts at that base.
- `--flat` forces the flat loader even when the file begins with `K232`. For a
  container, `--base` is ignored and the container's own base and entry apply.
- `--user <path>` loads a second image at `0x08000000` after the primary image.
  Its entry is passed to the kernel in `R2`; the kernel runs first and enters the
  program itself. The user image must be based at `0x08000000`: a container must
  carry that image base, and a flat user image is loaded at `0x08000000`. A user
  image whose entry is below user RAM is refused with a message naming
  `--base=0x08000000`.
- A `.s`, `.c` or `.asm` file passed to `vm` is loaded as bytes, not assembled or
  compiled. Build it first.

The loader validates the whole container before writing a byte: magic, container
version `1`, kind `2` (executable), header size `64`, target id `5`, ABI version
`3`, file size, CRC32 when non-zero, image base (`0` or `0x08000000`), entry inside
the image's half of the map, the section table and every section's address,
payload and bounds. A failure is a host error (exit `125`) with one `kr232: `
line. A flat image that does not fit in the 256 MiB RAM is refused whole; a flat
image at base `0` with no readable word at `0x0100` is refused with `no reset word
at 0x0100`.

`dis` and `size` read the same file:

| Command | Container | Flat image |
| --- | --- | --- |
| `dis` | prints `; section 0x<addr>, <n> bytes` and disassembles each executable section (flag `0x4`) | treats the file as a kernel image: reads the reset word at `0x0100` as the start address and disassembles from there to the end |
| `size` | prints `container: entry=0x... base=0x... sections=N` then one line per section (name, address, size, alignment, type, flags) | prints `flat image: <n> bytes (no section table)` |

`dis` prints undecodable bytes as `.byte 0xNN` and keeps going; it never invents
a mnemonic. `--dump disassembly` on `vm` prints the family listing shape from
`--base` over the whole file and stops before loading or executing. `dis` and
`size` return `0` on success and `125` on an unreadable or malformed file.

### 2.3 Startup state

Reset establishes the following. The loader then sets `PC`; with `--user` it
also leaves the user entry in `R2`.

| Item | Value |
| --- | --- |
| `PC` | container header entry; for a flat image at base `0`, the word at `0x0100`; for any other base, that base |
| `SP` | `0x08000000`, the top of kernel RAM; the stack grows down |
| `FP` (`R13`) | `0` |
| `FLAGS` (`R11`) | `0x00000040`: `K = 1`, `I = 0`; `Z N C V T` clear |
| `R0`, `R1` | read as constants `0` and `1`; writes are discarded |
| `R2`–`R10`, `R12` | zero at startup in the current emulator (the ISA leaves them undefined) |
| `F0`–`F3` | `0.0` at startup in the current emulator (the ISA leaves them undefined) |
| `[0x00000140]` | `0`: no hardware trap frame |
| Devices | their documented reset state (§10 and `kr232-devices.md` §12) |
| Filesystem | no open descriptors; descriptors start at `3`; current directory is the sandbox root |

The ISA leaves `R2`–`R10`, `R12` and `F0`–`F3` undefined at reset. The current
emulator zeroes them; do not rely on that for code that must also run on a
different implementation.

With `--user <path>`, after the primary image is loaded at its own entry, the
user image is loaded at `0x08000000` and `R2` is set to its entry. The primary
image's `PC` is restored, so the kernel starts at its entry and reads the user
entry from `R2`. The sample kernel builds an `IRET` frame with `PC = R2`, `SP =
0x0FFFFFF0`, user flags `0` (`K = 0`) and `R12 = 0`, links it through `[0x140]`,
and `IRET`s into user mode. `--user` does not load a kernel; a user image run
without its kernel reaches no handler for `SYSCALL` and stops with a trap.

There is no kernel-mode `#GP`/`#PF` pair on this machine: the trap set is
breakpoint, illegal instruction, illegal operand, address error, protection and
system call (§7). The stack is not page-protected and a misaligned `SP` is not a
trap; the ABI's alignment rules are requirements on generated code, not hardware
checks.

### 2.4 Output, reports and streams

**Current common stdio contract (ADR 0091).** `stdin`, `stdout` and `stderr` are
real `FILE` objects with descriptors 0/1/2; `printf` is `fprintf(stdout)`, and
`puts`, `putchar`, `putc(stdout)`, `fputs` and `fwrite(stdout)` use the same
stdout stream. Default stdout and stderr both write the host DISPLAY terminal as
separate streams; a normal `vm` run mirrors display-bound stdout to host stdout
and stderr to host stderr. Guest `freopen` redirection suppresses the display
copy and its mirror. `dbg`, DAP and HTTP never host-mirror guest stdio, and
direct `display_put*` calls never use stdout/stderr. The transcript/report
switches below still control how the run describes the screen.

The host DISPLAY terminal is the default destination of guest stdout and stderr.
The transcript/report switches below still control how the run describes that
screen:

- `--dump display` prints the terminal grid as `transcript:` after the stop, and
  the debug serial page as `console:` first when it has output.
- `--console` refills display input from stdin lines and moves the stop report
  and display summary to stderr. It no longer switches on stdout/stderr host
  mirroring: display-bound stdout and stderr are mirrored by every normal `vm`
  run.
- `--screenshot <path>` writes the presented image as a P6 PPM; with no
  `--display` the run stays headless.

A kernel-mode program using the minimal console package produces:

```text
halted status 0 after 340 steps
transcript:
Hello, KR232!



display: text 800x630 hash 183592051d0532a3
```

The lines are:

| Line | Stream | Meaning |
| --- | --- | --- |
| `halted status N after M steps` | report stream | `SYS 0` or `HALT` stopped the core; `N` is the full status word |
| `stopped after M steps` | report stream | `--max-steps` was exhausted without a stop; exit `124` |
| `display closed after M steps` | report stream | the window was closed; exit `0` |
| `trap N (name) ...` | stderr | a trap had no handler; the report continues with `pc`, `fp`, `sp`, registers, stack and optional trace |
| `frame <16 hex>` | stdout | `--dump frame-hash`: FNV-1a 64 of the committed frame |
| `transcript:` / `console:` | stdout | `--dump display` |
| `display: <source> <W>x<H> hash <16 hex>` | report stream | the presented image: `text` or `framebuffer`, its size and the presenter's deterministic hash |
| `stats: instructions=... cycles=... traps=... steps=...` | stdout | `--stats`; the driver prints this after the stop report |

The report stream is stdout unless `--console` is set, when it is stderr.
Diagnostics are always stderr. `--dump frame-hash` is printed on the loop-exit
paths (halt, budget, display close); a trap or breakpoint stop does not print it.
`--dump display` is printed on the halt, budget, display-close and trap paths;
a breakpoint stop prints only the break dump and the display summary. The
display summary is printed on every stop path that presented an image.

`--stats` on KR232 fills `steps`; `instructions`, `cycles` and `traps` are
reported as `0`. The machine's own cycle counter is observable through
`RDCYCLE` and the system page. `--trace` does not print a line per instruction:
it keeps the last 40 decoded instructions and prints them as `trace:` only in a
trap report. `--symbols <path>` takes the text listing `krc --dump-symbols
<image>` writes; it labels the trap `pc` and stack frames and, when the frame
chain is unusable, names candidate return addresses. An unreadable symbols file
is a host error (exit `125`).

`--dump frame-hash` hashes `width * 4` bytes of each row of the committed
framebuffer (so the stride padding is skipped) with FNV-1a; before any `FLIP` it
prints the offset basis `cbf29ce484222325`. The `display:` summary hash is the
presenter's hash of the image actually presented (text grid or framebuffer), not
the guest frame hash; the two differ for a text run and for a committed frame
rendered through the presenter.

A trap report from a flat image with `--symbols` and `--trace`:

```text
trap 4 (address error) at 0x00000000 while reading 4 bytes
  pc 0x00000104  _start
  fp=0x00000000 sp=0x08000000 r6=0x00000000 r7=0x00000000 r8=0x00000000
  stack:
    #0 0x00000104  _start
    scan from sp=0x08000000:
      (no candidate return addresses)
trace:
  0x00000104 ld r6, [r0]
display: text 800x630 hash 58373d6176844acd
```

The `sp=` value is the interrupted stack pointer read from the trap frame's
fifth word. The report names the access (`fetching an instruction`, or
`reading`/`writing` and the width) when the machine recorded a memory fault; a
`SYSCALL` with no handler has no fault address and prints the zero handler as
`pc 0x00000000`: its first line reads `trap 9 (system call) with no kernel
handler`. The debugger reports the same stop as `fault: SYSCALL with no kernel
handler (vector 9)` and leaves PC at the zero handler word. Stack frames are the `[FP]`/`[FP+4]` chain, bounded to 16
frames, aligned, in RAM and strictly rising; a broken chain prints
`(unwindable at 0x...)` or the raw frame words.

### 2.5 `vm` options

Every family option is accepted; each cell is implemented, a numbered gap, or
structurally not applicable, which the parser reports with a named line and exit
`125` (for example `kr232: '--ram' is not applicable; kr232 memory is fixed by
its image`).

| Option | Default | Meaning |
| --- | --- | --- |
| `--base <addr>` | `0` | load address for a flat image; `0` reads the entry from `0x0100`; ignored for a container |
| `--flat` | off | force the raw loader even if the file begins with `K232` |
| `--user <path>` | none | preload a user image at `0x08000000` and pass its entry in `R2` |
| `--max-steps <n>` | `0` | instruction budget; `0` runs until the machine stops |
| `--trace` | off | keep the last 40 instructions and print them on a trap |
| `--stats` | off | print the driver's `stats:` line after the stop |
| `--symbols <path>` | none | text symbol listing from `krc --dump-symbols` for trap labels |
| `--break <addr>`, `--break-max <n>` | none, `1` | dump registers and stack when `PC` reaches the address, then stop after `n` hits |
| `--watch <addr>` | none | print each change to the word at the address |
| `--watch-page <addr>` | none | print every changed word in the 4 KiB page containing the address |
| `--watch-fp` | off | print each change to `R13` |
| `--console` | off | stdin lines feed the display input; terminal output is echoed to stdout; the report moves to stderr |
| `--console-input <text>` / `--console-inputfile <path>` | none | bytes queued on the debug serial console page (page 2) before the first step |
| `--display-input <text>` / `--display-inputfile <path>` | none | text queued on the DISPLAY line editor/key input before the first step |
| `--keyboard-input <text>` / `--keyboard-inputfile <path>` | none | ASCII text turned into keyboard events on page 6 |
| `--display auto\|window\|null` | `window` | presenter backend; `--display null` is headless, `auto` uses the platform backend |
| `--display-source auto\|framebuffer\|text` | `auto` | presented content: committed frame, terminal grid, or frame once committed and text before |
| `--display-font-scale <percent>` | `130` | 50–200; scales the text grid only (10×21 cells at 130); a committed frame is never scaled |
| `--screenshot <path>` | none | write the presented image as P6 PPM at the stop; implies headless when `--display` is not given |
| `--dump display`, `--dump frame-hash`, `--dump disassembly` | none | repeatable observation switches (§2.4) |
| `--fs-root <path>` | `.` | sandbox root for guest file paths |
| `--fs-quota <size>` | `1M` | cap on bytes written through the sandbox; `0` is unlimited |
| `--fs-read-only` | off | refuse every guest write, truncate, unlink and rename |
| `--ram`, `--trace-tail`, `--trace-leave`, `--trace-sp`, `--trace-fault`, `--serial-input`, `--serial-inputfile`, `--fs-disable` | — | not applicable on KR232; each is reported by name |

`--display window` is a host error when the presenter package has no window
backend; use `--display null` in that build. `--display null` still runs the
null presenter, so `--screenshot` and the display summary work. `--screenshot`
before any image is presented (for example `--display-source framebuffer` with
no `FLIP`) is a host error with exit `125`.

`--display-input` is queued before the first step. With a window open the input
source stays open for keys and text from the window; headless, the scripted text
is the whole source and it closes after the queue drains, so a read past it
returns end of input. `--console` instead keeps the display source open and
refills a line from stdin when the guest asks; end of stdin closes it. A
`--console-input` byte is a raw byte on page 2 and is not display input.

### 2.6 `dis` and `size`

`dis <image>` disassembles without executing; on a container only executable
sections are listed, on a flat image the reset word names the start. `size
<image>` prints the container header and section table. Neither command applies
`--base`/`--flat` (the format is detected from the magic) and neither runs the
machine. `--dump disassembly` is the `vm` observation switch: it prints the
family listing from `--base` over the whole file and returns `0` before loading,
so it does not open a window or produce a display summary.

### 2.7 Kernel and user images

A kernel-mode image runs without the guest kernel, with `K = 1`; it uses `SYS`
and device registers directly. A user-mode image runs under a guest kernel,
with `K = 0`; it uses `SYSCALL` and the kernel's syscall table. The sample kernel
in `targets/kr232/kernel/kernel.s` (built as `kernel.kr232`) is a test kernel,
not an operating system: it installs vector 9, enters the user image named by
`--user`, and forwards a fixed set of calls (§7.6, §10.9).

```powershell
# kernel + user image; the user image was linked with --base=0x08000000
& $KR232 vm build\windows-msvc-debug\vm\kr232\fixtures\kernel.kr232 `
          --user build\windows-msvc-debug\vm\kr232\fixtures\user-exit42.kr232 `
          --display null --max-steps 200000
```

The pair halts with the user program's `SYS 0` status (`42` in this example) and
prints `halted status 42 after ... steps`. The kernel starts at its own entry,
not at the user entry; `--user` keeps the primary image's `PC` and sets `R2` to
the user entry. `--user` does not imply `--flat` or a particular base for the
primary image.

### 2.8 Presentation

The default `--display` is `window`: the run opens a platform window, presents
whatever the guest committed or wrote to the terminal, and stops when the window
is closed (`display closed after N steps`, exit `0`). Before any `FLIP`,
`--display-source auto` presents the terminal grid; after a successful `FLIP` it
presents the committed framebuffer. `--display-source text` always presents the
grid; `--display-source framebuffer` presents only a committed frame and has
nothing to show before the first flip.

The text grid is composed from the presenter's 10×20 atlas at 100% (8×16 cells)
or the default 130% (10×21 cells); a committed framebuffer is presented at its
own size and is never scaled. `--display-font-scale` outside 50–200 is a named
usage error. A text window resizes in whole cells; a guest-locked grid
(`display_set_grid(rows, cols, 1)`) refuses a user resize and snaps back to the
locked natural size. The null backend performs the same policy, so the rows can
assert it headlessly.

`--screenshot <path>` writes the presented image as binary P6 PPM at the stop.
The PPM header carries the presented width and height; a text presentation at
the default 130% for the 80×30 grid is 800×630. The display summary names the
presented source, dimensions and presenter hash.

### 2.9 Stop and exit behaviour

| Condition | Report | Process status |
| --- | --- | --- |
| guest `SYS 0` | `halted status N after M steps` | `N`, the full 32-bit word |
| `HALT` instruction, or page 10 `HALT` | `halted status 0 after M steps` | `0` |
| `--max-steps` reached | `stopped after M steps` | `124` |
| trap with no handler (vector table word is zero) | `trap N (name) ...` on stderr | `126` |
| window closed | `display closed after M steps` | `0` |
| `--break` hit limit | break dump, no `halted` line | `0` |
| `--dump disassembly` | listing only | `0` |
| unreadable image/symbols, failed load, bad option, out-of-range font scale, failed screenshot | one `kr232: ` line on stderr | `125` |
| `dbg`: window closed / `--frames` reached | debugger output | `0` |
| `dbg`: unreadable image, failed build or load | debugger diagnostic | `125` |

A trap with a non-zero vector-table entry is delivered to that handler and the
run continues; the CLI does not report it. Only a trap whose handler word is
zero stops the run with `126`. A trap whose frame cannot be pushed or whose
handler word cannot be read halts the core; the runner then reports `halted
status 0` (see §16).

---

## 3. Assembly, linking and runtime

Assembly and linking are not part of `kr232`. `krld` assembles `.s` sources and
links `.kro` objects into the `.kr232` image that `kr232` runs, and `krc` emits
that assembly and the objects. The source format, directives, relocations and
linker options are owned by [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md)
(current; [krc-user-manual.md](../../../krc/docs/krc-user-manual.md) is the
imported pre-merge manual); the object and container formats are owned by
[object.md](../../../krc/docs/object.md).
This section covers what a KR232 link line contains and which runtime object
provides what.

### 3.1 Tools

| Tool / command | Use |
| --- | --- |
| `krc -c --target=kr232 source.c -o source.kro` | compile to a relocatable object |
| `krc -S --target=kr232 source.c -o source.s` | emit assembly; `krld` assembles it at link |
| `krc -c --target=kr232 source.s -o source.kro` | assemble a hand-written `.s` |
| `krc image --target=kr232 ... -o image.kr232` | link objects or `.s` inputs with target-aware defaults, optional `--gc-sections`, listing and map |
| `krld --target=kr232 ... -o image.kr232` | the standalone linker; `--target` is needed for `.s` inputs, objects carry their target |
| `krc --dump-symbols image.kr232` | print KDBG source lines, functions, symbols, variables and types; `--json` for JSON |

Both linkers default the entry to `_start` and the link base for KR232 to
`0x00000200`. `--entry=NAME` and `--base=ADDR` override them. A `_start` defined
by the startup object is the normal entry. `--gc-sections` is opt-in: it drops
sections the entry cannot reach. The backend emits one `.text.<symbol>` section
per function and one `.data` per object, so GC removes unreachable functions and
their `.cpp_except` records; without GC every input member is included. Archives
are linked whole (`--whole-archive` is accepted as a no-op), so GC is what makes
an unused archive member free of loaded bytes.

`--source-root <dir>` and `--root-map FROM=TO` rewrite debug source paths;
`--sysroot <dir>` selects the sysroot; `-I` adds include directories; `-D`
defines macros. `krc -c --far-calls` emits wide calls (see §3.3). `krld` records
an image map with `--map=FILE`; `krc image` also writes a listing with `-l` and
can print section addresses with `--print-size`.

### 3.2 Runtime objects and link tiers

No runtime is linked implicitly. A normal link line is:

```text
<crt0> <program> [<library>] [<package>] ...
```

The KR232 runtime objects and their contents:

| Object | Source | Provides |
| --- | --- | --- |
| kernel startup | `crt0.s` | `_start`: `call main`, `SYS 0` with `main`'s return in `R2`; `krc_cycles`; weak fallbacks for `__krc_memory_request` and `krc_sys_sleep` |
| user startup | `crt0_user.s` | `_start`: `call main`, `SYSCALL 0` with the status in `R2`; `krc_cycles` |
| minimal C runtime | `libc.c` | `putchar_`, `puts_`, `sleep`, and `memcpy`/`memmove`/`memset` from the shared request block; writes the terminal page directly |
| full C runtime | `libc_full.c` | `printf` and the stdio subset, `malloc`/`free`/`calloc`/`realloc` and `_heapwalk`, `atexit`, `open`/`close`/`read`/`write`/`seek`, `getcwd`/`chdir`/`stat`/`unlink`/`rename`/`truncate`, `sleep`, `__krc_dynamic_cast`, and the C++ ABI helpers; its heap is the shared family heap over `__heap_start`..`__heap_end` |
| host/file layer | `fileio_full.s` | `krc_sys_write`/`read` (display pointers for descriptors `0`/`1`, file calls otherwise), `getchar`, `open`…`chdir`, `sleep`, `exit`, `putchar`, `time`; weak `_Unwind_Resume`, `__krc_current_exception`, `__krc_eh_terminate` stubs |
| exception runtime | `eh.s` | strong `__cxa_throw`, `_Unwind_Resume`, `__krc_eh_lookup`, `__krc_current_exception`, `__krc_eh_terminate`, the frame walk and type matching |
| user C runtime | `libc_user.c` | small user-mode runtime: `putchar_`, `puts_`, `sleep`, `kr232_exit`, memory functions over `SYSCALL`, and the shared family heap; it has no stdio, file API or exceptions |
| user syscall stubs | `syscall.s`, `syscall6.s` | `__kr232_syscall` (four arguments), `__krc_memory_request`, `__krc_sleep`, and `__kr232_syscall6` (six arguments for the command-block packages) |
| display binding | `display.c`, `display_call.s` | the `<krc/display.h>` wrappers over `SYS 5` (`__krc_display`); kernel-mode only |
| kernel packages | `cons.c`, `gfx.c`, `input.c` | `<kr232/cons.h>`, `<kr232/gfx.h>`, `<kr232/fb.h>`, `<kr232/input.h>` implemented by direct device access |
| user packages | `cons_user.c`, `gfx_user.c`, `fb_user.c`, `input_user.c` | the same headers over `SYSCALL` command blocks; staged as `.kro` objects in the sysroot |

The matching tier is chosen by what the program calls:

| Tier | Link objects | Use for |
| --- | --- | --- |
| console-only kernel | `crt0.s`, program, `cons.c` (and `libc.c` if using `puts_`/`putchar_`/`mem*`/`sleep`) | a kernel-mode program that writes the terminal page or draws through `gfx.c`; no stdio, no heap |
| full kernel runtime | `crt0.s`, program, `libc_full.c`, `fileio_full.s`, optional `eh.s`, packages as needed | C/C++ programs using `printf`, `malloc`, files, `dynamic_cast` or exceptions; compiled `--far-calls` |
| user small runtime | `crt0_user.s`, program, `libc_user.c`, `syscall.s`, user package `.kro` objects | a user program under the kernel with the small C runtime |
| user full runtime | `crt0_user.s`, program, `libc_full.c`, `fileio_user.s`, `eh_user.s`, `syscall.s`, user package `.kro` objects | a user program under the kernel with full C/C++ stdio, malloc, files and exception support through kernel `SYSCALL` forwarding |

A kernel-mode program must not link the user package objects to reach a console:
`cons_user.kro` issues `SYSCALL`, which is not a kernel-mode output path, and a
kernel-mode image has no SYSCALL kernel. Use `cons.c` (or `libc.c`'s `putchar_`)
for kernel-mode output, and `cons_user.kro` only with a kernel. The debugger's
source-build chain links the sysroot's user package objects by default; a
kernel-mode source that calls `cons_puts` therefore links against `cons_user` and
traps if it runs past `main` without a kernel. For a program that must run on
its own, build it with the kernel package source as in §12.1.

The kernel-mode full runtime reaches the host through `SYS` (`fileio_full.s`).
The user-mode full runtime uses the same `libc_full.c` with `fileio_user.s`,
whose wrappers issue `SYSCALL` to the minimal kernel; the kernel forwards file,
time, memory and sleep calls and serves display read/write and display
hypercalls. The display binding has a matching user-mode trampoline
(`display_call_user.s`) so `krwin` and `<krc/display.h>` work under the minimal
kernel. The smaller user runtime (`libc_user.c`) has no stdio, file API or
exception support; it does have the shared family heap.

Throwing C++ adds `eh.s` to the full-runtime link line. `fileio_full.s` defines
`_Unwind_Resume`, `__krc_current_exception` and `__krc_eh_terminate` weakly, so a
program that never throws needs no `eh.s`; a program that throws without `eh.s`
fails to link with `undefined symbol '__cxa_throw'`. `__krc_eh_terminate`'s weak
stub exits with the uncaught-exception status 134.

### 3.3 Far calls and the fallback chain

A KR232 `call rel16` reaches ±32768 bytes. The full runtime is too large for a
narrow call to reach some of its functions, so the full-runtime program and
`libc_full.c` (and `fileio_full.s` in the standard recipe) are compiled with
`--far-calls`, which emits `ld r7, #symbol; call r7` instead of `call rel16`.
Without the flag a link stops with a message naming the overflowing relocation
and `--far-calls`. The flag is a compile-time choice: `krld` cannot widen a call
after the object is written.

An untouched full link additionally needs the far-call copies of the user
packages, because a narrow `cons_putc` can overflow against `__kr232_syscall6` in
a wide image. The sysroot stages seven far copies under
`<sysroot>/kr232/lib/debug-runtime/far/` (`cons_user`, `gfx_user`, `fb_user`,
`input_user`, `display`, `display_call`, `syscall6`). A link that mixes narrow
packages with the wide full runtime reports the overflow; use the far directory
for that fallback.

The debugger's source-build chain applies three tiers:

1. Link the program with the narrow startup and every `*.kro` in
   `<sysroot>/kr232/lib` (the user packages). This covers a plain program and
   the package-only programs.
2. If that leaves symbols unresolved, compile `fileio_full.s` with `--far-calls`
   and retry with it appended. `putchar`/`exit` and the file API live in
   `fileio_full.s`, so a `putchar`-only program stops here without paying for the
   full library.
3. If symbols are still unresolved, require
   `<sysroot>/kr232/lib/debug-runtime/far`, compile `libc_full.c` and
   `fileio_full.s` with `--far-calls` and `eh.s` without it, recompile the
   program with `--far-calls`, and link the narrow startup, the far packages,
   the two far runtime objects and `eh`. A prefix missing the far directory
   fails with a diagnostic naming it.

`--gc-sections` is optional at every tier and can shrink the retained subset; it
does not remove the need for `--far-calls` when the full runtime is linked.

### 3.4 Entry, base and section layout

The default entry is `_start`, and the default link base for KR232 is
`0x00000200`. A kernel image is a container with image base `0`; its entry lies
in kernel RAM and the linker places a 4-byte `.reset` section at `0x0100` holding
the entry. A user image is a container with image base `0x08000000`; it has no
`.reset`. A flat image linked at the default kernel base includes `.reset` at
`0x0100`, so the flat loader at base `0` can read its entry. A flat image at any
other base starts at that base and needs no reset word.

The KR232 backend emits `.text.<symbol>` per function and `.data` per object;
`.rodata`, `.bss`, `.init_array`, `.fini_array`, `.cpp_except`, `.tls` and
`.kdbg` are the other sections a link can carry. `.kdbg` is debug data, not
loaded. `.reset` is allocated at `0x0100`. The full default layout and section
table are in §8.2–§8.3.

`krld` and `krc image` do not run a startup, `libc` or a linker script by
default. The link line in §3.2 is the whole story; `--entry=_start` is the
normal entry symbol supplied by the startup object.

### 3.5 Sysroot and staged objects

A canonical collection or release root carries:

```text
share/krc/sysroot/
  include/                 common guest headers: stdio.h, stdlib.h, <krc/display.h>, ...
  kr232/include/           kr232 headers: stdarg.h, bits/*, <kr232/cons.h>, gfx.h, fb.h, input.h
  kr232/lib/               crt0.s, cons_user.kro, gfx_user.kro, fb_user.kro,
                           input_user.kro, display.kro, display_call.kro, syscall6.kro
  kr232/lib/debug-runtime/ libc_full.c, fileio_full.s, eh.s
  kr232/lib/debug-runtime/far/   seven far-call package copies
```

The release-layout trial additionally stages
`kr232/lib/debug-runtime/prebuilt/{crt0,libc_full,fileio_full,eh}.kro` and
`runtime/kr232/` sources; the trial's example recipe links those prebuilt
objects. The repository's `krc` build stages the sources and `crt0.s` and the
debugger compiles `debug-runtime` on demand. In both layouts the user packages
are the `.kro` objects in `kr232/lib`, the kernel packages are the `.c` sources
in `runtime/kr232/`, and the full-runtime sources are `libc_full.c`,
`fileio_full.s` and `eh.s`.

`<kr232/cons.h>`, `<kr232/gfx.h>`, `<kr232/fb.h>` and `<kr232/input.h>` are
header-only declarations of the package API described in §10.8; the code behind
them is chosen at link time (kernel source or user `.kro`). `<krc/display.h>` is
the common display header in `include/krc/`; its wrappers are `display.c` over
`display_call.s`/`display.kro` for the SYS 5 binding.

---

## 4. C and C++

`krc` compiles C11 and C++17 for KR232. The language surface, headers,
optimisation levels, warnings and diagnostics are owned by
[KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) (current; the
imported [krc-user-manual.md](../../../krc/docs/krc-user-manual.md) is historical)
and [stdlib.md](../../../krc/docs/stdlib.md); this section records the target's data
model, its floating-point model and the runtime/C++ limits a programmer meets
first.

### 4.1 Data model

KR232 is ILP32 with four profile overrides: no 64-bit integer type, 32-bit
`intmax`, 64-bit `long double` and 64-bit `float`.

| Type | Size | Alignment | Notes |
| --- | ---: | ---: | --- |
| `char`, `signed char`, `unsigned char` | 1 | 1 | plain `char` is signed |
| `short` | 2 | 2 | |
| `int` | 4 | 4 | `INT_MAX` is 2147483647 |
| `long` | 4 | 4 | same width as `int` |
| `long long` | — | — | **does not exist**; the front end rejects the type |
| pointer, reference, member pointer | 4 | 4 | 4 GiB address space |
| `float` | 8 | 8 | IEEE binary64; the only floating-point format |
| `double` | 8 | 8 | IEEE binary64 |
| `long double` | 8 | 8 | alias for `double` |
| `size_t`, `ptrdiff_t` | 4 | 4 | 32-bit |
| `intmax_t`, `uintmax_t` | 4 | 4 | follows from the absent 64-bit type |
| `wchar_t` | 4 | 4 | |
| `char16_t`, `char32_t` | 2, 4 | 2, 4 | |
| record | sum of fields, rounded to 4 | 4 | no packing beyond the declared storage units |
| array | element size × count | element alignment | |

`long long`, `__int64` and anything that needs a 64-bit integer are a
diagnostic, not a pair of registers. The same restriction removes the library
functions that would need one. `intmax_t` and `uintmax_t` are 32-bit.

### 4.2 Floating point

There is one floating-point format: binary64. `float` and `double` are both
eight bytes, so a `float` value is stored and computed as eight bytes and there
is no widening or rounding step; `FLT_MANT_DIG` is 53 for both. `long double` is
an alias for `double`. The ISA's `FLDS`/`FSTS` conversion forms exist for a
binary32 format on the bus that the 1.x compiler does not use; the compiler's
`FLD`/`FST` move eight bytes.

Arithmetic is IEEE-754 binary64 with round-to-nearest-even and no traps: overflow
gives infinity, an invalid operation a quiet NaN, division by zero infinity.
`FSQRT` is correctly rounded. The one trap is a NaN or out-of-range
float↔integer conversion, which the machine turns into vector 3. There are no FP
status flags; an integer conversion saturates only where the C library defines
it, and `F2I`/`F2U` of an out-of-range or NaN value raises the trap.

### 4.3 The C runtime

The C runtime is not implicit and has three shapes (§3.2):

- **Minimal kernel runtime** (`libc.c`): `putchar_`, `puts_`, `sleep`, and
  `memcpy`/`memmove`/`memset`; `putchar_` writes the terminal page. It has no
  `printf`, no `malloc`, no `getchar` and no file API.
- **Full kernel runtime** (`libc_full.c` + `fileio_full.s`): the shipped stdio
  subset (`printf`, `puts`, `putchar`, `getchar`/`getc`, `FILE`), `malloc`/
  `free`/`calloc`/`realloc`, `atexit`, `open`/`close`/`read`/`write`/`seek`,
  `getcwd`/`chdir`/`stat`/`unlink`/`rename`/`truncate`, `sleep`, and
  `__krc_dynamic_cast`. It is a kernel-mode library: its host access is `SYS`.
- **User runtime** (`libc_user.c` + `syscall.s`): `putchar_`, `puts_`, `sleep`,
  `kr232_exit`, the memory functions over `SYSCALL`, and the shared family
  allocator (`malloc`/`calloc`/`realloc`/`free`/`_heapwalk`, via `heap.inc`);
  no stdio or file API.
- **User full runtime** (`libc_full.c` + `fileio_user.s` + `eh_user.s` +
  `syscall.s`): the full stdio/file/allocator/exception surface above, with
  its host services issued as `SYSCALL` through the minimal kernel. The user
  display trampoline (`display_call_user.s`) makes the display binding usable
  in the same image.

In `libc_full.c`, `malloc`/`calloc`/`realloc`/`free` are the shared family heap
(`krc/targets/common/runtime/heap.inc`, ADR 0083) over the linker's
`__heap_start`..`__heap_end`. The block layout is unchanged: an eight-byte
`{size, next}` header and eight-byte requests on KR32/KR232 (four-byte header and
two-byte requests on KR216). For a kernel-mode image `__heap_start` is the loaded
image end aligned to 4 bytes, `__stack_limit` and `__heap_end` are `0x07FF0000`,
and `__stack_top` is `0x08000000`: the 64 KiB between them is reserved for the
kernel stack, so the heap cannot enter it. The allocator rounds its first block
up to 8 bytes; up to four bytes at the start of the region are padding.

`malloc` remains lowest-address first-fit and splits a free block when the
remainder holds a header plus an aligned payload; the scan is O(n) over the free
list. The free list is now unordered and doubly linked (the second link is the
first payload word of a free block); every allocated block records its free
physical predecessor, so `free` is O(1): it reads the predecessor, probes the
physical successor at `header + header_size + size`, unlinks and merges, and
returns a block reaching the top cursor to the top. `realloc` grows into the top
or a free successor and shrinks in place with a split remainder; otherwise it
allocates, copies the smaller of the old recorded size and the new request, and
frees the old block (`realloc(pointer, 0)` keeps the non-null zero-size
replacement; a failed realloc leaves the original intact). Moving compaction is
not performed: live block addresses may be held anywhere in C, so the safe
design is immediate coalescing, top reclamation, in-place realloc and
lowest-address reuse; external fragmentation can still refuse a request.
`calloc` zeroes its block via the family `memset` hypercall above 32 bytes and
refuses a 32-bit `count * size` overflow.

`<stdlib.h>` declares `struct heap_info` and `int _heapwalk(struct heap_info *)`
on every target, and `libc_full.c` provides it. The fields are unchanged:
`heap_start`/`heap_limit` from `__heap_start`/`__heap_end`, `total_bytes`,
`top_bytes` for the unallocated top region, and `free_blocks`, `free_bytes`,
`smallest_free`, `largest_free`, `average_free` for blocks on the (now unordered)
free list; a block merged into the top cursor appears in `top_bytes` instead.
`_heapwalk` returns 0, or -1 for a null pointer; it walks the list without
validating it.

A user image linked at `0x08000000` has `__heap_start` at its image end aligned
to 4 bytes, `__heap_end = __stack_limit = 0x0FFF0000` and `__stack_top =
0x10000000`, giving it a large user RAM heap below its 64 KiB stack guard band.
`libc_user.c` includes the shared allocator (`malloc`/`calloc`/`realloc`/`free`/
`_heapwalk`) and clears blocks through SYS 6; the minimal runtime (`libc.c`)
still has no allocator.

`void sleep(unsigned long milliseconds)` in `<stdlib.h>` is a krc extension: the
unit is milliseconds, not the POSIX seconds of `<unistd.h>`'s `sleep` (which is
not provided). A kernel-mode image reaches `SYS 64` directly; a user program
reaches it through `SYSCALL 64`, which the sample kernel forwards unchanged. The
host blocks for the duration and the guest retires no instructions while it
waits; `0` returns immediately.

The full runtime's `argc`/`argv` support returns `0` and `-1`: there is no command
line. Declare `int main(void)`.

### 4.4 C++

C++17 is supported for the KR232 profile. The ABI details are in §9.5–§9.6; the
language-level boundaries are:

- **Visibility and dispatch.** Polymorphic objects have a four-byte vptr as
  their first word; a virtual call loads the vtable pointer from the object and
  the slot from the vtable. `this` travels as argument 0 in `R2`; no register is
  reserved for it. Multiple inheritance and virtual bases are not supported.
- **RTTI.** `typeid` on a polymorphic object loads the typeinfo address from
  `vptr - 4`. `_ZTV<C>` keeps that word reserved whether or not `_ZTI<C>` is
  emitted. `dynamic_cast` links only against the full runtime
  (`libc_full.c`'s `__krc_dynamic_cast`); the minimal runtime has no helper and
  the link names the missing symbol. `-fno-rtti` rejects `typeid`/`dynamic_cast`
  and omits the metadata it can.
- **Exceptions.** `try`/`catch`/`throw` use a `.cpp_except` table and an unwinder
  in `eh.s`; link `libc_full.c`, `fileio_full.s` and `eh.s` (all wide, `eh.s`
  narrow) and compile the throwing program with `--far-calls`. An uncaught
  exception, or a `noexcept`/implicitly non-throwing destructor or copy
  constructor that must throw during unwinding, calls `__krc_eh_terminate` and
  exits with status **134**. A program that never throws does not need `eh.s`.
- **Static construction.** Startup walks `.init_array` forward before `main` and
  `.fini_array` backward after `main` returns. A non-main translation unit with
  constructor-driven globals registers its per-TU initializer and destructor in
  those arrays; the main unit's wrapper keeps its own
  `__krc_init_globals`/`__krc_destroy_globals` sequence, which runs after the
  init arrays and before the fini walk.
- **Not provided:** threads, atomics, thread-local storage, 64-bit integers,
  multiple inheritance, virtual bases, and the library functions that depend on
  them. There is no `<thread>`, `<atomic>` or TLS ABI for this target.

§9 gives the exact object layout, vtable/typeinfo records, exception descriptor,
landing-pad registers and unwinder walk. [abi-kr232.md](../../../krc/docs/abi-kr232.md)
is the owning contract.

---

## 5. Architecture

### 5.1 Machine state

| State | Width | Count | Notes |
| --- | --- | ---: | --- |
| `R0`–`R15` | 32 | 16 | all 32 bits; `R0` reads 0, `R1` reads 1, writes to either are discarded |
| `F0`–`F3` | 64 | 4 | binary64; not addressable by any address mode; only `F` instructions read and write them |
| `PC` | 32 | 1 | `R14`; the address of the instruction being executed unless stated otherwise |
| `SP` | 32 | 1 | `R15`; full-descending; 4-byte aligned under the ABI, 8 recommended at a call |
| `FP` | 32 | 1 | `R13`; frame pointer |
| `FLAGS` | 32 | 1 | `R11`; `Z N C V I T K` in bits 0–6 (§6) |
| trap-frame cell | 32 | 1 | fixed kernel-RAM word at `0x00000140`; not a register |

`R0` and `R1` are constants of the machine model: reading either yields the
constant whatever was written, and writing either is discarded. `R2`–`R10` and
`R12` are general registers. `R11` is the flags word; `R12` is a general
callee-saved register (the hardware trap frame pointer moved from `R12` to the
fixed word at `0x140`, which is why `R12` is ordinary and is saved in the trap
frame for `IRET`). `R13`, `R14` and `R15` are the frame, program and stack
pointers and are readable and writable as registers, subject to the notes below.

`R14` is the program counter. In portable code treat it as read-only: branch,
call, `RET`, trap entry and `IRET` change it. The ISA says an ordinary write to
`R14` is discarded; the current emulator does not discard it, and a write through
an ALU or load instruction changes `PC` (and the step then adds the instruction
length). Section 16 records the verified behaviour; do not use a write to `PC` as
a branch.

`R15` (SP) is written by `PUSH`/`POP`, `ENTER`/`LEAVE`, `CALL`/`RET`, `IRET`,
trap entry and ordinary instructions such as `MOV SP, R2` or `ADJSP`. The ISA
has no `SETSP`/`ADJSP` instructions; a frame is built with `ENTER`/`LEAVE`, a
leaf with `push fp; mov fp, sp` and `pop fp; ret`, and a stack adjustment with
`ADD SP, #-n` or `MOV SP, R2`.

`F0`–`F3` are not part of the hardware trap frame. A trap handler that uses
floating point saves them itself; a call does not preserve them.

### 5.2 Datapath and instruction classes

Instructions are variable-length, from one to eight bytes. The first byte selects
the class and the length; no class has an opcode-dependent length except inside
the `F0`/`F4` escapes, where the operand mode declares the extension.

| Class | First byte | Length | Data path | Instructions |
| --- | --- | ---: | --- | --- |
| Short | `0x00`–`0x4F`, `0x70`–`0x7F` | 1 | push/pop, inc/dec, indirect call; system | §13.2 |
| Register | `0x50`–`0x6F`, `0xE0`–`0xEF` | 5 | `Rd` ↔ 32-bit immediate or absolute address | `LD #imm32`, `LD [addr32]`, `ST [addr32]` |
| Compact | `0x80`–`0x9F`, `0xA0`–`0xBF` | 2 | register/register, compact memory forms, branches | §13.4 |
| Normal | `0xC0`–`0xDF` | 3 | register + displacement/immediate/mask, relative branches | §13.5 |
| Escape | `0xF0`–`0xFF` | 2–8 | generic operands, FP, frames, wide integer/control | §13.6 |

The integer datapath is 32 bits; `ADD`/`SUB` and their carry forms compute a
33-bit result for `C` and `V`; `MUL` computes the low word and `MULH` the high
word; `DIV`/`DIVS` produce the quotient only (the backend synthesises a
remainder as `a − (a ÷ b) × b`). The FP datapath is binary64 with four registers.
There is no vector/tile unit, no `LL`/`SC`, no bit-count/bit-field instruction
and no indexed addressing form.

### 5.3 Encoding framework

Multi-byte fields are little-endian. The first byte determines the instruction
length before the rest is fetched:

| First byte | Class | Length | Section |
| --- | --- | ---: | --- |
| `0x00`–`0x0F` | `PUSH Rd` | 1 | §13.2 |
| `0x10`–`0x1F` | `POP Rd` | 1 | §13.2 |
| `0x20`–`0x2F` | `INC Rd` | 1 | §13.2 |
| `0x30`–`0x3F` | `DEC Rd` | 1 | §13.2 |
| `0x40`–`0x4F` | `CALL Rd` | 1 | §13.2 |
| `0x50`–`0x5F` | `LD Rd, #imm32` | 5 | §13.3 |
| `0x60`–`0x6F` | `LD Rd, [addr32]` | 5 | §13.3 |
| `0x70`–`0x79` | system | 1 | §13.2 |
| `0x7A`–`0x7F` | reserved | trap | |
| `0x80`–`0x9F` | Compact register | 2 | §13.4 |
| `0xA0`–`0xBF` | Compact branch | 2 | §13.4 |
| `0xC0`–`0xDF` | Normal | 3 | §13.5 |
| `0xE0`–`0xEF` | `ST [addr32], Rd` | 5 | §13.3 |
| `0xF0` | generic two-operand | 4–8 | §13.6 |
| `0xF1` | long integer | 6 | §13.6 |
| `0xF2` | reserved for 64-bit integers | trap | |
| `0xF3` | FP register | 2 | §13.6 |
| `0xF4` | FP load/store, `d8` | 3–4 | §13.6 |
| `0xF5` | FP conversion | 3 | §13.6 |
| `0xF6` | FP push/pop | 2 | §13.6 |
| `0xF7` | `ENTER`, 8-bit frame | 4 | §13.6 |
| `0xF8` | `ENTER`, 16-bit frame | 5 | §13.6 |
| `0xF9` | wide integer and absolute control | 6 | §13.6 |
| `0xFA` | FP load/store, `d32` | 7 | §13.6 |
| `0xFB` | `ENTER`, 32-bit frame | 7 | §13.6 |
| `0xFC`–`0xFF` | reserved | trap | |

A reserved first byte, reserved opcode, or non-zero reserved field is an illegal
instruction and raises vector 2. Every unallocated encoding traps; no reserved
encoding executes as a no-op. Instructions may cross any byte boundary and there
is no instruction-alignment requirement; a branch target is simply the computed
address, and a misaligned instruction is fetched normally. (There is no `#ALIGN`
trap for code or data on KR232; unaligned data accesses execute.)

### 5.4 Addressing modes

| Mode | Name | Syntax | Extension | Available in |
| ---: | --- | --- | --- | --- |
| 0 | register direct | `Rd` | — | generic operand 1/2; compact and normal carry their own register fields |
| 1 | immediate | `#imm8`, `#imm16`, `#imm32` | `imm8`, `imm16` or `imm32` | generic operand 2, Normal, Register, `F9` |
| 2 | register indirect | `[Rb]` | — | compact, generic, FP |
| 3 | auto-increment | `[Rb]+` | — | compact, generic, FP |
| 4 | auto-decrement | `-[Rb]` | — | compact, generic, FP |
| 5 | 8-bit displacement | `[Rb+d8]` | `d8` | Normal, generic, FP |
| 6 | 16-bit displacement | `[Rb+d16]` | `d16` | generic only |
| 7 | 32-bit displacement | `[Rb+d32]` | `d32` | generic only |

Every mode accepts all sixteen registers as base and as data. The step of
auto-increment/decrement is the operand size: 1 for a byte, 2 for a halfword, 4
for a word, 8 for `FLD`/`FST`, 4 for `FLDS`/`FSTS`. Absolute addressing is
`[R0 + d32]` in the generic form; the dedicated five-byte `LD`/`ST [addr32]` and
`F1`/`F9` forms are shorter and are what the assembler emits. There is no indexed
form `[Rb + Ri]` and no scaled index; add and shift explicitly.

Two PC-relative rules differ:

- A **branch** displacement is relative to the address of the next instruction.
- A **data** displacement is relative to the address of the instruction that
  contains it (`LD Rd, [PC+d8]`, `F1` op 3, `F9` ops 4 and 6–9, `FA` PC form).
  `LEA Rd, [SP+d32]` (`F1` op 4, `F9` op 5) is relative to the current `SP`.

### 5.5 Execution model

One step, in order:

1. If the core is halted, stop.
2. If the core is in user mode and `PC` is below `0x08000000` or at or above
   `0xFC000000`, raise protection (vector 8).
3. Fetch the first byte and the bytes the class declares. A fetch that cannot be
   served raises address error (vector 4) or protection (vector 8) in user mode.
4. Decode. A reserved or malformed encoding raises illegal instruction
   (vector 2) with `PC` unchanged.
5. Execute. A retiring instruction sets `PC` to the next instruction or the
   branch target, and counts one cycle.
6. Tick the devices; run a pending graphics command or blitter operation; honour
   a page 10 halt or reset request.

Cycle counts are deterministic: the same program takes the same number of retired
instructions on every host. `RDCYCLE` and the system page expose the low and
high words of the free-running counter; the timer page counts the same cycles.
The timer is an instruction-budget device, not a wall-clock promise.

There is no paging and no translation; an address is the address. The machine
does not raise interrupts (vectors 5–7 have no source): `I` is state and `EI`/`DI`
set and clear it, but nothing is delivered and no `IMR`/`IRQ` control exists.
There is no double-fault path: a trap whose frame cannot be pushed halts the core.
The emulator keeps a decoded-instruction cache internally, but it is not
architectural: guest code may overwrite instructions and the next fetch sees the
new bytes.

### 5.6 Endianness and data

The machine is little-endian. A word is `b0 | b1<<8 | b2<<16 | b3<<24`; a
halfword is `b0 | b1<<8`. Byte and halfword loads zero- or sign-extend into the
full 32-bit register according to the mnemonic. `float` and `double` are both
binary64 in an `F` register; `FLD`/`FST` move eight bytes. An access that crosses
the end of a mapped range faults; the address arithmetic for a base-plus-
displacement wraps modulo 2^32.

---

## 6. Flags and condition codes

`R11` is the flags word:

| Bit | Name | Meaning |
| ---: | --- | --- |
| 0 | `Z` | the result was zero |
| 1 | `N` | result bit 31 is set |
| 2 | `C` | carry out, or "no borrow" for a subtraction |
| 3 | `V` | signed overflow; `FCMP` sets it when the operands are unordered |
| 4 | `I` | interrupts enabled (state only; no source is delivered on KR232) |
| 5 | `T` | single-step trace bit (state only in the current emulator; see below) |
| 6 | `K` | kernel mode; 1 at reset |
| 7–31 | — | reserved; the ISA says read as zero and ignored on write; an explicit `R11` write stores them in the current emulator (§16) |

`K` is the protection bit. Only trap entry sets it (to 1) and only `IRET` clears
it; an ordinary write to `R11` — a `MOV`, a load, an ALU result or a `POP #mask`
with bit 11 — updates `Z`, `N`, `C`, `V` and `T`, never `K` or `I` (the current
emulator also stores the reserved bits 7–31; the ISA says they are ignored).
No sequence of ordinary instructions can enter kernel mode or mask an interrupt
the kernel left enabled. `SETcc` and the branches read flags and write none.

`T` is defined by the ISA as the single-step flag: while it is set, a breakpoint
trap (vector 1) is raised after each instruction with the saved `PC` at the next
instruction. The current emulator stores `T` as an ordinary flag bit and raises
no single-step trap; `T` is not a working single-step mechanism. Use the
debugger's instruction stepping or a breakpoint for stepping.

Condition codes, as on ARM:

| Code | Name | Test | Code | Name | Test |
| ---: | --- | --- | ---: | --- | --- |
| 0 | `EQ` | `Z = 1` | 8 | `HI` | `C = 1 and Z = 0` |
| 1 | `NE` | `Z = 0` | 9 | `LS` | `C = 0 or Z = 1` |
| 2 | `CS` | `C = 1` | 10 | `GE` | `N = V` |
| 3 | `CC` | `C = 0` | 11 | `LT` | `N != V` |
| 4 | `MI` | `N = 1` | 12 | `GT` | `Z = 0 and N = V` |
| 5 | `PL` | `N = 0` | 13 | `LE` | `Z = 1 or N != V` |
| 6 | `VS` | `V = 1` | 14 | — | `CALL rel9` (compact branch form) |
| 7 | `VC` | `V = 0` | 15 | — | `BRA rel9` (compact branch form) |

The compact branch form spells them `beq`, `bne`, `bcs`, `bcc`, `bmi`, `bpl`,
`bvs`, `bvc`, `bhi`, `bls`, `bge`, `blt`, `bgt`, `ble`; `bra` is unconditional
and `call` carries the return address. `SETcc Rd` writes 1 when the condition
holds and 0 otherwise; its mnemonics are `seteq`, `setne`, …, `setle`.

`C` on `CMP`, `SUB`, `SUBB` and (in the ISA) `DEC` is *no borrow*: it is set
when the left operand is at least the right operand as unsigned values. `CMP`
sets the same flags as `SUB` and writes no destination. `ADD`, `ADDC`, `INC`,
`SUB`, `SUBB`, `CMP`, `NEG`, `DEC`, the logic operations and the shifts set
flags as described in §13; the emulator's exact flag behaviour for `INC`/`DEC`,
`MUL`/`MULH` and a count-zero shift is recorded in §13.5 and §16.

---

## 7. Traps, kernel mode and protection

### 7.1 Vectors

The vector table is sixteen 32-bit words at `0x00000100`–`0x0000013F`, four
bytes apart. Vector 0 doubles as the reset word.

| Vector | Name | Cause |
| ---: | --- | --- |
| 0 | reset | not a trap: `PC = [0x00000100]` |
| 1 | breakpoint | `BRK`; `T` would raise it if single-step were implemented |
| 2 | illegal instruction | reserved or unallocated encoding, non-zero reserved field |
| 3 | illegal operand | divide by zero, invalid float↔integer conversion, unknown `SYS` number |
| 4 | address error | kernel access to the null page, an unbacked range, a reserved range, an undefined device register or a mis-shaped device access |
| 5 | external interrupt | reserved; no source |
| 6 | timer interrupt | reserved; no source |
| 7 | console interrupt | reserved; no source |
| 8 | protection | user-mode fetch/load/store outside user RAM, or a kernel-only instruction in user mode |
| 9 | system call | `SYSCALL` |
| 10–15 | reserved | no source |

### 7.2 Priority

At most one trap is raised per instruction. The checks run in the order illegal
instruction, illegal operand, protection, address error; the first that fires is
the one taken. A fetch of an illegal encoding is reported before any operand or
address check. A user-mode address below `0x08000000` or at or above
`0xFC000000` is protection before any address decode; an address inside the
unbacked gap (`0x10000000`–`0xFBFFFFFF`) is an address error, not protection.

### 7.3 Trap entry and the hardware frame

```
savedSP = SP
previousFrame = [0x00000140]
if K = 0: SP = 0x08000000          ; enter on the kernel stack, top of kernel RAM
SP -= 24
[SP+0]  = previousFrame            ; link to the enclosing trap frame
[SP+4]  = R12                      ; restored by IRET
[SP+8]  = faulting PC              ; or the next PC for SYSCALL
[SP+12] = flags                    ; R11 as it was, including K, I and T
[SP+16] = savedSP                  ; the interrupted context's SP
[SP+20] = 0                        ; padding (8-byte-aligned frame)
[0x00000140] = SP
K = 1
I = 0
PC = word at 0x00000100 + 4 * vector
```

After the pushes the frame at the new `SP` is:

| Offset | Contents |
| --- | --- |
| `[SP + 0]` | previous trap-frame cell |
| `[SP + 4]` | saved `R12` |
| `[SP + 8]` | saved `PC` |
| `[SP + 12]` | saved flags (`R11`) |
| `[SP + 16]` | interrupted `SP` |
| `[SP + 20]` | padding |

A trap taken with `K = 0` ignores the user stack for the frame: `SP` becomes
`0x08000000` first, and the user `SP` is recorded in the frame so `IRET` can
restore it. A trap taken with `K = 1` continues on the current kernel stack,
which is what makes nested traps work. The previous-cell link and the word at
`0x140` form the nesting chain. Because entry from user mode resets `SP` to
`0x08000000`, the kernel must have unwound its own frames before `IRET`ing to a
user program.

The saved `PC` is the address of the instruction that trapped, except for
`SYSCALL`, which advances `PC` first and saves the next instruction. `BRK` saves
the `BRK` instruction's address (the handler adds 1 to the saved word before
`IRET` to resume past it). A single-step trap, if implemented, would save the
next instruction.

The handler is the word at `0x00000100 + 4 * vector`. If that word is zero the
trap is unhandled: the core stops with PC set to that zero word, and the CLI
reports it (exit `126`) and the debugger stops with a message naming the
unhandled trap (`trap N with no handler`, or `SYSCALL with no kernel handler
(vector 9)` for vector 9). If it is non-zero the core continues at the handler
and the CLI does not report the trap.
A handler that uses `F0`–`F3` saves them itself; the hardware frame does not. If
the frame push or the handler-word read fails, the core halts; there is no
double-fault path, and the runner reports `halted status 0` because no guest
exit status was set.

### 7.4 `IRET`

```
frame         = [0x00000140]
previousFrame = [frame+0]
savedR12      = [frame+4]
pc            = [frame+8]
f             = [frame+12]
sp            = [frame+16]
[0x00000140] = previousFrame
PC = pc; R12 = savedR12; SP = sp; flags = f
```

`IRET` is kernel mode only; executed with `K = 0` it raises protection (vector
8). It restores every architecturally defined flag from the saved word,
including `K`, `I` and `T`, so it is the only instruction that can leave kernel
mode. A zero cell at `0x140` is not a frame: `IRET` refuses it with an access
trap. A kernel enters a user program by writing a frame with `K = 0`, the user
`SP` and `PC`, storing the frame pointer in `0x140` and executing `IRET`; the
sample kernel builds that frame at its entry (§7.6). The frame also carries the
user `R12`, which `IRET` restores; `PC` (`R14`) and `SP` (`R15`) are restored from
the frame, while `R13` (`FP`) is not saved by it.

### 7.5 Kernel and user mode

`K` is one bit, not a ring. The protection checks are two range checks, not a
translation:

- With `K = 0`, an instruction fetch, load or store below `0x08000000` or at or
  above `0xFC000000` raises protection (vector 8) before any address decode.
- User RAM is `0x08000000`–`0x0FFFFFFF`; an access to an unbacked address above
  user RAM is an address error (vector 4), and an access at or above `0xFC000000`
  is protection. The framebuffer aperture, the device window and the reserved
  top 64 KiB are therefore unreachable in user mode.
- With `K = 1`, the whole 4 GiB space is reachable subject to the traps: the null
  page, unbacked gaps and reserved ranges are address errors; undefined or
  mis-shaped device accesses are address errors; devices reject out-of-range
  values through status bits instead of trapping.

Consequences that are deliberate in 1.x:

- **User RAM is shared.** Every user program is linked at `0x08000000` in the same
  physical range; one program can read another's memory. The kernel is protected
  from user code; user programs are not protected from each other. There is no
  page table and no per-process address space.
- **Devices are kernel-only.** A user program reaches the display, framebuffer
  and other devices only through the kernel and its `SYSCALL` ABI.
- **The split is fixed.** Kernel RAM is the low 128 MiB and user RAM the upper
  128 MiB; a different RAM size does not move the boundary.

Kernel-only instructions are `EI`, `DI`, `HALT`, `SYS` and `IRET`; each raises
protection (vector 8) in user mode. `SYSCALL`, `BRK`, `RDCYCLE`, the frame
instructions and all integer, memory, branch and FP instructions are legal in
both modes, subject to the address checks. `R0`/`R1` writes are discarded in both
modes. A user-mode write to `R11` cannot change `K` or `I`.

### 7.6 The sample kernel

`vm/kr232/targets/kr232/kernel/kernel.s` is the minimal guest kernel used by the
tests and shipped as the release tree's `kros/kr232` kernel. It is a test
kernel, not a full OS. Its entry:

1. Writes its `syscall_handler` address into vector 9 at `0x00000124`.
2. Builds a 24-byte frame at `SP - 24` with previous cell `0`, `R12 = 0`,
   `PC = R2` (the user entry supplied by `--user`), flags `0` (`K = 0`),
   `SP = 0x0FFFFFF0` and padding `0`, stores its address in `[0x140]` and
   `IRET`s into user mode.
3. Handles `SYSCALL` numbers `0` exit, `1` write, `2` read, `6` memory,
   `16`–`26` graphics/input/blitter, `35`–`39` and `52`–`57` file calls, and
   `64` sleep. `write` and `read` validate the user pointer and length against the
   kernel's user range (`0x08000000`–`0x10000000`, exclusive; see §10.9) before touching
   memory, copy through the terminal page and the host display input, and answer
   `-1` on a bad argument. `exit` issues `SYS 0` with the user status.
   The file and sleep calls are forwarded unchanged with `SYS`.
4. Answers every other number with `-2` and resumes the caller (`IRET`); no
   other vector is installed. A protection fault, an address error, a `BRK` or
   an illegal instruction in this kernel is unhandled and stops the machine with
   a trap report.

The messages the kernel can return are `R2 = 0` for success, `R2 = 0xFFFFFFFF`
(-1) for a refused argument (including a pointer outside user RAM) and
`R2 = 0xFFFFFFFE` (-2) for a call number it does not implement. A refused call
never traps; the program continues. The kernel saves and restores `R8`–`R10`
around every handled `SYSCALL`, so a raw `SYSCALL` as well as the C callers
preserves the callee-saved registers; the trap frame saves `R12`, and the handler
leaves `FP`, `SP` and `F0`–`F3` untouched. `R2`–`R7` are caller-saved. The user
stubs in `syscall.s`/`syscall6.s` also save `R8`–`R10` themselves as the C ABI
boundary.

There is no kernel-mode timer, scheduler, process table, memory allocator or
filesystem in this kernel. A kernel-mode image that does not need user mode can
run without the kernel and use `SYS` and device pages directly. A user-mode image
that needs something the sample kernel does not forward needs a different
kernel; the machine has no built-in OS.

### 7.7 `SYS` and `SYSCALL`

`SYS` (`0x73`, a one-byte short instruction) is the kernel's hypercall into the
emulator. It is not a trap: it does not use the vector table, does not push a
frame and does not change flags. `R7` holds the call number, `R2`–`R5` the
arguments and `R2` the result; `R7` is not preserved. `SYS` is kernel mode only;
with `K = 0` it raises protection. The call numbers are in §10.1. An unknown
number raises illegal operand (vector 3); a failed call returns a negative value
in `R2`.

`SYSCALL` (`0x79`) is the user-mode gate. It advances `PC` and raises vector 9;
the saved `PC` is the instruction after it, so a handler returns to the caller
with `IRET`. The call number is again in `R7`, arguments in `R2`–`R5` and the
result in `R2`; the meaning of a number is the guest kernel's ABI. The sample
kernel forwards the numbers in §7.6. `SYS` is the kernel's door to the host;
`SYSCALL` is the user program's door to the kernel.

There is no interrupt delivery in 1.x. Vectors 5–7 exist but no device raises
them; the timer, keyboard and graphics pages are polled. `EI`/`DI` change `I`,
trap entry clears it, `IRET` restores it, and nothing in the machine tests it.

---

## 8. Memory map and image layout

### 8.1 Physical map

The map is fixed by the ISA: 4 GiB of byte address space, little-endian, with no
translation. `K = 1` reaches every row; `K = 0` is confined to user RAM.

| Range | Size | Region | Kernel mode (`K = 1`) | User mode (`K = 0`) |
| --- | ---: | --- | --- | --- |
| `0x00000000`–`0x000000FF` | 256 B | null page | address error | protection |
| `0x00000100`–`0x07FFFFFF` | 128 MiB − 256 B | kernel RAM | read, write, execute | protection |
| `0x08000000`–`0x0FFFFFFF` | 128 MiB | user RAM | read, write, execute | read, write, execute |
| `0x10000000`–`0xFBFFFFFF` | 3776 MiB | unbacked gap | address error | address error |
| `0xFC000000`–`0xFDFFFFFF` | 32 MiB | framebuffer VRAM aperture | device bus (§10.4) | protection |
| `0xFE000000`–`0xFFEFFFFF` | 31 MiB | unbacked gap | address error | address error |
| `0xFFF00000`–`0xFFFEFFFF` | 960 KiB | device window (§10) | device bus | protection |
| `0xFFFF0000`–`0xFFFFFFFF` | 64 KiB | reserved | address error | protection |

RAM is 256 MiB, split into 128 MiB of kernel space and 128 MiB of user space.
The split is fixed; there is no `--ram` option and no page table. The emulator
backs the full 256 MiB; a test may construct a smaller `Machine`, but the CLI
does not. The null page is inside the RAM buffer but is never served: a guest
access is an address error in kernel mode and protection in user mode. The reset
word and the sixteen vectors are the first 64 bytes of kernel RAM.

`0xFFFF0000`–`0xFFFFFFFF` is reserved, not ROM. KR232 has no BIOS and no ROM
mapping; the top 64 KiB traps on every access.

### 8.2 Boot, kernel and user layout

| Address / range | Contents |
| --- | --- |
| `0x00000100` | reset word: entry address; vector 0 |
| `0x00000104`–`0x0000013F` | vectors 1–15, four bytes each |
| `0x00000140` | hardware trap-frame cell (`[0x140]` = current 24-byte frame, or 0) |
| `0x00000144`–`0x000001FF` | unused |
| `0x00000200` | default kernel image entry (`_start` of the kernel link) |
| `0x00000200`–`0x07FFFFFF` | kernel image, kernel heap/data and the kernel stack growing down from `0x08000000` |
| `0x08000000` | top of kernel RAM; reset `SP`; user image link base |
| `0x08000000`–`0x0FFFFFFF` | user RAM; the user image, its data and its heap; initial user stack chosen by the kernel |
| `0x10000000` | top of user RAM (one past the last user byte) |

The sample kernel enters the user program with `SP = 0x0FFFFFF0` (16 bytes below
the top, 16-byte aligned) and `PC` equal to the user image's entry. A kernel is
free to choose another aligned user stack inside user RAM, but the image and its
data start at `0x08000000`. There is no initrd, no `BootInfo` block and no boot
protocol: the kernel image is loaded at its addresses, `PC` is its entry, and the
only state passed to it is the machine reset state plus `R2` for `--user`.

### 8.3 Linked image layout

The KR232 linker places allocated sections at their addresses; the default image
base is `0x200` and a kernel image's `.reset` is placed at `0x100`. The backend
emits one `.text.<symbol>` per function and `.data` per object:

| Section | Flags / type | Contents |
| --- | --- | --- |
| `.text` | alloc, execute; progbits | code; the first section at `0x200` |
| `.text.<symbol>` | alloc, execute; progbits | one function per section; `--gc-sections` can drop an unreachable function |
| `.rodata` | alloc; progbits | constants, string literals |
| `.data` | alloc, write; progbits | initialised writable data |
| `.bss` | alloc, write; nobits | zero-initialised data, no file payload |
| `.cpp_except` | alloc; progbits | C++ exception descriptors |
| `.init_array`, `.fini_array` | alloc, write | constructor/destructor tables walked by startup (§4.4) |
| `.tls` | alloc | thread-local template; no TLS ABI is provided for KR232 |
| `.reset` | alloc; progbits | 4-byte entry address at `0x100` for a kernel image |
| `.kdbg` | unallocated (debug) | KDBG payload; not loaded |

A section's container flags are bit 0 allocate/load, bit 1 write, bit 2 execute,
bit 3 debug. The loader copies only allocated sections; `dis` lists only
executable ones; `size` lists every record. Sections must not overlap and the
entry must lie inside an executable allocated section.

For a kernel image, the linker adds `.reset` at `0x100` when the input did not
provide one, and the loader writes the header entry into `0x0100` before reset,
so the header and the ISA's reset rule cannot disagree. A user image has no
`.reset` and the loader rewrites nothing. A flat image linked at the default
kernel base keeps `.reset` in its bytes; a flat image at another base, or a flat
user image at `0x08000000`, needs none.

The linker does not place a heap section for KR232; it defines `__heap_start`
(the end of the loaded image, aligned to 4 bytes) and `__heap_end` (the stack
limit, `0x08000000` for the current stack bounds). The full runtime's shared
family heap uses `__heap_start`..`__heap_end` (§4.3), aligning its first block to
8 bytes; a user-mode image with the full or small user runtime also gets the
shared family heap after its loaded image. A kernel image's heap therefore
sits in kernel RAM below the kernel stack, which grows down from `0x08000000`. A
user image linked at `0x08000000` has its image end at or above `__heap_end`, so
the linker heap bounds alone do not describe it; the user stack is chosen by
the kernel (the sample kernel uses `0x0FFFFFF0`).

### 8.4 The `.kr232` container

The `.kr232` executable is a 64-byte little-endian header, section payloads, a
section table and a string table. The current format is container version 1,
target id 5, kind 2 (executable), ABI version **3**, magic `K232`.

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | magic `K232` |
| 4 | 2 | container version = `1` |
| 6 | 2 | kind = `2` (executable) |
| 8 | 4 | flags: bit 0 = debug payload present |
| 12 | 4 | header size = `64` |
| 16 | 4 | entry address (absolute) |
| 20 | 2 | ABI version = `3` |
| 22 | 2 | section count |
| 24 | 2 | target id = `5` (KR232) |
| 26 | 2 | reserved = `0` |
| 28 | 4 | image base: `0` for a kernel image, `0x08000000` for a user image |
| 32 | 4 | section-table offset |
| 36 | 4 | string-table offset |
| 40 | 4 | string-table size |
| 44 | 4 | file size |
| 48 | 4 | CRC32 of the whole file with this field zeroed; `0` means absent |
| 52 | 12 | reserved (zero) |

Each 32-byte section record holds: name offset (4), type (2: `1` progbits, `8`
nobits), flags (2: bit 0 alloc, bit 1 write, bit 2 execute, bit 3 debug),
address (4), file offset (4), size (4) and alignment (2 at offset 20; the rest
reserved). The section table is followed by a NUL-terminated string table; a
record's name offset is from the string table's start.

The loader validates the header, table and every payload before it writes
anything. A container whose base is neither `0` nor `0x08000000` is refused. An
entry must lie in `[base, 0x08000000)` for a kernel image or
`[0x08000000, 0x10000000)` for a user image. A section must lie wholly in that
half of the map and its payload wholly in the file. The checksum, when present,
is verified before any section is copied. The loader then copies allocated
sections, writes the header entry into the word at `0x0100` for a base-0 kernel
image, and sets `PC` to the entry. A relocatable `.kro` object is not an image:
pass it to `krld`/`krc image`, not to `vm`.

`krc image`/`krld` write a container by default; `--flat` writes the allocated
sections at their addresses with no header. A kernel image's `image_base` is `0`;
a user image's is `0x08000000`. The container's ABI version 3 is the target ABI
version; it is distinct from the `host ABI 1` in the version tuple.

### 8.5 Flat images and `--user`

`--flat` forces the flat loader. The file is copied to `--base` (default `0`),
subject to `base + size ≤ 0x10000000` (the 256 MiB RAM). At base `0` the loader
reads the entry from the word at `0x0100`; the image must therefore include the
kernel's `0x100`–`0x1FF` region. At any other base the entry is the base itself.
The stack is still `0x08000000`; `--base` does not move it.

With `--user`, the user file is loaded at `0x08000000` by the same
container/flat decision (flat files are loaded with flat base `0x08000000`). The
kernel's `PC` is preserved and `R2` receives the user entry. A user container
with base `0` is refused with the message that the user image is based below user
RAM and must be linked with `--base=0x08000000`.

`--user` can be used with any kernel image loaded as the primary image; the
fixture `kernel.kr232` is the reference kernel. Running a user image alone (no
kernel) reaches no handler for its `SYSCALL` and stops with `trap 9 (system
call) with no kernel handler`; the debugger reports `fault: SYSCALL with no
kernel handler (vector 9)` at PC 0.

---

## 9. Calling convention and ABI

The full contract is [abi-kr232.md](../../../krc/docs/abi-kr232.md); this section
is the part a C, C++ or hand-written assembly routine needs. The compiler
implements it, and a function written in assembly that calls or is called by
compiled code must follow it.

### 9.1 Registers

| Register | Role |
| --- | --- |
| `R0` | constant 0; reads 0, writes discarded |
| `R1` | constant 1; reads 1, writes discarded |
| `R2` | argument 0; result; `this` for a member function (as argument 0) |
| `R3` | argument 1; second-operand scratch in generated code |
| `R4` | argument 2 |
| `R5` | argument 3 |
| `R6` | scratch; aggregate-return destination, loaded just before `CALL` |
| `R7` | scratch; address/relaxation scratch, indirect-call target, `SYS` call number |
| `R8` | callee-saved general register |
| `R9` | callee-saved general register |
| `R10` | callee-saved general register; `this` travels as argument 0, not here |
| `R11` | flags; `K` and `I` hardware-owned, `Z N C V T` ordinary flag state |
| `R12` | callee-saved general register; saved in the hardware trap frame |
| `R13` | frame pointer (`FP`); saved and restored by `ENTER`/`LEAVE` |
| `R14` | program counter (`PC`) |
| `R15` | stack pointer (`SP`); full-descending, 4-byte aligned, 8 recommended at a call |
| `F0`–`F3` | binary64 FP arguments and return value; caller-saved |

Callee-saved: `R8`, `R9`, `R10`, `R12`, `R13` (FP) and `R15` (SP). Caller-saved:
`R2`–`R7`, `F0`–`F3` and the flags word. `R0`/`R1` are constants, not saveable
state. `R11`'s `K`/`I` are preserved across any ordinary write; a callee that
saves and restores `R11` with a `PUSH #mask`/`POP #mask` (bit 11) preserves `K`
by construction.

The compiler allocates `R8`, `R9`, `R10`, `R12` as long-range callee-saved homes
and `R2`, `R4`, `R5` as caller-saved homes; `R3` is the second-operand scratch,
`R6`/`R7` are the value and address scratches. A caller home may be spilled to
its frame slot around a call. No register is reserved for `this`: it is argument
0 in `R2`.

### 9.2 Arguments and return values

1. `this` is argument 0 in `R2`.
2. Integer and pointer arguments go in `R2`, `R3`, `R4`, `R5` in order. Further
   arguments are pushed: argument 5 sits at `FP + 8`, the next at `FP + 12`, and
   so on. The return address is at `FP + 4` and the saved caller `FP` at `FP`.
3. Floating-point arguments go in `F0`, `F1`, `F2`, `F3` in order. A further FP
   argument is pushed in an eight-byte slot at the next stack argument position.
   The two argument files are independent: four integer/pointer arguments and
   four FP arguments can be passed without conflict.
4. A scalar or pointer result is in `R2`; an FP result is in `F0`; a
   memory-class aggregate result is written through the destination the caller
   loaded into `R6` after argument evaluation.
5. A direct call is `call rel16`, widened to `ld r7, #symbol; call r7` when the
   target is out of range (or compiled with `--far-calls`). An indirect call
   loads the target into `R7` and uses `call r7`; the register call form pushes
   the return address.
6. `SP` is 4-byte aligned and SHOULD be 8-byte aligned at a call so that an
   eight-byte `double` pushed for a variadic call stays aligned.

The caller builds arguments and aligns `SP`; the callee may use `R2`–`R5` as
outgoing argument registers for its own calls only after saving what it needs.
A handler or callee that makes a call from a misaligned `SP` still runs; the
alignment rule is a convention, not a machine check.

### 9.3 Frames

The prologue is `ENTER #frame, #mask`; the epilogue is `LEAVE #mask; RET`. A
tail call is `LEAVE #mask; JMP target`. A leaf with no locals and no saved
registers may use `push fp; mov fp, sp` and `pop fp; ret`.

```text
        higher addresses
   +----------------------+
   | caller's frame       |
   +----------------------+
   | arg 5                |  <- FP + 8     first stack argument
   | arg 6                |  <- FP + 12
   +----------------------+
   | return address       |  <- FP + 4     pushed by CALL
   +----------------------+
   | saved caller FP      |  <- FP
   +----------------------+
   | saved R9             |  (push order follows the mask)
   | locals, spills       |
   | outgoing arguments   |
   +----------------------+  <- SP
        lower addresses
```

`ENTER #frame, #mask` saves the caller's `FP` at `SP - 4`, sets `FP = SP`, pushes
the masked registers in ascending order (`R0` first, highest last) and subtracts
`frame`. `LEAVE #mask` computes `SP = FP - 4 * popcount(mask)`, pops the mask in
descending order and restores `FP` from `[SP]`, leaving `SP` pointing at the
return address. `LEAVE` does not pop the return address. The frame size is a
multiple of 4; mask bits 13, 14 and 15 are reserved (the assembler rejects
them). `ENTER`/`LEAVE` leave flags and exception state untouched.

`FP` is mandatory in every compiled function: there is no omit-frame-pointer
mode, because the unwinder and the debugger read `[FP]`. Locals are at negative
offsets from `FP`; parameters are above `FP` and are also copied to frame slots
where the compiler needs homes. The frame record for the debugger is `frame = 0`
with the return PC at `FP + 4`.

`ENTER` computes `SP` from `FP`, so a frame extended at run time by `alloca` still
unwinds. A function with a landing pad reserves an 8-byte EH scratch slot in its
frame to hold the exception object and typeinfo (§9.7).

### 9.4 Aggregates

Every aggregate is memory class regardless of size; there is no register-class
aggregate and no size threshold. A by-value aggregate argument travels as a
hidden pointer naming the parameter object and consumes one integer argument
word (`R2`–`R5` in order, or a stack slot past the fourth):

- The caller builds the parameter object once. An lvalue argument is
  copy-constructed into it; a prvalue is materialised directly into it (C++17
  elision).
- The callee owns the object for its body, works on it in place, and calls its
  destructor at exit, normal or during unwinding. The caller's source object is
  untouched.
- The object is built and copied **size-exactly**: whole 4-byte words, then a
  2-byte halfword and a byte for the tail. A three-byte record moves three bytes,
  not four.

An aggregate return destination is loaded into `R6` by the caller after
argument evaluation, so an argument that itself returns an aggregate cannot
overwrite it and `R2`–`R5` remain argument registers. The callee copies the
result to that address size-exactly. `R6` is ordinary caller-saved scratch at
all other times.

### 9.5 Variadic calls

A variadic or unprototyped call passes every argument in an **eight-byte** stack
slot, whatever its type: the first at `FP + 8`, argument index `i` at
`FP + 8 + 8i`. The caller keeps `SP` 8-byte aligned and the hidden aggregate
pointer occupies a slot like any other argument. An `int` occupies the low four
bytes of its slot and a `double` all eight; the callee reads each argument at the
width its own code names, so no type tag is needed.

`va_list` is a plain `char *` at the current slot. `va_start(ap, last)` yields
`FP + 8 + 8 × named`; `va_arg(ap, T)` reads `T` from the low bytes of the slot and
advances the pointer by eight. The definitions live in
`sysroot/kr232/include/stdarg.h`.

### 9.6 Function pointers, virtual calls, vtables and RTTI

A function value is its 32-bit address. A virtual call is:

```asm
        ld      r7, [r10]       ; vptr
        ld      r7, [r7 + 4k]   ; slot k
        call    r7
```

— eight bytes for slot 0 and twelve when the displacement needs its own word.

The vtable/typeinfo layout is ADR 0025's scaled to four-byte words:

| Object | Layout |
| --- | --- |
| vptr | first word of a polymorphic object; 4 bytes |
| `_ZTV<C>` | weak global: `[typeinfo address, virtual slot 0, virtual slot 1, …]` |
| vptr value | `_ZTV<C> + 4`, so slot *k* is `vptr + 4k` and the typeinfo is at `vptr - 4` |
| `_ZTI<C>` | weak global: `[0, name address, flags, base typeinfo address]`, four words |
| `_ZTS<C>` | NUL-terminated class name |

The word at `vptr - 4` is reserved from the start and stays in place whether or
not `_ZTI` is emitted, so adding typeinfo never moves a virtual slot. `typeid`
on a polymorphic operand loads `vptr - 4`. A unit compiled with `-fno-rtti`
clears that word to zero and omits `_ZTI`/`_ZTS` for a class that no
`throw`/`catch` names; `throw`/`catch` matching still emits the typeinfo it
names.

The full runtime (`libc_full.c`) provides `__krc_dynamic_cast` together with
`malloc`, `free` and `atexit`; the minimal runtime does not, so a program using
`dynamic_cast` against the minimal runtime fails with the symbol named. Multiple
inheritance and virtual bases are not supported by the target; a single
inheritance chain is what the typeinfo walk matches.

### 9.7 Exceptions

C++ exceptions use the `.cpp_except` table design of ADR 0026/ADR 0065. The
record shape, landing-pad registers and terminal status are fixed for KR232:

**Descriptor.** `.cpp_except` is an allocated, read-only section of the object
and the image. The linker merges each object's section by name, defines
`__krc_eh_start` and `__krc_eh_end` around the merged bytes, and keeps the
section under section GC. Fields are 32-bit little-endian, 4-byte aligned;
addresses are absolute and patched by the linker. A descriptor is four header
words followed by three words per region:

| Offset | Field |
| ---: | --- |
| 0 | magic `0x48453233` (`"32EH"`) |
| 4 | `func_start`: first byte of the function |
| 8 | `func_end`: first byte after the function |
| 12 | `region_count` |
| 16 | `region_count` × { `start_pc`, `end_pc`, `landing_pad` } |

A record is `16 + 12 × region_count` bytes. A descriptor is emitted for every
function that contains an `invoke` and for no other function. `start_pc` is the
first instruction of the `invoke`, `end_pc` is inclusive and is the return
address the call leaves, and `landing_pad` is the address the unwinder enters; a
lookup matches `start_pc ≤ pc ≤ end_pc`. The record has no `frame_size` field:
the fixed `[FP]`/`[FP+4]` chain steps a frame, and the pad restores `SP` from
emitted code.

**Landing-pad entry.** The unwinder sets `FP` to the frame that owns the pad and
enters it with the exception object in `R2` (the object pointer, `header + 16`)
and its typeinfo in `R3`. KR32's `R0`/`R1` entry is not available: `R0` and `R1`
read as constants. The pad's first instructions restore `SP` before any call:

```text
SP = FP − (frame_size + 4 × popcount(ENTER mask))
```

The backend computes the frame size and `ENTER` mask for its own layout, so the
restore is emitted code (for example `ld rX, #-(delta)` then `add r15, r13,
rX`). The pad copies `R2`/`R3` into the 8-byte EH scratch slot its prologue
reserves. Only a function with a landing pad carries the slot.

**Exception object header.** The object is preceded by a 16-byte header; the
object pointer, including `R2` at entry, is `header + 16`:

| Offset from header | Word |
| ---: | --- |
| 0 | `typeinfo` |
| 4 | `destructor` |
| 8 | previous exception |
| 12 | spare |

`libc_full.c` provides `__cxa_allocate_exception`, `__cxa_free_exception`,
`__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow` and
`__krc_eh_matches`. A catch clause matches through
`__krc_eh_matches(thrown_typeinfo, &_ZTI<T>)`, which walks the single-inheritance
typeinfo chain. `__cxa_end_catch` calls the header's destructor with
`header + 16` before releasing the object; a throw or rethrow out of a handler
leaves the destructor to the handler that finally exits. A by-value handler whose
parameter copy constructor throws before the body runs enters a
compiler-generated pad that ends the old catch and calls `__krc_eh_terminate`
(exit **134**).

**Unwinder and runtime split.** `eh.s` provides `__cxa_throw`, `_Unwind_Resume`,
`__krc_eh_lookup(pc)` and the walk:

- `__cxa_throw(object, typeinfo, destructor)` writes the header at
  `object - 16`, stores its address in `__krc_current_exception`, and starts the
  walk with `R8` = the throwing function's `FP` (`R13`) and `R9` = the return
  address at `[SP]`.
- `_Unwind_Resume(exception)` continues the walk from the resume call site
  without stepping a frame: `R9` = the return address at `[SP]`, `R8` = the
  resuming function's `FP` (`R13`).
- The walk looks up the descriptor covering `R9`. On a matching region it loads
  `__krc_current_exception`, sets `R2 = header + 16` and `R3 = typeinfo`, and
  jumps to the landing pad. Otherwise it steps with `R9 = [R8 + 4]` and
  `R8 = [R8]`. When `R8` reaches 0 no frame handles the exception and the
  program exits with status **134**.
- `__krc_eh_lookup(pc)` scans the merged table and returns the landing pad or
  0.

`R8` and `R9` are the unwinder's state, not ABI inputs or outputs. A cleanup
landing pad destroys the automatic objects of its scope in reverse construction
order and continues with `_Unwind_Resume`; there is no personality routine.

`libc_full.c` references `_Unwind_Resume` and `__krc_current_exception`
unconditionally. `fileio_full.s` defines both weakly (a trap stub for
`_Unwind_Resume`, a zero word for `__krc_current_exception`) and `eh.s` defines
them strongly, so a program that never throws links `libc_full` alone and carries
no unwinder, while a program that links `eh.s` gets the real one. `__cxa_throw`
exists only in `eh.s`, so a throwing program that omits it fails at link with
`undefined symbol '__cxa_throw'`. `__krc_eh_terminate` is also weakly defined in
`fileio_full.s` (exit 134) and strongly in `libc_full.c`; a terminate pad can
therefore be named without the exception runtime.

Minimal implicit `noexcept` (ADR 0068): a destructor and a copy or move
constructor are non-throwing unless declared `noexcept(false)`, so a call to one
unwinds into a per-function pad that calls `__krc_eh_terminate` and exits 134.
A function declared `noexcept` carries the same contract; a throwing destructor
during unwinding terminates. Calls whose target is statically known are routed;
a call through a function pointer whose target is not known is not, because a
`noexcept(false)` target may legally throw.

### 9.8 Floating point ABI

`F0`–`F3` are binary64 registers, 64 bits each, all caller-saved. `FLD`/`FST`
move eight bytes; `FPUSH`/`FPOP` move eight bytes through the stack;
`FLDS`/`FSTS` exist for a binary32 format the 1.x compiler does not use.
Arithmetic is IEEE-754 binary64 with round-to-nearest-even and never traps:
overflow gives infinity, an invalid operation a quiet NaN, division by zero
infinity. `FSQRT` is correctly rounded. The one trap is a NaN or out-of-range
float↔integer conversion, which is vector 3.

The F registers are not part of the hardware trap frame. A handler that uses
floating point saves `F0`–`F3` itself, and a call does not preserve them: they
are caller-saved like `R2`–`R7`.

### 9.9 Startup, `SYS` ABI and the runtime

- `crt0.s` links the kernel startup at `0x0200`; it establishes no frame of its
  own, calls `main`, and passes the returned status to `SYS 0`. It does not set
  `SP`: the reset `SP` is already `0x08000000`, the top of kernel RAM.
- `crt0_user.s` is the user-mode startup: it calls `main` and returns the status
  through `SYSCALL 0`, since `SYS` is kernel-only.
- `SYS` is a one-byte hypercall, not an architectural trap: the call number is
  in `R7`, arguments in `R2`–`R5`, the result in `R2`, and `R7` is not preserved.
  The calls are `exit`, `write`, `read`, `time`, `debug_write` and the display,
  memory, file and sleep extensions of §10.1. User code reaches the same services
  through `SYSCALL` once a kernel exists; the sample kernel forwards the numbers
  in §7.6.
- The full runtime (`libc_full.c`) provides `malloc`, `free`, `atexit` and the
  C++ ABI helpers, so a program that allocates, registers an `atexit` function or
  calls `dynamic_cast` links against it. The minimal `libc.c` provides none of
  those; a program that needs them links the full runtime.
- `void sleep(unsigned long milliseconds)` is declared in `<stdlib.h>` as a krc
  extension (ADR 0081): milliseconds, not the POSIX seconds of `<unistd.h>`'s
  `sleep`, which is not provided. The full and minimal kernel runtimes and the
  user runtime provide it; it reaches `SYS 64` directly in kernel mode and through
  the kernel's forwarding in user mode. The host blocks, so the guest retires no
  instructions while it waits.

The C ABI has no command-line block: `main` is called with whatever is in the
argument registers (zero at reset; the user entry in `R2` for the sample
kernel's `IRET`), and the full runtime's `argc`/`argv` helpers return `0`/`-1`.
Use `int main(void)`. Guest words after `--` are not delivered.

---

## 10. Host services, console and display

The machine has three layers of service:

- **`SYS`**, the kernel-mode hypercall, reaches the emulator's host services:
  display streams, the memory move, the sandboxed filesystem and sleep.
- **Device pages** at `0xFFF00000` give a program the timer, debug serial
  console, framebuffer, keyboard, terminal, graphics commands, system control
  and blitter.
- **`SYSCALL`**, handled by a guest kernel, is how a user program reaches the
  same devices; the sample kernel forwards a fixed set (§10.9).

The device registers are owned by [kr232-devices.md](../kr232-devices.md). This
section is the programmer's view: which call does what, which registers exist,
and which parts of the display are available in kernel and user mode.

### 10.1 `SYS` calls

`SYS` is a one-byte instruction (`0x73`) in kernel mode. `R7` is the call
number, `R2`–`R5` the arguments and `R2` the result; `R7` is not preserved. `SYS`
is not a trap and does not change flags. A number outside the list below raises
illegal operand (vector 3); a failed call returns a negative value and the
program continues.

| `R7` | Call | Arguments (`R2`, `R3`, `R4`, `R5`) | Result |
| ---: | --- | --- | --- |
| 0 | `exit` | status (the whole 32-bit word) | never returns; the machine halts with that status |
| 1 | `write` (display) | fd `1`, address, length | bytes written, or `-1` |
| 2 | `read` (display) | fd `0`, address, length | bytes read, `0` at end of input, `-1` while the source is open with nothing typed |
| 3 | `time` | — | `R2` = low 32 bits, `R3` = high 32 bits of host seconds since the epoch |
| 4 | `debug_write` | address, length | bytes written to the host's stderr; `0`, or `-1` |
| 5 | `display` | command, block address, block byte length | status or result (§10.7) |
| 6 | `memory` | six-word request block address, block byte length `24` | byte count, or `-1` |
| 35 | `open` | path, flags | descriptor, or a negative status |
| 36 | `close` | fd | `0`, or a negative status |
| 37 | `read` (file) | fd, buffer, count | bytes, or a negative status |
| 38 | `write` (file) | fd, buffer, count | bytes, or a negative status |
| 39 | `seek` | fd, signed offset, whence (`0` begin, `1` current, `2` end) | position, or a negative status |
| 52 | `unlink` | path | `0`, or a negative status |
| 53 | `rename` | from, to | `0`, or a negative status |
| 54 | `stat` | path, buffer, capacity (≥ 16) | `0` and a 16-byte block, or a negative status |
| 55 | `truncate` | path, length | `0`, or a negative status |
| 56 | `getcwd` | buffer, capacity | length (NUL included in the buffer), or a negative status |
| 57 | `chdir` | path | `0`, or a negative status |
| 64 | `sleep` | milliseconds in `R2` | `0` after the host releases the CPU |

`write` and `read` on `SYS` are the **display** streams only: `SYS 1` accepts
descriptor `1`, and `SYS 2` accepts descriptor `0`; any other descriptor answers
`-1`. File I/O uses `SYS 37`/`38` (and the full library's `read`/`write`
dispatch on the descriptor: `0`/`1` to the display, anything else to the file
calls). Descriptors `0` and `1` are the display's standard input/output; file
descriptors start at `3`. There is no pre-opened descriptor for the debug serial
console.

A `write` copies guest bytes to the terminal page; a `read` fills guest memory
from the display's input (the line editor and key queue). `read` returns `0` at
end of input and `-1` while the source is open with nothing available, so a
caller can poll; `getchar` in the full runtime polls. `time` is the host clock,
not the machine cycle counter. `debug_write` writes the bytes directly to the
host's stderr; it is not the console page and does not appear in `--dump
display`'s `console:` section. `sleep` blocks the host for the requested
milliseconds; a debugger session can install a sleep handler that schedules the
wait instead.

`SYS 5` and `SYS 6` are the family hypercalls: `SYS 5` is the display ABI of
§10.7; `SYS 6` moves memory through the six-word block of
[memory-abi.md](../../../krcm/docs/memory-abi.md):

| Word | Field | Meaning |
| ---: | --- | --- |
| 0 | operation | `0` copy, `1` move, `2` fill |
| 1 | destination | guest address |
| 2 | source | guest address; unused by fill |
| 3 | count | byte count |
| 4 | value | fill pattern; unused by copy/move |
| 5 | element size | fill unit: 1, 2 or 4; ignored by copy/move |

The block length must be exactly 24 bytes. The operation, fill unit and both
ranges are validated before anything moves; success returns the byte count and a
refused request returns `-1` with no partial effect. Copy is `memmove`-safe.
`libc.c`, `libc_full.c` and `libc_user.c` build this block for
`memcpy`/`memmove`/`memset`; a guest that copies a frame through the library does
not touch the blitter page.

File calls use the family error values in `R2`: `0xFFFFFFFF` (-1) I/O error,
`0xFFFFFFFC` (-4) invalid argument, `0xFFFFFFFB` (-5) no space (quota). The C
library maps them to `-1` and `errno`. §10.10 gives the sandbox rules.

### 10.2 Console — page 2 (`0xFFF02000`)

The console is the **debug serial** byte stream: a polled byte transport for
kernel debugging and for the debugger's COM panel. It is not standard input or
output; stdio uses the terminal page (§10.3).

| Offset | Name | Access | Meaning |
| ---: | --- | --- | --- |
| `0x00` | `OUT` | WO | write byte bits 0–7 to the host debug stream |
| `0x04` | `IN` | RO | next input byte in bits 0–7; `0xFFFFFFFF` when empty |
| `0x08` | `STATUS` | RO/W1C | bit 0 `RX_READY`, bit 1 `TX_READY` (always 1), bit 2 `OVERRUN` (sticky; write 1 to clear) |
| `0x3C` | `ID` | RO | `0x434F4E31` (`CON1`) |

Reading `IN` consumes one byte; an empty queue answers `0xFFFFFFFF` and changes
nothing. A zero byte is a valid byte. The host input queue holds 16 bytes; a byte
arriving while it is full is dropped and sets `OVERRUN`. `--console-input <text>`
and `--console-inputfile <path>` queue bytes into this input before the first
step; `--console-input` is verbatim, while an input file has CRLF pairs normalised
to LF. `--dump display` prints the bytes written to `OUT` as the `console:`
section (bytes at or above `0x20`, plus newline and tab; other bytes are dropped
from the dump). The terminal does **not** mirror to the
console. The console is kernel-only; a user program reaches a debug stream only
through a kernel call or by asking the kernel to write these registers.
`SYS 4` writes to host stderr directly and is separate from `OUT`.

### 10.3 Terminal — page 8 (`0xFFF08000`)

The terminal is the screen console and the machine's standard output: the host
owns the grid, cursor, palette and input queues; the guest writes characters. A
console scroll costs the guest one store. The page is a register front end over
the shared `krcm::display` text display; the presenter renders it.

| Offset | Name | Access | Reset | Meaning |
| ---: | --- | --- | ---: | --- |
| `0x00` | `DATA` | WO | — | write one character; bits 0–7 |
| `0x04` | `STATUS` | RO | — | bit 0 `READY` (always 1), bits 8–15 columns, bits 16–23 rows |
| `0x08` | `CONTROL` | RW | `1` | bit 0 cursor visible, bit 1 console hidden |
| `0x0C` | `COMMAND` | WO | — | `1` clear, `2` full reset |
| `0x10` | `COLOR` | RW | `0x07` | bits 0–3 foreground index, bits 4–7 background index |
| `0x3C` | `ID` | RO | — | `0x5445524D` (`TERM`) |

The grid is `columns = committed WIDTH / 10`, `rows = committed HEIGHT / 20`; the
default 800×600 gives 80×30. A mode change installs a new grid and homes the cursor; it also
restores the full-grid viewport. Within the active viewport, `0x0A` moves to its first column
of the next row and scrolls it at the bottom; `0x0D` moves to its first column; `0x08` moves
left one column without erasing and stops at its left edge; `0x09` advances to the next
multiple of 8 columns counted from its left edge; `0x0C` clears the viewport and homes the
cursor to its top-left cell. Other bytes below `0x20` and `0x7F` are ignored; there are no
escape sequences. Writing at the viewport's right margin wraps to its first column of the next
row, and writing at its bottom scrolls its rows.

The terminal page is a register front end over the same `krcm::display::TextDisplay` that the
`SYS 5` display ABI (§10.7) drives, so the viewport is shared state: a viewport set with
`SET_VIEWPORT` through `SYS 5` also limits terminal-page output, and the page's `COMMAND = 1`
clear (or `0x0C` form feed) clears only the active viewport. The terminal cursor position the
page exposes (`terminal_cursor_x`/`terminal_cursor_y`) is the viewport-clamped cursor, in
absolute screen cells. The default viewport is the full grid, so a program that never sets one
sees the whole terminal grid.

`COLOR` selects from a fixed 16-entry palette; a cell keeps the colours current
when it was written, and changing `COLOR` does not recolour existing cells:

| # | Colour | RGB | # | Colour | RGB |
| ---: | --- | --- | ---: | --- | --- |
| 0 | black | `0x000000` | 8 | dark grey | `0x555555` |
| 1 | blue | `0x0000AA` | 9 | light blue | `0x5555FF` |
| 2 | green | `0x00AA00` | 10 | light green | `0x55FF55` |
| 3 | cyan | `0x00AAAA` | 11 | light cyan | `0x55FFFF` |
| 4 | red | `0xAA0000` | 12 | light red | `0xFF5555` |
| 5 | magenta | `0xAA00AA` | 13 | light magenta | `0xFF55FF` |
| 6 | brown | `0xAA5500` | 14 | yellow | `0xFFFF55` |
| 7 | light grey | `0xAAAAAA` | 15 | white | `0xFFFFFF` |

`CONTROL` bit 1 hides the console: the grid keeps updating and the front end
draws nothing until it is cleared. The terminal never flips; the guest presents a
frame with `FLIP` (or `con_present`/`gfx_present`). `--display-source text`
presents this grid; `--display-source auto` presents it until a `FLIP` commits a
framebuffer. The terminal page is kernel-only; a user program writes through the
kernel's `SYSCALL 1`/`2` and the user console package (§10.9).

### 10.4 Framebuffer — page 4 (`0xFFF04000`) and the aperture

`0xFC000000`–`0xFDFFFFFF` is 32 MiB of VRAM. It is memory-like: any access
width, any alignment, any offset; off-screen regions are scratch. A pixel is a
little-endian XRGB8888 word `0x00RRGGBB` (bytes `B, G, R, 0`); the top byte is
ignored and the host presents opaque. The aperture is kernel-only.

| Offset | Name | Access | Reset | Meaning |
| ---: | --- | --- | ---: | --- |
| `0x00` | `CONTROL` | RW | `0` | bit 0 enable; other bits ignored |
| `0x04` | `WIDTH` | RW | `800` | 1..1920; a successful write sets `STRIDE = WIDTH * 4` |
| `0x08` | `HEIGHT` | RW | `600` | 1..1080 |
| `0x0C` | `STRIDE` | RW | `3200` | `WIDTH*4`..`7680`, multiple of 4 |
| `0x10` | `FORMAT` | RW | `1` | `1` = XRGB8888; nothing else accepted |
| `0x14` | `FRONT` | RW | `0` | 4-byte-aligned byte offset in the aperture |
| `0x18` | `BACK` | RW | `0x001E0000` | 4-byte-aligned byte offset in the aperture |
| `0x1C` | `STATUS` | RO/W1C | `0` | bit 0 committed enable, bit 1 `MODE_OK`, bit 2 sticky `FLIP_ERROR` (write 1 to clear) |
| `0x20` | `FLIP` | WO | — | write bit 0 to commit; reads 0 |
| `0x24` | `FRAME` | RO | `0` | committed-frame counter |
| `0x3C` | `ID` | RO | — | `0x46425231` (`FBR1`) |

`FLIP` is the only transition. Writing bit 0 validates the bundle: `WIDTH` in
1..1920, `HEIGHT` in 1..1080, `STRIDE` a multiple of 4 with `WIDTH*4 ≤ STRIDE ≤
7680`, `FORMAT = 1`, `FRONT` and `BACK` multiples of 4, and `offset +
HEIGHT*STRIDE ≤ 32 MiB` for both offsets in 64-bit arithmetic. On success the
committed frame becomes `{CONTROL.bit0, WIDTH, HEIGHT, STRIDE, FORMAT, BACK}`,
`FRONT` and `BACK` swap and `FRAME` increments. On failure `FLIP_ERROR` is set
and nothing else changes. `STATUS.MODE_OK` is computed on read from the current
registers. A flip while disabled commits `ENABLED = 0`; the frame counter and
hash still refer to the committed image.

The default `BACK` is above the default 800×600 surface (`1,920,000` bytes), so
two 800×600 surfaces fit in the first 4 MiB and the rest is scratch. Before the
first successful flip the committed frame is the reset configuration (disabled,
800×600, stride 3200, format 1, front 0). Writes never fault: an out-of-range
value leaves the register unchanged and is visible through `MODE_OK` and
`FLIP_ERROR`. A committed frame is presented at its own size; `--screenshot`
writes it as PPM. `--dump frame-hash` hashes the committed frame (§2.4).

### 10.5 Keyboard — page 6 (`0xFFF06000`)

| Offset | Name | Access | Meaning |
| ---: | --- | --- | --- |
| `0x00` | `DATA` | RO | pop one event word; `0xFFFFFFFF` when the FIFO is empty |
| `0x04` | `STATUS` | RO/W1C | bit 0 `AVAILABLE`, bit 1 `OVERRUN` (write 1 to clear), bits 8–15 count |
| `0x3C` | `ID` | RO | `0x4B424431` (`KBD1`) |

An event word is packed little-endian: bits 0–7 ASCII code (0 when the key has no
character), bits 8–15 modifiers (bit 0 shift, bit 1 control, bit 2 alt, bit 3
caps lock), bits 16–23 scancode, bits 24–31 type (`0` down, `1` up). The FIFO
holds 64 events; the 65th is dropped and sets `OVERRUN`. Reading `DATA` pops the
oldest event; an empty read returns `0xFFFFFFFF` and sets nothing. No interrupt
is raised; a guest polls `STATUS.AVAILABLE` and reads `DATA`. There is no scancode
table yet: the current keyboard path sets scancode 0, and a guest uses the ASCII
byte and modifiers.

`--keyboard-input <text>` and `--keyboard-inputfile <path>` turn text into
key-down events before the first step: one event per printable ASCII character,
scancode 0, SHIFT set for an uppercase letter and for the US-layout shift symbols
`!@#$%^&*()_+{}|:"<>?~`. An uppercase letter's ASCII byte is the unshifted
lowercase letter with SHIFT set. `\n` and `\t` become their control codes with no
modifiers; any other byte below `0x20` or above `0x7E` is skipped. A key event
from a window also carries a key-up event; scripted text is key-down only. The
pointer device is reserved and traps; keyboard is the only input device.

### 10.6 The other devices

**Timer — page 0 (`0xFFF00000`).** `CONTROL` (bit 0 enable, bit 1 periodic, bit 2
interrupt enable reserved), `RELOAD`, `COUNT`, `STATUS` (bit 0 `PENDING`, write 1
to clear), `IRQ` (reserved) and `ID` `TMR1` (`0x544D5231`). A tick is one machine
cycle. While enabled, `COUNT` decrements once per tick; at zero `PENDING` is set
and the counter reloads if periodic, otherwise stops. Writing `RELOAD` also loads
`COUNT`; `0` disables the countdown. Interrupts do not exist: `CONTROL.bit2` and
`IRQ` are inert.

**Block device — page 1 (`0xFFF01000`).** The register face of the host
filesystem: `COMMAND` (`0x00`), `FD` (`0x04`), `BUFFER` (`0x08`), `COUNT`
(`0x0C`), `RESULT` (`0x10`), `OFFSET` (`0x14`), `ID` `BLK1` (`0x424C4B31`).
Commands: 1 `READ`, 2 `WRITE`, 3 `SEEK`, 4 `CLOSE`, 5 `OPEN`, 6 `UNLINK`,
7 `RENAME`, 8 `STAT`, 9 `TRUNCATE`, 10 `GETCWD`, 11 `CHDIR`; `RESULT` carries the
byte count, 0 or a negative family error. It is the same `HostFileSystem`
implementation as `SYS 35`–`39` and `52`–`57`, so the two faces cannot disagree
(§10.10). A descriptor comes from `SYS 35`.

**Graphics commands — page 9 (`0xFFF09000`).** `COMMAND` at `0x00`, `ARG0`–`ARG7`
at `0x04`–`0x20`, `DOORBELL` at `0x24`, `STATUS` at `0x28`, `ID` `GPH1`
(`0x47504831`). Writing the doorbell executes `COMMAND` in the host. Default
target is the framebuffer `BACK` surface; `SET_SURFACE` selects an explicit
offset/width/height/stride; clip is initialised to the target and reset by
`SET_SURFACE`; rectangles are half-open.

| Op | Name | Arguments | Effect |
| ---: | --- | --- | --- |
| 1 | `SET_CLIP` | x, y, w, h | intersect clip with the target |
| 2 | — | — | reserved |
| 3 | `FILL_RECT` | x, y, w, h, colour | fill a rectangle |
| 4 | `COPY_RECT` | source offset, x, y, w, h | copy a rectangle from the aperture to the target |
| 5 | `DRAW_LINE` | x0, y0, x1, y1, colour | Bresenham, both endpoints |
| 6 | `DRAW_TEXT` | x, y, pointer, length, fg, bg | accepted, sets `ERROR`, changes no pixels (the 10×20 atlas belongs to the terminal, not the device) |
| 7 | `FLIP` | — | the framebuffer `FLIP` |
| 8 | `SET_SURFACE` | offset, width, height, stride | select the target |
| 9 | `COPY_RECT_STRIDED` | source offset, source stride, x, y, w, h | copy from another surface |
| 10 | `UPLOAD` | source address, destination offset, width, height, source stride | copy rows from guest RAM into the target; the destination offset is relative to the selected target surface (0 = its base; for the default target that is BACK) |

Rectangles are clamped to the target and clip, never rejected. `SET_SURFACE` is
rejected when width is 0 or above 1920, height 0 or above 1080, stride is not a
multiple of 4 or outside `width*4..7680`, offset is not a multiple of 4, or
`offset + height*stride` leaves the aperture. `DRAW_TEXT` is accepted and always
sets `ERROR` without reading guest memory, so its source range and length do not
affect the result. `UPLOAD` treats its destination offset as relative to the
selected target surface (so 0 starts at BACK for the default target), and
validates the source stride (`width*4` or more and a multiple of 4) and the
whole source and destination rectangles before copying; an invalid range sets
`ERROR` and changes no pixel. `COPY_RECT_STRIDED` likewise validates its source
stride and whole source rectangle against the aperture before allocating its
scratch buffer or reading a byte. `COPY_RECT`'s `source offset` (`ARG0`) is an
absolute byte offset in the 32 MiB aperture to the source top-left; source rows
use the current target's stride, `x, y, w, h` (`ARG1`–`ARG4`) clamp to the target
and clip, and the full source span is validated before any pixel is read or
written. `COPY_RECT` copies through scratch, so overlapping source and
destination are safe; a zero width or height copies nothing and succeeds.
`UPLOAD` and `COPY_RECT_STRIDED` reject a zero width or height. An unknown opcode
sets `ERROR` and draws nothing; `ERROR` is sticky until written as 1; a
successful command leaves it alone. `DRAW_TEXT` and `UPLOAD` are the commands
that would read guest memory; in the current device `DRAW_TEXT` refuses before
reading and `UPLOAD` validates both rectangles before reading.

**System control — page 10 (`0xFFF0A000`).** `HALT` (`0x00`, write any value to
halt with status 0), `RESET` (`0x04`, write any value to request a machine
reset), `CYCLE_LO` (`0x08`), `CYCLE_HI` (`0x0C`), `ID` `SYS1` (`0x53595331`).
`CYCLE_LO` is the same low word `RDCYCLE` writes to `R2`; `CYCLE_HI` is the high
word. `HALT` is the same stop as the instruction; `SYS 0` is the way to stop
with a status. `RESET` reloads registers, filesystem state and `PC` from the reset
word; the device pages are not re-initialised by that path in the current
emulator (§16).

**Blitter — page 11 (`0xFFF0B000`).** `SRC` (`0x00`), `DST` (`0x04`), `LEN`
(`0x08`), `VALUE` (`0x0C`), `CONTROL` (`0x10`), `STATUS` (`0x14`), `ID` `BLT1`
(`0x424C5431`). `CONTROL` bit 0 starts, bit 1 selects fill (0 copy, 1 fill), bits
2–3 select the unit (`0` = 1, `1` = 2, `2` = 4 bytes; `3` reserved); the
operation completes before the store returns. Starting clears `DONE`/`ERROR`;
success sets `DONE`; a rejected descriptor sets `ERROR` and moves nothing; either
is write-1-to-clear. Copy has `memmove` semantics. Fill repeats the low unit
bytes of `VALUE`; a trailing partial unit takes its low bytes. `LEN = 0` is a
successful no-op. The descriptor range test accepts `0x00000100`–`0xFBFFFFFF`
or the aperture; it does not itself prove every byte is backed, so a copy that
reaches the unbacked gap (`0x10000000`–`0xFBFFFFFF`) sets `ERROR` and may stop
after moving some bytes. Keep a descriptor inside real RAM or the aperture when
the command must be atomic. The blitter is kernel-only; user mode uses
`SYSCALL 25`/`26` (§10.9), which validate user RAM before programming it.

**Reserved pages.** Page 3 (interrupt router), page 5 (serial tty), page 7
(pointer) and pages 12–239 have no device: any access, including the `ID` read at
`0x3C`, raises address error. Every populated page has its `ID` at `0x3C`.
Reserved registers on a populated page read as zero and ignore writes; a read of
an undefined offset on a populated page is an address error.

### 10.7 Display ABI v7 and `<krc/display.h>`

The common guest display API lives in `<krc/display.h>` and is shared with
kr216/kr32; [display-abi.md](../../../krcm/docs/display-abi.md) owns its command
semantics. Its KR232 binding is **`SYS 5`**: `R2` is the command and then the
result, `R3` is the guest address of the canonical 32-bit word block, and `R4`
is the block's byte length. A block of the wrong length, a bad pointer or a bad
argument is `-1`. No-block commands (`CLEAR`, `GET_KEY`, `CLEAR_TO_EOL` and
`RESET_VIEWPORT`) ignore `R3`/`R4`. The command set is version 7; the default
full-grid viewport keeps the version-3 behaviour.

| Command | # | Block words | In / out |
| --- | ---: | ---: | --- |
| `INFO` | 0 | 4 | out: ABI version (7), rows, cols, reserved (0) |
| `CLEAR` | 1 | 0 | — |
| `SET_COLOR` | 2 | 2 | in: foreground, background (XRGB8888) |
| `GET_COLOR` | 3 | 2 | out: foreground, background |
| `PUT_CHAR` | 4 | 1 | in: cell code (0–`0xFFFF`) |
| `PUT_STRING` | 5 | 2 | in: guest address, byte count |
| `CURSOR` | 6 | 3 | in: viewport-relative row, column, visible (0/1) |
| `READ_LINE` | 7 | 2 | in: buffer address, capacity; out: length or status |
| `GET_KEY` | 8 | 0 | out: key code or status |
| `GET_CLICK` | 9 | 3 | out: row, column, button mask |
| `SET_GRID` | 10 | 3 | in: rows, cols, locked (0/1) |
| `CLEAR_CELLS` | 11 | 1 | in: count |
| `CLEAR_TO_EOL` | 12 | 0 | — |
| `GET_CURSOR` | 13 | 3 | out: viewport-relative row, column, visible (0/1) |
| `READ_LINE_PREFILL` | 14 | 3 | in: buffer address, capacity, prefill address (0 = none); out: length or status |
| `SET_VIEWPORT` | 15 | 4 | in: row, col, rows, cols (absolute screen cells) |
| `GET_VIEWPORT` | 16 | 4 | out: row, col, rows, cols |
| `RESET_VIEWPORT` | 17 | 0 | — |
| `CHANGE_COLOR_BG` | 18 | 5 | in: row, col, rows, cols, colour |
| `CHANGE_COLOR_FG` | 19 | 5 | in: row, col, rows, cols, colour |

Statuses are `0` (`OK`), `-1` (`BAD_ARGUMENT`), `-2` (`NOT_READY`), `-3`
(`UNKNOWN_COMMAND`), `-4` (`END_OF_INPUT`, for `READ_LINE*`/`GET_KEY` only) and
`-5` (`GRID_FIXED`, for `SET_GRID`). `READ_LINE`/`GET_KEY` are polled: `-2`
means "nothing yet, call again", `-4` means the input source is closed and
nothing more will arrive. Closing the input source completes a non-empty line
draft first, then delivers `-4`. The line editor echoes and edits in the host
(`display-abi.md` §6.10); the guest only receives completed lines. `GET_CLICK`
returns `-2` while the click queue is empty and is not closed by `-4`; buttons
are left 1, right 2, middle 4.

Version 4 adds the absolute viewport (`display-abi.md` §6.17–§6.20). `SET_VIEWPORT`
(15) takes the four words `row, col, rows, cols` in absolute 0-based screen cells;
`GET_VIEWPORT` (16) writes the same four words out; `RESET_VIEWPORT` (17) has no block
and restores the full grid. The rectangle must be non-empty and wholly inside the grid,
otherwise the answer is `-1` and nothing changes. Re-applying the active rectangle is a
no-op; a different valid rectangle cancels an active line editor and keeps the cursor's
viewport-relative row/column, clamping only to the new extents. `CLEAR`, erase, text
output (wrap, scroll, Backspace/Tab/CR/LF), `CURSOR` validation and the line editor's
row width are viewport-local; cursor coordinates are viewport-relative, while click
coordinates stay absolute screen cells; `INFO` still reports the full grid, and
`GET_KEY`, the input queues and `SET_COLOR`/`GET_COLOR` are unaffected. The viewport is
shared with the terminal page (§10.3): the page's output, clear and cursor follow it,
and a committed mode change restores the full-grid viewport.

Version 5 adds range colour (`display-abi.md` §6.21). `CHANGE_COLOR_BG` (18) and
`CHANGE_COLOR_FG` (19) carry five words: `row, col, rows, cols, colour`. The rectangle
is an absolute grid rectangle; the active viewport is ignored and only the full grid
clips it (parts outside the grid are ignored and the call still answers `0`). Every
cell in the clipped rectangle changes, blank cells included, keeping its code and the
other colour: `CHANGE_COLOR_BG` changes only the background and `CHANGE_COLOR_FG` only
the foreground. A zero rows or cols, or a rectangle wholly outside the grid, is a
success no-op. `row`, `col`, `rows` and `cols` are 16-bit quantities in every binding,
so a canonical word above `0xFFFF` is `-1`; the 32-bit colour is stored verbatim. The
cursor, line editor, viewport, current colours and input queues are unchanged.

Version 6 makes cursor coordinates viewport-relative (`display-abi.md` §6.6, §6.15).
`CURSOR` row/column are relative to the active viewport's top-left and must be below
`viewport.rows`/`viewport.cols`; `GET_CURSOR` returns those relative values. Moving,
resetting or resizing the viewport preserves the relative cursor cell and clamps only
when the new viewport is too small. Viewport and range-colour rectangles and click
coordinates remain absolute.

Version 7 makes `CLEAR` cancel an active line editor and home the cursor to the active
viewport's top-left `(0, 0)` cell. It still clears only the viewport and leaves cursor
visibility, input queues and cells outside the viewport unchanged.

The C wrappers (`display_clear`, `display_rows`, `display_cols`,
`display_get_grid`, `display_set_grid`, `display_set_viewport`, `display_get_viewport`,
`display_reset_viewport`, `display_set_color`, `display_get_color`,
`display_change_color_bg`, `display_change_color_fg`, `display_putc`, `display_puts`,
`display_cursor`, `display_get_cursor`, `display_clear_cells`, `display_clear_to_eol`,
`display_read_line`, `display_get_key`, `display_get_click`) are
in `display.c` over `display_call.s` (`__krc_display`, `ld r7, #5; sys`). The guest
struct `display_viewport { uint16_t row, col, rows, cols; }` is in `<krc/display.h>`;
the four viewport fields are 16-bit quantities in every binding. The range-colour
wrappers take `const struct display_viewport *range` and `uint32_t color`; a `NULL`
range is `DISPLAY_BAD_ARGUMENT`. `SYS 5` is kernel-only:
`<krc/display.h>` is the kernel-mode API. A user-mode program uses the
`<kr232/cons.h>`, `<kr232/gfx.h>` and `<kr232/input.h>` packages and their
`SYSCALL` numbers (§10.9); the sample kernel does not forward call 5. No in-tree
kr232 front end enables the fixed-grid policy, so `-5` appears only on a host
that opts into it. `--display-input` feeds the line editor and key queue;
`--keyboard-input` feeds the keyboard page; a window forwards keys, text and cell
clicks to the same queues.

### 10.8 Packages

The shipped headers are the ones staged in the sysroot; their current surface is
narrower than the planning sketch in `kr232-devices.md` §11. Use these
declarations:

| Header | API | Kernel-mode implementation | User-mode implementation |
| --- | --- | --- | --- |
| `<kr232/cons.h>` | `void cons_putc(int)`, `void cons_puts(const char*)`, `int cons_getc(void)` | `cons.c`: writes terminal page; `cons_getc` returns `-1` (no kernel-mode display-input register) | `cons_user.c`: `SYSCALL 1`/`2`; `cons_getc` polls until a byte or end of input |
| `<kr232/fb.h>` | `unsigned fb_width(void)`, `fb_height`, `fb_stride`; `void fb_flip(void)` | `gfx.c`: reads page 4; `fb_flip` writes `FLIP` | `fb_user.c`: caches mode from `SYSCALL 22`; `fb_flip` is `SYSCALL 17` |
| `<kr232/gfx.h>` | `KR232_COLOR(r,g,b)`; `gfx_set_colour`, `gfx_clear`, `gfx_fill_rect`, `gfx_present`; `gfx_copy_rect`, `gfx_draw_line`, `gfx_draw_text`, `gfx_upload` | `gfx.c`: `gfx_clear`/`gfx_fill_rect` are guest pixel loops into `BACK`; the other commands use page 9; `gfx_present` is `FLIP` | `gfx_user.c`: `SYSCALL 16`–`21`; fill is one host command; `gfx_present` is `FLIP` |
| `<kr232/input.h>` | `unsigned input_next(void)`, `unsigned input_pending(void)`; `KR232_NO_EVENT` is `0xFFFFFFFF` | `input.c`: reads page 6 `DATA`/`STATUS` | `input_user.c`: `SYSCALL 23`/`24` |

`gfx_present`/`fb_flip` only flip the framebuffer; they do not copy an
off-screen surface. A kernel-mode program that paints pixels writes the aperture
directly or calls `gfx.c`'s loops; a user-mode program gets the host `FILL_RECT`
through `gfx_user.c`. `gfx_draw_text` reaches `DRAW_TEXT`, which always answers
`STATUS.ERROR` (bit 0) and draws nothing; use the terminal for text.
`gfx_copy_rect`, `gfx_draw_line`, `gfx_draw_text` and `gfx_upload` return the
device's `STATUS` word. The user `gfx_upload` passes a guest pointer; the
kernel validates the whole command block before reading its fields, and the
device validates the whole source rectangle before reading it.
The four-argument `gfx_copy_rect` wrapper uses aperture byte offset 0 as its
source; SYSCALL 18 accepts the full `{source offset, x, y, w, h}` block.

Kernel-mode programs link the kernel sources (`cons.c`, `gfx.c`, `input.c`,
`display.c` + `display_call.s`); user-mode programs link the `.kro` objects in
`kr232/lib` (`cons_user`, `gfx_user`, `fb_user`, `input_user`, `syscall6`) plus
the user startup and runtime. A program that mixes a kernel-mode source with a
user package gets a `SYSCALL` path it cannot service; the debugger's default
source build links the user packages, which is why a kernel-mode `cons_puts`
program loaded through `dbg` links against `cons_user` and traps if run without
a kernel.

### 10.9 User-mode protocol

A user program reaches a device only through the kernel. The sample kernel
handles these `SYSCALL` numbers (the register layout is `R7` = number, arguments
in `R2`–`R5`, result in `R2`; the kernel answers `-1` for a refused argument and
`-2` for an unknown number):

| Number | Call | Arguments | Result |
| ---: | --- | --- | --- |
| 0 | `exit` | status | never returns |
| 1 | `write` | user address, length | bytes written, or `-1` |
| 2 | `read` | user address, length | bytes, `0` at end of input, `-1` while waiting |
| 6 | `memory` | six-word block, 24 | byte count or `-1` |
| 16 | `gfx_fill_rect` | x, y, w, h, colour | graphics `STATUS` |
| 17 | `gfx_flip` | — | graphics `STATUS` |
| 18 | `gfx_copy_rect` | pointer to `{source offset, x, y, w, h}` | graphics `STATUS` |
| 19 | `gfx_draw_line` | pointer to `{x0, y0, x1, y1, colour}` | graphics `STATUS` |
| 20 | `gfx_draw_text` | pointer to `{x, y, pointer, length, fg, bg}` | graphics `STATUS` |
| 21 | `gfx_upload` | pointer to `{source, surface offset, w, h, source stride}` | graphics `STATUS` |
| 22 | `fb_info` | pointer to three words receiving width, height, stride | `0`, or `-1` |
| 23 | `input_next` | — | keyboard event or `0xFFFFFFFF` |
| 24 | `input_pending` | — | queued event count |
| 25 | `blit_copy` | destination, source, length | blitter `STATUS` |
| 26 | `blit_fill` | destination, value, length, unit (1, 2 or 4) | blitter `STATUS` |
| 35–39, 52–57 | file calls | as `SYS` | as `SYS` |
| 64 | `sleep` | milliseconds | `0` |

The kernel's user range is `0x08000000`–`0x10000000` (exclusive): `user_high` in
`kernel.s` is `0x10000000`, one past ADR 0083's last user byte `0x0FFFFFFF`.
A pointer into the unbacked gap above user RAM, a block that starts above
`user_high`, or a block whose end passes it (including a 32-bit wrap) is refused
with `-1` before any access.
The Q3 review decision (2026-12-27) set `user_high` to `0x10000000`, matching
ADR 0083's user-RAM top; the aperture/device map and ADR are unchanged. The old
`0xFC000000` bound and the lower-bound-only command-block checks are gone.
`write` and `read` validate the whole data range (including a wrapping sum)
before touching it; `memory` validates the block and both ranges;
`blit_copy`/`blit_fill` validate both ranges before programming the blitter and
return the blitter's `STATUS` (`DONE` or `ERROR`); `gfx_*` return the graphics
`STATUS`. The command-block calls (`copy_rect`, `draw_line`, `draw_text`,
`upload`, `fb_info`) validate their whole 20/24/12-byte block through
`user_range_valid` before reading or writing any field, so a block below
`user_low`, above `user_high`, straddling the upper bound or wrapping is refused
with `-1` and never reaches the device. A
`SYSCALL` number the kernel does not handle returns `-2` and resumes the caller.
The kernel uses `R8`–`R10` and relies on the user stubs to save them; see
`syscall.s`/`syscall6.s`.

`<krc/display.h>` is not reachable this way: its trampoline is `SYS 5`, which the
sample kernel does not forward. Use `cons_user`, `gfx_user`, `fb_user` and
`input_user` from user mode. `fb_back()`/`fb_front()` do not exist in user mode;
a user program cannot read VRAM.

### 10.10 Filesystem sandbox

`--fs-root <dir>` is the only writable tree; a guest path is relative to the
sandbox current directory, an absolute path is refused, and a `..` component or a
canonical result outside the root is refused. A refusal is a negative host
status, never a silent clamp. `--fs-quota <size>` caps the total bytes written
through the sandbox over its lifetime (`0` is unlimited); exceeding it answers
`-5` (no space). `--fs-read-only` refuses every write, truncate, unlink and
rename before the filesystem is touched; reads continue to work. The filesystem
state (descriptors, current directory, quota use) resets with the machine.

`open` flags: bits 0–1 access (`0` read, `1` write, `2` both), bit 2 create,
bit 3 truncate, bit 4 append. A missing file needs create; a write operation
under read-only is refused as invalid before the file is touched. Close, read,
write, seek, stat and the path calls use descriptors returned by `open`; the
first descriptor is 3. `stat` fills a 16-byte block: `size`, `mode` (`0x8000`
regular, `0x4000` directory), `modified` (host seconds) and a reserved zero word.
`getcwd` writes a NUL-terminated sandbox path (`/` at the root) and returns its
length; `chdir` changes the sandbox current directory. `dup`, `dup2`, `isatty`,
`pipe` and `fcntl` are not provided; the library's `dup`/`dup2` answer `-1`.
Errors are `-1` I/O, `-4` invalid and `-5` no space; the C library maps them to
`errno`. The page 1 block device uses the same implementation and error values.

---

## 11. Debugging and KDBG

### 11.1 The `dbg` command

`kr232 dbg <image>` opens the shared krdbg debugger in process, loads the image
and stops at `main` (or the image entry when no `main` symbol is recorded). The
`--no-stop-at-main` option starts at the entry instead. `kr232 dbg --load
<source>` builds the source first. The session options are:

| Option | Meaning |
| --- | --- |
| `--load <path>` | build and debug a C/C++/assembly source or open an image; cannot be combined with a positional image |
| `--toolchain <prefix>` | compiler prefix holding `krc`, `krld` and `share/krc/sysroot`; default: the collection beside the executable |
| `--source-root <dir>` | root for recorded source paths; default: the collection/prefix root owning the executable (`bin/`, `bin/debug/`, or an installed prefix), else the checkout root |
| `--break-line <n>` | add a line breakpoint in the first source |
| `--run <n>` | execute `n` instructions before the first render |
| `--frames <n>` | windowed: exit after `n` frames |
| `--headless` | render one debugger frame, print its hash and exit; no window opens |
| `--no-stop-at-main` | do not run to `main` at start; stop at the entry instead |
| `--print-status` | with `--headless`, print the status-bar text before the frame hash |
| `--dap` | serve the Debug Adapter Protocol on stdin/stdout instead of opening the window |
| `--http <port>` | serve the loopback HTTP debug API instead of opening the window; `0` is ephemeral |
| `--no-viewer` | with `--http`, suppress the passive output-only display/framebuffer viewer |
| `--http-allow-writes` | with `--http`, enable `POST /v1/memory/write` |

`--load <source>` builds with the VM's target (`kr232`) and the prefix's
`krc`/`krld`; the default chain is the three-tier runtime selection of §3.3. A
release or canonical collection is self-contained: `bin/kr232 dbg --load
source.cpp` looks beside itself for `krc`/`krld` and `share/krc/sysroot` and
resolves recorded paths from the collection root. A build-tree executable outside
a collection (`build/<preset>/vm/kr232/...`) has no such prefix beside it; pass
`--toolchain <collection-or-prefix>` to load a source with it. `--toolchain` and
`--source-root` override the defaults; help and `--dump-schema` print the
`--source-root` default as `collection/prefix root`. An image and `--load` together are refused
(`kr232: dbg takes an image or --load, not both`, exit `125`).

The debugger's headless smoke form is:

```powershell
& $vm dbg build\windows-msvc-debug\vm\kr232\fixtures\display-stdio.kr232 --headless --frames 1
# krdbg: settings: ... (stderr)
# frame hash F05108535F7CF6F4 1440x900
```

With `--headless --print-status`, a `status: ...` line precedes the frame hash
(for example `status: paused at 00000200`). The hashes the debugger prints are
hashes of its rendered UI frame, not the guest framebuffer hash; they are not
comparable with `vm --dump frame-hash`.

The `dbg` front end reads the session options above. The family execution and
presentation options (`--display`, `--screenshot`, `--max-steps`, `--user`,
`--fs-root`, `--console`, ...) are accepted by the shared parser but are not
forwarded to the embedded session by this front end; the debugger has its own
settings for those behaviours. In particular, `kr232 dbg --headless --screenshot
out.ppm` writes no file. §16 records the verified forwarding.

### 11.2 The debugger window

The window is the shared krdbg surface. A loaded image or built source shows a
SOURCE pane, a DISASSEMBLY pane, REGISTERS, LOCALS and GLOBALS, and tabs for the
devices the target exposes: COM1 (the debug serial console page), VIDEO (the
committed framebuffer) and DISPLAY (the terminal grid, cursor and cells).

- With the source pane focused, `F10`/`F11` step over/into one source line; the
  pane's OVER/IN/OUT buttons do the same. With the disassembly pane focused they
  step one instruction. `Shift+F11` steps out.
- Hovering a pane makes it the keyboard target. `Up`/`Down` scroll one row;
  `Page Up`/`Page Down` scroll 80% of the visible rows.
- DISPLAY renders the terminal's grid, cursor and colours. When it has guest
  focus it forwards printable keys, paste, Backspace, Tab, Enter, Left/Right,
  Escape and cell clicks; debugger function keys still work, and single-letter
  shortcuts are disabled while the terminal owns guest focus. `POP OUT` shows
  the grid at natural size. Text-window resizing follows the text-grid lock
  described in §2.8.
- COM1 is the debug serial stream (page 2), not stdio; a program that wants COM
  writes the console page. VIDEO is the committed framebuffer preview; a text
  console drawn into the framebuffer is just pixels. DISPLAY is the stdio
  terminal, not the console page.
- A breakpoint can be set on a line (`--break-line`) or at an address; stepping
  and breakpoints use KDBG line/function records when present and instruction
  stepping otherwise. The debugger's source build chain is the one in §3.3, so a
  source that calls a user package links against `cons_user` and needs a kernel
  to run past `main`.

Settings live in `%APPDATA%\krdbg\settings.json` on Windows, or
`$XDG_CONFIG_HOME/krdbg/settings.json` (default `~/.config/krdbg/settings.json`)
elsewhere; the project document beside a checkout is read-only. The
`dbg.source_roots` setting adds source roots for the next load; `cc.optimization`
selects the compiler level for the next source build (`-O2` by default). A
`--source-root` on the command line wins over the settings.

### 11.3 KDBG

Every image that carries debug data has an unallocated `.kdbg` section holding a
KDBG payload. The format is owned by [symbols.md](../../../krc/docs/symbols.md);
the KR232-relevant facts are:

- The payload header carries the KDBG magic, major 1 and minor 1 in current
  images (v1.1; v1.2 adds indirect-variable records), the target id 5 and the
  image base. The debugger rejects a payload whose target or image base does not
  match the image it was loaded with.
- Records cover sources, source lines, functions, symbols/globals, variables,
  types/members, function scopes, variable information (kind/scope/flags) and
  locations. Current KR232 images report `functions`, `symbols`, `variables`,
  `types`, `scopes` and `varinfo`; **no location (`P`) records** are emitted.
- The KR232 assembler builds the payload from directives the backend writes:
  `.debug_function`, `.debug_line`, `.debug_var`, `.debug_varinfo`,
  `.debug_scope`, `.debug_global` and `.debug_type`; a hand-written `.s` can use
  the same directives. Without a `.debug_function` a hand-written file keeps the
  assembler's fallback records (an `F` for each exported text label).
- Debug source paths are recorded relative to the build root (`--source-root`).
  Build with the repository root or the release root as that argument; the
  debugger's default source root is the collection/prefix root owning the
  executable (`bin/`, `bin/debug/`, or an installed prefix). A VM run from `bin/`
  therefore needs `--source-root <repo>` (or `dbg.source_roots`) to resolve
  repository-relative records; a tree-built `krdbg_demo` defaults to the checkout
  root. `krc --dump-symbols image` prints the records, including their source
  paths, for inspection.

The symbol coverage a debugger can show depends on the compiler level. At the
default `-O2`, small internal single-block helpers are inlined and their frames
and locals disappear; named locals keep their frame homes and recorded locals
are not promoted, so a stop in a surviving function still shows its variables.
Use `-O1` for faithful line stepping and call stacks, or `-O0` for the most
literal mapping. There is no register-location record: a value the compiler
keeps in a register has no `P` record to describe its range. The debugger's
frame record is `frame = 0`, return PC at `FP + 4`, locals below `FP`; the
adapter negates the recorded frame offset to address them. `this` is an ordinary
parameter (`R2`), and parameters/locals carry kind/scope information when the
compiler emits `varinfo`.

The kernel is debuggable like any other image: `kernel.kr232` carries KDBG line
records for `targets/kr232/kernel/kernel.s` (or `kros/kr232/kernel/kernel.s` in
the release tree). `kr232 dbg kros\kr232\images\kernel.kr232` resolves the kernel
source from the release root, and a release root is found from the executable's
`bin/` and `share/krc/sysroot/` pair. There is no KR232 BIOS or OS loader: the
debugger loads one image, or a source built for it.

### 11.4 Run-time instruments on `vm`

These options turn a `vm` run into a measurement; they do not need the debugger
window. All output is on the report stream except a trap report, which is stderr.

| Option | Output |
| --- | --- |
| `--break <addr>` | before executing the instruction at `addr`: `break at 0x...: r2=... r3=... r4=... r5=... r6=... r7=... r8=... fp=... sp=...`, then words `[r8-8]`…`[r8+16]` and `[fp-4]`…`[fp-16]`. It exits `0` at the `--break-max` hit (default 1); earlier hits continue. |
| `--watch <addr>` | `watch 0x... at pc=0x...: 0x... -> 0x...` whenever the 32-bit word at `addr` changes |
| `--watch-page <addr>` | rounds down to a 4 KiB page, snapshots its 1024 words before the first step, and prints `page 0x... at pc=0x...: old -> new` for every changed word after each step |
| `--watch-fp` | `fp 0x... -> 0x... at pc=0x...` whenever `R13` changes |
| `--trace` | keeps the last 40 instructions and prints them as `trace:` only in a trap report; it prints nothing on a normal run |
| `--symbols <path>` | labels the trap `pc`, stack frames and candidate return addresses with `function NAME 0xSTART-0xEND` lines from `krc --dump-symbols` |

The `--break` report's `[r8]` window is a convenience from the instrument's
history; under the current ABI `R8` is a callee-saved register and `R7` is the
address scratch. Read values from the registers and frame you actually know, not
from an assumed scratch register. A trap report, its stack walk and the
candidate-scan fallback are described in §2.4 and [debug-instruments.md](../debug-instruments.md).

### 11.5 DAP

`kr232 dbg --dap [<image>]` serves the Debug Adapter Protocol over stdio:
`Content-Length`-framed JSON on stdin/stdout. `--dap` owns stdout: no window, no
frame render and no status line are printed, so the stream is pure protocol;
diagnostics (including the settings load) go to stderr. A client can load an
image or source through the ordinary command line (`--load`, with `--toolchain`
if needed) or let the DAP `launch` request name `program`, `source`, `project`,
`target`, `sourceRoot`, `cwd`, `args` and `stopAtEntry`; `attach` attaches to a
program loaded on the command line. `args`/`cwd` are accepted and ignored (the
machine has no guest argument block or per-session working directory).

The endpoint supports `initialize`, `launch`/`attach`, `configurationDone`,
`setBreakpoints` (line breakpoints), `threads`, `stackTrace`, `scopes`,
`variables`, `source`, `evaluate`, `readMemory`, `continue`, `next`, `stepIn`,
`stepOut`, `disconnect` and `terminate`; unknown requests get a failed response.
`pause` cannot interrupt a synchronous `continue`, and there is no restart,
conditional/hit-count/log breakpoint, variable or memory write, disassemble,
loaded-sources or sourceReference support. `--dap` is a `dbg` session: the
embedded server is the same one the debugger tests drive through `krdbg_demo`.
[debugger/docs/dap.md](../../../debugger/docs/dap.md) has the request details and
current gaps.

The surface-2 `dbg` command takes one image or one source. The kernel-plus-user
pair (`--kr232-kernel` / `--kr232-program`) is a `krdbg_demo` harness scenario,
not a `kr232 dbg` option; `--user` is not forwarded by the `dbg` front end. For
a pair under test, run the images with `vm --user` and use the trap report, or
drive the interaction through the debugger's own project/load path if it names
both images.

---

## 12. Programming examples

The commands below use the repository paths defined in §1.4. In a release tree
replace `bin\\krc.exe`, `bin\\krld.exe`, `bin\\kr232.exe` and
`bin\\share\\krc\\sysroot` with `bin/...`, and `krc\\targets\\kr232\\runtime`
with `runtime\\kr232`; the same commands work with the release-layout trial's
prebuilt objects. Each recipe was run against the current tree; the outputs are
abridged to the lines that identify the result.

### 12.1 A kernel-mode console program

```c
/* hello.c */
#include <kr232/cons.h>

int main(void) {
    cons_puts("Hello, KR232!\n");
    return 0;
}
```

```powershell
$krc  = "$root\bin\krc.exe"; $krld = "$root\bin\krld.exe"; $vm = "$root\bin\kr232.exe"
$sys  = "$root\bin\share\krc\sysroot"; $rt = "$root\krc\targets\kr232\runtime"

& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys hello.c -o build\hello.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\crt0.s" -o build\crt0.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\cons.c" -o build\cons.o
& $krld --entry=_start build\hello.o build\crt0.o build\cons.o -o build\hello.kr232
& $vm   vm build\hello.kr232 --display null --dump display
```

```text
halted status 0 after 340 steps
transcript:
Hello, KR232!
...
display: text 800x630 hash 183592051d0532a3
```

`krc image` links the same objects (`krc image --target=kr232 --entry=_start
build\hello.o build\crt0.o build\cons.o -o build\hello.kr232`). Using `libc.c`
instead of `cons.c` gives `puts_`/`putchar_` writing the same terminal page; a
program that only uses `puts_` needs `crt0.s` + `libc.c` + program, not `cons.c`.

### 12.2 The full C runtime (`printf`, `malloc`)

```c
/* printer.c */
#include <stdio.h>

int main(void) {
    printf("Hello from the full runtime\n");
    return 0;
}
```

```powershell
& $krc  -c --target=kr232 --far-calls --source-root=$root --sysroot=$sys printer.c -o build\printer.o
& $krc  -c --target=kr232 --far-calls --source-root=$root --sysroot=$sys "$rt\libc_full.c" -o build\libc_full.o
& $krc  -c --target=kr232 --far-calls --source-root=$root --sysroot=$sys "$rt\fileio_full.s" -o build\fileio_full.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\crt0.s" -o build\crt0.o
& $krld --entry=_start build\printer.o build\crt0.o build\libc_full.o build\fileio_full.o `
        -o build\printer.kr232
& $vm   vm build\printer.kr232 --display null --dump display
```

```text
halted status 0 after 1168 steps
transcript:
Hello from the full runtime
...
```

Add `$rt\eh.s` compiled without `--far-calls` to the link for a program that
throws. For a program that also uses the `<kr232/*>` packages at the full tier,
link the far package copies under `$sys\kr232\lib\debug-runtime\far\` as the
debugger's fallback does (`--gc-sections` trims the unused ones); the narrow
`lib/*.kro` objects are for the package-only and fileio-only tiers. Section 3.3
explains why the full tier uses the far objects.

### 12.3 A user-mode program under the kernel

```c
/* user_hello.c */
#include <kr232/cons.h>

int main(void) {
    cons_puts("Hello from user mode\n");
    return 0;
}
```

```powershell
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys user_hello.c -o build\user_hello.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\crt0_user.s" -o build\crt0_user.o
& $krc  image --target=kr232 --base=0x08000000 --entry=_start `
        build\user_hello.o build\crt0_user.o `
        "$sys\kr232\lib\cons_user.kro" "$sys\kr232\lib\syscall6.kro" `
        -o build\user_hello.kr232
& $vm   vm build\windows-msvc-debug\vm\kr232\fixtures\kernel.kr232 `
        --user build\user_hello.kr232 --display null --dump display --max-steps 200000
```

```text
halted status 0 after 1928 steps
transcript:
Hello from user mode
...
```

The user image is linked at `0x08000000`; the kernel is a separate image
(`kernel.kr232`; build it from `targets/kr232/kernel/kernel.s` or use the
release tree's `kros/kr232/images/kernel.kr232`). `cons_user.kro` calls
`SYSCALL 1`/`2`; `syscall6.kro` provides `__kr232_syscall6`. A user program that
writes files or uses `gfx_user` adds the other user `.kro` objects; a user
program that uses `printf` or `malloc` has no user-mode library to call.

The shipped `krc/targets/kr232/examples/mandelbrot.cpp` uses this user tier. It
renders pixels into a user-RAM buffer, copies them to the framebuffer's back
surface with the user `gfx_upload` command, presents with `gfx_present` (one
`FLIP`), and uses `cons_puts`/`cons_getc` for the prompt and `q` input. It never
touches the aperture or MMIO pages and does not use the kernel-only
`<krc/display.h>` `SYS 5` binding. In a v2 project select Runtime = User
runtime, Boot = minimal kernel, and libraries `cons`, `fb`, `gfx` and
`syscall6` (`input` optional; `display` is kernel-only); Build & Debug loads
the kernel/user pair. The kernel installs vector 9 and the vector table before
entering the user image, so the vector table is not part of the program.

### 12.4 Drawing into the framebuffer

```c
/* paint.c */
#include <kr232/fb.h>
#include <kr232/gfx.h>

int main(void) {
    gfx_set_colour(KR232_COLOR(0, 128, 255));
    gfx_fill_rect(100, 100, 200, 150);
    gfx_present();
    return 0;
}
```

```powershell
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys paint.c -o build\paint.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\gfx.c" -o build\gfx.o
& $krld --entry=_start build\paint.o build\crt0.o build\gfx.o -o build\paint.kr232
& $vm   vm build\paint.kr232 --display null --dump frame-hash --max-steps 5000000
```

```text
halted status 0 after 1052020 steps
frame eae557f5dc7928a5
display: framebuffer 800x600 hash 102e6c574fad3e77
```

`gfx.c`'s `gfx_fill_rect` is a guest pixel loop (30,000 pixels here); a full
800×600 `gfx_clear` is about 15 million steps in kernel mode. The user-mode
`gfx_user.kro` submits the same fill as one host command (`SYSCALL 16`), which is
faster but needs a kernel. `gfx_present` is a flip; use `--screenshot` to save the
presented frame, and `--display-source framebuffer` to present it at its own size.

### 12.5 A throwing C++ program

```powershell
& $krc  -c --target=kr232 --far-calls --source-root=$root --sysroot=$sys `
        vm\kr232\examples\throwtest.cpp -o build\throwtest.o
& $krc  -c --target=kr232 --far-calls --source-root=$root --sysroot=$sys "$rt\libc_full.c" -o build\libc_full.o
& $krc  -c --target=kr232 --far-calls --source-root=$root --sysroot=$sys "$rt\fileio_full.s" -o build\fileio_full.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\crt0.s" -o build\crt0.o
& $krc  -c --target=kr232 --source-root=$root --sysroot=$sys "$rt\eh.s" -o build\eh.o
& $krld --entry=_start build\throwtest.o build\crt0.o build\libc_full.o `
        build\fileio_full.o build\eh.o -o build\throwtest.kr232
& $vm   vm build\throwtest.kr232 --display null --dump display --max-steps 5000000
```

The output is the constructor/destructor trace in reverse destruction order
followed by `Caught exception (Gig=0)` and `D:Boom ...`, then `halted status 0`.
`vm\kr232\examples\throwtest.cpp` is the in-tree source; `bad_alloc` or an
uncaught exception exits with status 134, and a throwing program linked without
`eh.o` fails at link with `undefined symbol '__cxa_throw'`.

### 12.6 A small assembly program

```asm
; exit42.s -- return 42 through SYS 0
.globl _start
.text
_start:
    ld      r7, #0
    ld      r2, #42
    sys
```

```powershell
& $krc  -c --target=kr232 exit42.s -o build\exit42.o
& $krc  image --target=kr232 --flat --base=0x08000000 --entry=_start build\exit42.o -o build\exit42.bin
& $vm   vm build\exit42.bin --base 0x08000000 --display null
```

The run prints `halted status 42` and the process exits `42`. The object also
assembles with `krld` (`--target=kr232` is needed for `.s` inputs to `krld`).
`kr232 dis build\exit42.bin` shows the three instructions; `kr232 dis` on a
container lists only its executable sections.

### 12.7 Debugging a source

```powershell
# Build and open a source with the default toolchain, headless, one frame.
& $vm dbg --load vm\kr232\examples\squares.c --headless --frames 1
# Or open an image and stop at `main`.
& $vm dbg build\windows-msvc-debug\vm\kr232\fixtures\display-stdio.kr232 --headless --frames 1
# DAP on stdio (a client drives the protocol; --dap owns stdout).
& $vm dbg build\windows-msvc-debug\vm\kr232\fixtures\display-stdio.kr232 --dap
```

`vm\kr232\examples\balanced-tree.cpp`, `formtest.cpp`, `counter.c`, `squares.c`
and `letters.c` load from source in the debugger; `balanced-tree.cpp` exercises
the full-runtime fallback. `mandelbrot.cpp` is a kernel-mode drawing program that
needs `gfx.c`, the display package and `input.c` linked by hand; the debugger's
default source link (user packages) is not its recipe. The release tree's
`examples/README.md` records the portable set and the current `pending/` list.

---

## 13. Instruction reference

### 13.1 Legend

| Symbol | Meaning |
| --- | --- |
| `Rd`, `Rs`, `Ra`, `Rb` | general registers `R0`–`R15`; the disassembler prints `r12`, `fp` (`R13`), `pc` (`R14`), `sp` (`R15`) |
| `Fd`, `Fs` | FP registers `F0`–`F3` |
| `x` | `Rs` or an immediate, per the operand form |
| `disp`, `d8`, `d16`, `d32`, `rel9`, `rel16` | signed displacements or branch distances |
| `ea` | effective address |
| `mask16` | 16-bit register mask; bit *n* selects `R`*n* |
| **Flags** | flags written; `—` means none; flags not listed keep their value |
| **Faults** | traps the instruction can raise (§7): `#UD` = illegal instruction (vector 2), `#DIV0` = illegal operand via division by zero (vector 3), `#BRK` = vector 1, `#SC` = vector 9, protection (vector 8), address error (vector 4) |

Instruction mnemonics below are the disassembler's spelling. The assembler
accepts these forms and the aliases named in the text; the compiler emits the
shortest form it has. Encodings are little-endian, and the instruction length is
fixed by the first byte (apart from the extension words of the `F0`/`F4`/`FA`
operands). Reserved opcodes and the reserved fields named in each class raise
`#UD`; §16 lists the reserved cases the emulator does not enforce.

### 13.2 Short class

| First byte | Instruction | Effect | Flags |
| --- | --- | --- | --- |
| `0x00`–`0x0F` | `push Rd` | `SP -= 4; [SP] = R`*d*; short form of `push #(1 << Rd)` | — |
| `0x10`–`0x1F` | `pop Rd` | `Rd = [SP]; SP += 4`; short form of `pop #(1 << Rd)` | — |
| `0x20`–`0x2F` | `inc Rd` | `Rd += 1` | `Z N` (emulator; see below) |
| `0x30`–`0x3F` | `dec Rd` | `Rd -= 1` | `Z N` (emulator; see below) |
| `0x40`–`0x4F` | `call Rd` | push `PC + 1`; `PC = Rd` | — |
| `0x70` | `ret` | `PC = [SP]; SP += 4` | — |
| `0x71` | `nop` | nothing | — |
| `0x72` | `brk` | raise `#BRK` (vector 1); saved `PC` is the `brk` address | — |
| `0x73` | `sys` | host hypercall (§10.1); not a trap; kernel only | — |
| `0x74` | `ei` | `I = 1`; kernel only | `I` |
| `0x75` | `di` | `I = 0`; kernel only | `I` |
| `0x76` | `halt` | stop the machine; kernel only | — |
| `0x77` | `iret` | return from a trap (§7.4); kernel only | restored |
| `0x78` | `rdcycle` | `R2 =` low 32 bits of the cycle counter; any mode | — |
| `0x79` | `syscall` | trap to the kernel (vector 9); saved `PC` is the next instruction; any mode | — |
| `0x7A`–`0x7F` | reserved | `#UD` | — |

Notes:

- `push R0` and `push R1` push the constants 0 and 1. `pop R0`/`pop R1`
  discard the popped value (the stack still moves).
- The ISA makes `push R14`, `push R15`, `pop R14` and `pop R15` illegal. The
  current decoder and assembler accept them: `push r14` encodes `0x0E`, and the
  short `pop` rows write `PC`/`SP` through the ordinary register path. Do not
  rely on these forms.
- `inc`/`dec` update only `Z` and `N` in the current emulator; `C` and `V` are
  left unchanged. The ISA defines them as `ADD Rd, #1`/`SUB Rd, #1` with `Z N C
  V`. Use `add Rd, #1`/`sub Rd, #1` where `C` or `V` matters.
- `call Rd` pushes `PC + 1` (the short form is one byte), while `call rel16` in
  the Normal class pushes `PC + 3` and `call rel9` pushes `PC + 2`.
- `sys`, `ei`, `di`, `halt` and `iret` raise protection (vector 8) in user mode;
  `syscall`, `brk` and `rdcycle` are legal in both modes.
- `brk` advances nothing: the saved `PC` is the `brk` instruction. A handler that
  wants to resume past it adds 1 to `[SP + 8]` before `IRET`.

### 13.3 Register class

Five bytes: the opcode byte followed by a 32-bit little-endian payload.

| First byte | Instruction | Encoding | Effect | Flags |
| --- | --- | --- | --- | --- |
| `0x50`–`0x5F` (`0101 RRRR`) | `ld Rd, #imm32` | `imm32` | `Rd = imm32` | — |
| `0x60`–`0x6F` (`0110 RRRR`) | `ld Rd, [addr32]` | `addr32` | `Rd = mem32[addr32]` | — |
| `0xE0`–`0xEF` (`1110 RRRR`) | `st [addr32], Rd` | `addr32` | `mem32[addr32] = Rd` | — |

All sixteen register numbers are legal in every row. `ld`/`st` are byte-granular
and need no alignment; a load from an unmapped address faults with protection
(user mode) or address error (kernel). The assembler uses `ld Rd, #s8`/`#u8` in
the Normal class when a constant fits in eight bits and falls back to `ld Rd,
#imm32` otherwise; an arbitrary 32-bit constant takes the five-byte form. The
`F0` immediate form reaches only a sign-extended `imm16` in six bytes and is not
used for a constant load. `ld`/`mov` with `R14` as destination is not discarded
in the current emulator (§16).

### 13.4 Compact class

#### Register form (`0x80`–`0x9F`)

First byte `0x80 + op`; second byte `Ra << 4 | Rb`. `Ra` is the data register
(destination, stored value, operand or jump target); `Rb` is the second register
or base. Unary operations and `jmp` require `Rb = R0`; any other value is `#UD`.

| Op | Mnemonic | Effect | Flags |
| ---: | --- | --- | --- |
| 0 | `mov Ra, Rb` | `Ra = Rb` | — |
| 1 | `add Ra, Rb` | `Ra += Rb` | `Z N C V` |
| 2 | `addc Ra, Rb` | `Ra += Rb + C` | `Z N C V` |
| 3 | `sub Ra, Rb` | `Ra -= Rb` | `Z N C V` |
| 4 | `subb Ra, Rb` | `Ra -= Rb + C` (borrow) | `Z N C V` |
| 5 | `and Ra, Rb` | `Ra &= Rb` | `Z N`; `C = V = 0` |
| 6 | `or Ra, Rb` | `Ra \|= Rb` | `Z N`; `C = V = 0` |
| 7 | `xor Ra, Rb` | `Ra ^= Rb` | `Z N`; `C = V = 0` |
| 8 | `cmp Ra, Rb` | flags of `Ra - Rb`; no write | `Z N C V` |
| 9 | `mul Ra, Rb` | `Ra =` low word of `Ra * Rb` | `Z N` (emulator; see below) |
| 10 | `mulh Ra, Rb` | `Ra =` high word of the product | `Z N` (emulator; see below) |
| 11 | `shl Ra, Rb` | `Ra <<= (Rb & 31)` | `Z N C`; `V = 0` |
| 12 | `shr Ra, Rb` | `Ra >>= (Rb & 31)`, zero fill | `Z N C`; `V = 0` |
| 13 | `sar Ra, Rb` | `Ra` arithmetic-shifted by `Rb & 31` | `Z N C`; `V = 0` |
| 14 | `ld Ra, [Rb]` | word load | — |
| 15 | `st [Rb], Ra` | word store | — |
| 16 | `ldbu Ra, [Rb]` | byte load, zero-extend | — |
| 17 | `ldbs Ra, [Rb]` | byte load, sign-extend | — |
| 18 | `stb [Rb], Ra` | byte store (low byte) | — |
| 19 | `ld Ra, [Rb]+` | word load, then `Rb += 4` | — |
| 20 | `st [Rb]+, Ra` | word store, then `Rb += 4` | — |
| 21 | `ldbu Ra, [Rb]+` | byte load, then `Rb += 1` | — |
| 22 | `ldbs Ra, [Rb]+` | byte load, then `Rb += 1` | — |
| 23 | `stb [Rb]+, Ra` | byte store, then `Rb += 1` | — |
| 24 | `ld Ra, -[Rb]` | `Rb -= 4`, then word load | — |
| 25 | `st -[Rb], Ra` | `Rb -= 4`, then word store | — |
| 26 | `ldbu Ra, -[Rb]` | `Rb -= 1`, then byte load | — |
| 27 | `ldbs Ra, -[Rb]` | `Rb -= 1`, then byte load | — |
| 28 | `stb -[Rb], Ra` | `Rb -= 1`, then byte store | — |
| 29 | `neg Ra` | `Ra = 0 - Ra` | `Z N C V` |
| 30 | `not Ra` | `Ra = ~Ra` | `Z N`; `C = V = 0` |
| 31 | `jmp Ra` | `PC = Ra` | — |

Notes:

- When the data and base registers are the same, the base is read before the
  data register is written: `ld R2, [R2]+` loads from the original `R2` and
  leaves `R2 + 4`.
- `mul` and `mulh` in the current emulator update only `Z`/`N`; `C` and `V` are
  left unchanged (the ISA says both are cleared). `mulh` computes the **unsigned**
  high word in both the compact and generic forms; the ISA defines `MULH` as the
  signed high word. This matters only when the high word is used.
- A shift by a register count uses the low five bits, so a count of 32 behaves
  as 0. In the current emulator a count of 0 clears `C`; the ISA says `C` is
  unchanged. `V` is always cleared on a shift.
- The word forms step by 4 and the byte forms by 1. `ldbu`/`ldbs` zero- or
  sign-extend into the 32-bit register. Loads/stores need no alignment.
- `jmp Ra` does not change flags; `R14` as a destination of the ALU/move rows is
  not discarded by the current emulator.

#### Branch form (`0xA0`–`0xBF`)

First byte `0xA0 | (cond << 1) | ((disp9 >> 8) & 1)`; second byte `disp9 & 0xFF`.
`disp9` is signed and relative to the address of the **next** instruction
(`-256..+255`). `cond` 0–13 is `Bcc` with the condition of §6; `cond = 14` is
`call rel9`: push `PC + 2` and branch; `cond = 15` is `bra rel9`.

| Condition | Mnemonic | Condition | Mnemonic |
| ---: | --- | ---: | --- |
| 0 | `beq` | 7 | `bvc` |
| 1 | `bne` | 8 | `bhi` |
| 2 | `bcs` | 9 | `bls` |
| 3 | `bcc` | 10 | `bge` |
| 4 | `bmi` | 11 | `blt` |
| 5 | `bpl` | 12 | `bgt` |
| 6 | `bvs` | 13 | `ble` |

`bra` (condition 15) is unconditional; `call` (condition 14) pushes `PC + 2`.
No branch checks alignment (instructions are byte-aligned). A conditional branch
with a false condition does not use its displacement.

### 13.5 Normal class (`0xC0`–`0xDF`)

Three bytes: `0xC0 + op`, then two payload bytes. `RRRR` is the data register
(high nibble of byte 1), `BBBB` the base register (low nibble of byte 1), `CCCC`
a condition (low nibble of byte 1), `imm8`/`d8` byte 2.

| Op | Mnemonic | Payload (bytes 1, 2) | Effect | Flags |
| ---: | --- | --- | --- | --- |
| 0 | `ld Rd, [Rb+d8]` | `RRRR BBBB`, `d8` | `Rd = mem32[Rb+d8]` | — |
| 1 | `st [Rb+d8], Rs` | `RRRR BBBB`, `d8` | `mem32[Rb+d8] = Rs` | — |
| 2 | `ldbu Rd, [Rb+d8]` | `RRRR BBBB`, `d8` | byte load, zero-extend | — |
| 3 | `ldbs Rd, [Rb+d8]` | `RRRR BBBB`, `d8` | byte load, sign-extend | — |
| 4 | `stb [Rb+d8], Rs` | `RRRR BBBB`, `d8` | byte store | — |
| 5 | `ld Rd, #s8` | `RRRR 0000`, `imm8` | `Rd = sign_extend(imm8)` | — |
| 6 | `ld Rd, #u8` | `RRRR 0000`, `imm8` | `Rd = imm8` | — |
| 7 | `add Rd, #s8` | `RRRR 0000`, `imm8` | `Rd += sign_extend(imm8)` | `Z N C V` |
| 8 | `sub Rd, #s8` | `RRRR 0000`, `imm8` | `Rd -= sign_extend(imm8)` | `Z N C V` |
| 9 | `cmp Rd, #s8` | `RRRR 0000`, `imm8` | flags of `Rd - sign_extend(imm8)` | `Z N C V` |
| 10 | `cmp Rd, #u8` | `RRRR 0000`, `imm8` | flags of `Rd - imm8` | `Z N C V` |
| 11 | `and Rd, #u8` | `RRRR 0000`, `imm8` | `Rd &= imm8` | `Z N`; `C = V = 0` |
| 12 | `or Rd, #u8` | `RRRR 0000`, `imm8` | `Rd \|= imm8` | `Z N`; `C = V = 0` |
| 13 | `xor Rd, #u8` | `RRRR 0000`, `imm8` | `Rd ^= imm8` | `Z N`; `C = V = 0` |
| 14 | `lea Rd, [Rb+d8]` | `RRRR BBBB`, `d8` | `Rd = Rb + d8` | — |
| 15 | `jmp rel16` | `rel16` (LE) | `PC = next + rel16` | — |
| 16 | `call rel16` | `rel16` (LE) | push `next`; `PC = next + rel16` | — |
| 17 | `ldbu Rd, [PC+d8]` | `RRRR 0000`, `d8` | byte load at instruction address + `d8` | — |
| 18 | `ldbs Rd, [PC+d8]` | `RRRR 0000`, `d8` | byte load, sign-extend | — |
| 19 | `setcc Rd` | `RRRR CCCC`, `0x00` | `Rd = cond ? 1 : 0`; reads flags | — |
| 20 | `shl Rd, #n` | `RRRR 0000`, `imm8` | `Rd <<= n` | `Z N C`; `V = 0` |
| 21 | `shr Rd, #n` | `RRRR 0000`, `imm8` | `Rd >>= n`, zero fill | `Z N C`; `V = 0` |
| 22 | `sar Rd, #n` | `RRRR 0000`, `imm8` | arithmetic shift | `Z N C`; `V = 0` |
| 23 | `push #mask16` | `mask16` (LE) | see §13.7 | — |
| 24 | `pop #mask16` | `mask16` (LE) | see §13.7 | — |
| 25 | `div Rd, Rb` | `RRRR BBBB`, `0x00` | `Rd = unsigned Rd / Rb` | `Z N`; `C = V = 0` |
| 26 | `divs Rd, Rb` | `RRRR BBBB`, `0x00` | `Rd = signed Rd / Rb`, toward zero | `Z N`; `C = V = 0` |
| 27 | `sxtb Rd` | `RRRR 0000`, `0x00` | sign-extend low byte | `Z N`; `C = V = 0` |
| 28 | `leave #mask16` | `mask16` (LE) | see §13.7 | — |
| 29 | `ldhu Rd, [Rb+d8]` | `RRRR BBBB`, `d8` | halfword load, zero-extend | — |
| 30 | `sth [Rb+d8], Rs` | `RRRR BBBB`, `d8` | halfword store | — |
| 31 | `ldhs Rd, [Rb+d8]` | `RRRR BBBB`, `d8` | halfword load, sign-extend | — |

Notes:

- `d8` is signed and added to the base modulo 2^32. `jmp rel16` and `call rel16`
  are relative to the address of the next instruction (`PC + 3`); range
  `-32768..+32767`. Absolute targets use `F9`; conditional compact branches use
  `Bcc rel9`.
- For `ld`/`st` with `Rb = R13` the displacement is an `FP`-relative frame
  offset; `setcc` accepts conditions 0–13 (14/15 are `#UD`).
- Immediate shift counts are 0–31; the assembler rejects 32–255. A hand-encoded
  count above 31 is decoded as `count & 31`; a count of 0 clears `C` in the
  current emulator (ISA: `C` unchanged).
- `div`/`divs` trap with vector 3 on a zero divisor and produce the quotient
  only. `divs` of `INT32_MIN` by `-1`: the Normal form raises vector 3 in the
  current emulator; the ISA says it wraps to `INT32_MIN`. The `F0` form does not
  check and leaves the result to the host's signed division. Avoid the case.
- `mask16` bits 14 and 15 are reserved by the ISA; the current emulator accepts
  them and pushes/pops `PC`/`SP` (see §16).
- `op` 0–31 are all defined; an opcode byte outside `0xC0`–`0xDF` is not part of
  this class.

### 13.6 Escape class (`0xF0`–`0xFF`)

#### `F0` — generic two-operand form

```text
F0 | op | spec1 | spec2 | [extension]        4–8 bytes
```

`spec = 0 MMM RRRR`: bit 7 reserved (must be zero), bits 6–4 mode, bits 3–0
register. Mode 1 (immediate) reserves the register field (must be zero). The
modes are those of §5.4: 0 register, 1 immediate, 2 `[Rb]`, 3 `[Rb]+`, 4
`-[Rb]`, 5 `[Rb+d8]`, 6 `[Rb+d16]`, 7 `[Rb+d32]`. Extensions follow the two
specifiers in operand order: mode 1 takes `imm16` (sign-extended); mode 5 a
`d8`; mode 6 a `d16`; mode 7 a `d32`. At most one operand may take an extension;
both is `#UD`. Absolute addressing is `[R0 + d32]` (mode 7, base 0).

| Op | Operation | Operand 1 modes | Operand 2 modes | Notes |
| ---: | --- | --- | --- | --- |
| `0x00` | `mov` | register 0 | 0, 1 | |
| `0x01` | `add` | 0 | 0, 1 | `Z N C V` |
| `0x02` | `addc` | 0 | 0, 1 | `Z N C V` |
| `0x03` | `sub` | 0 | 0, 1 | `Z N C V` |
| `0x04` | `subb` | 0 | 0, 1 | `Z N C V` |
| `0x05` | `and` | 0 | 0, 1 | `Z N`; `C = V = 0` |
| `0x06` | `or` | 0 | 0, 1 | `Z N`; `C = V = 0` |
| `0x07` | `xor` | 0 | 0, 1 | `Z N`; `C = V = 0` |
| `0x08` | `cmp` | 0 | 0, 1 | `Z N C V` |
| `0x09` | `mul` | 0 | 0 | `Z N` in the emulator |
| `0x0A` | `mulh` | 0 | 0 | unsigned high word in the emulator |
| `0x0B` | `shl` | 0 | 0, 1 | `Z N C`; `V = 0` |
| `0x0C` | `shr` | 0 | 0, 1 | `Z N C`; `V = 0` |
| `0x0D` | `sar` | 0 | 0, 1 | `Z N C`; `V = 0` |
| `0x0E` | `ld` | 0 | 2–7 | word; no flags |
| `0x0F` | `st` | 0 | 2–7 | data in spec1, address in spec2 |
| `0x10` | `ldbu` | 0 | 2–7 | zero-extend |
| `0x11` | `ldbs` | 0 | 2–7 | sign-extend |
| `0x12` | `stb` | 0 | 2–7 | low byte |
| `0x13` | `lea` | 0 | 2–7 | address; no memory access |
| `0x14` | `neg` | 0 | unused 0 | `Z N C V` |
| `0x15` | `not` | 0 | unused 0 | `Z N`; `C = V = 0` |
| `0x16` | `sxtb` | 0 | unused 0 | `Z N`; `C = V = 0` |
| `0x17` | `div` | 0 | 0 | quotient; `Z N`; `C = V = 0` |
| `0x18` | `divs` | 0 | 0 | quotient; `Z N`; `C = V = 0` |
| `0x19` | `jmp` | 0–7 | unused 0 | target |
| `0x1A` | `call` | 0–7 | unused 0 | push next; target |
| `0x1B` | `sxth` | 0 | unused 0 | halfword sign-extend; `Z N`; `C = V = 0` |
| `0x1C` | `ldhu` | 0 | 2–7 | halfword zero-extend |
| `0x1D` | `ldhs` | 0 | 2–7 | halfword sign-extend |
| `0x1E` | `sth` | 0 | 2–7 | low halfword |
| `0x1F`–`0xFF` | reserved | — | — | `#UD` |

Operand order follows the other classes: operand 1 is the data/destination
register, operand 2 the source, base or target. A store names its address first
in assembly (`st [Rb+d8], Rs`), but the encoder writes the data register into
spec1 and the address into spec2. `unused` operands are encoded as mode 0,
register 0 and ignored. For `jmp`/`call`, the generic target is a value: mode 0
is a register, mode 1 an `imm16`, and modes 2–7 compute a base-plus-displacement
value without a memory load; the dedicated memory-indirect targets are `F9` ops
2 and 3. Auto-increment/decrement on a `F0` memory operand steps by the operand
size; a `F0` `lea` is not a generated form.

#### `F1` — long integer

```text
F1 | OOOO RRRR | payload32        6 bytes
```

| Op | Instruction | `RRRR` | `payload32` |
| ---: | --- | --- | --- |
| 0 | `ldbu Rd, [addr32]` | data | address |
| 1 | `ldbs Rd, [addr32]` | data | address |
| 2 | `stb [addr32], Rd` | data | address |
| 3 | `lea Rd, [PC+d32]` | data | signed displacement from the instruction address |
| 4 | `lea Rd, [SP+d32]` | data | signed displacement from `SP` |
| 5 | `ldhu Rd, [addr32]` | data | address |
| 6 | `sth [addr32], Rd` | data | address |
| 7 | `ldhs Rd, [addr32]` | data | address |
| 8–15 | reserved | — | `#UD` |

No flags. The `lea` forms produce an address and do not access memory.

#### `F3` — FP register-register

```text
F3 | OOOO Fd Fs              2 bytes
```

| Op | Instruction | Form | Effect | Flags |
| ---: | --- | --- | --- | --- |
| 0 | `fadd Fd, Fs` | binary | `Fd = Fd + Fs` | — |
| 1 | `fsub Fd, Fs` | binary | `Fd = Fd - Fs` | — |
| 2 | `fmul Fd, Fs` | binary | `Fd = Fd * Fs` | — |
| 3 | `fdiv Fd, Fs` | binary | `Fd = Fd / Fs` | — |
| 4 | `fneg Fd` | unary | invert the sign bit | — |
| 5 | `fabs Fd` | unary | clear the sign bit | — |
| 6 | `fsqrt Fd` | unary | correctly rounded square root | — |
| 7 | `fmov Fd, Fs` | binary | `Fd = Fs` | — |
| 8 | `fcmp Fd, Fs` | binary | flags: `N = Fd < Fs`, `Z = Fd == Fs`, `V = unordered`, `C = 0` | `Z N C V` |
| 9 | `frnd Fd` | unary | round to the nearest binary32 value, widened back | — |
| 10–15 | reserved | — | `#UD` | — |

Binary ops use `Fd` as destination and left operand, `Fs` as the right operand.
Unary ops require `Fs = 0` (else `#UD`). Arithmetic is binary64 round-to-nearest-
even with no traps; an invalid operation produces a quiet NaN, and NaN payloads
and the sign of zero are not specified beyond IEEE-754. `FRND` gives strict
binary32 arithmetic on the binary64 datapath.

#### `F4` — FP load/store, 8-bit displacement

```text
F4 | OOOO Fd MM | BBBB 0000 | [d8]       3–4 bytes
```

`OOOO`: 0 `fld` (8 bytes), 1 `fst` (8 bytes), 2 `flds` (4-byte load, widen),
3 `fsts` (4-byte store, narrow); 4–15 reserved. `MM`: 00 `[Rb]`, 01 `[Rb+d8]`,
10 `[Rb]+`, 11 `-[Rb]`; the `d8` byte is present only for `MM = 01`. `BBBB` is
the base register; its low nibble is reserved (zero). `[Rb]+` adds 8 for
`fld`/`fst` and 4 for `flds`/`fsts`; `-[Rb]` subtracts the same before the
access. No flags; FP accesses need no alignment.

#### `F5` — FP conversion

```text
F5 | OOOO Fd 00 | RRRR 0000    3 bytes
```

| Op | Instruction | Meaning |
| ---: | --- | --- |
| 0 | `i2f Fd, Rb` | signed 32-bit to binary64 |
| 1 | `u2f Fd, Rb` | unsigned 32-bit to binary64 |
| 2 | `f2i Rb, Fd` | binary64 to signed 32-bit, truncating toward zero |
| 3 | `f2u Rb, Fd` | binary64 to unsigned 32-bit, truncating toward zero |
| 4–15 | reserved | `#UD` |

A NaN or out-of-range conversion raises illegal operand (vector 3). The low two
bits of the first payload byte are reserved (zero). No flags.

#### `F6` — FP push/pop

```text
F6 | OOOOOO Fd               2 bytes
```

| Op | Instruction | Effect |
| ---: | --- | --- |
| 0 | `fpush Fd` | `SP -= 8; mem64[SP] = Fd` |
| 1 | `fpop Fd` | `Fd = mem64[SP]; SP += 8` |
| 2–63 | reserved | `#UD` |

No flags. A stack fault is a protection or address fault as for other stack
accesses.

#### `F7` / `F8` / `FB` — `ENTER`

```text
F7 | frame8  | mask16          4 bytes
F8 | frame16 | mask16          5 bytes
FB | frame32 | mask16          7 bytes
```

`frame` is unsigned and must be a multiple of 4; `mask16` bits 13, 14 and 15 are
reserved. `ENTER` saves the caller's `FP`, sets `FP = SP`, pushes the masked
registers and subtracts `frame`; the exact sequence is in §13.7. No flags.

#### `F9` — wide integer and absolute control

```text
F9 | OOOO RRRR | payload32     6 bytes
```

| Op | Instruction | `RRRR` | `payload32` |
| ---: | --- | --- | --- |
| 0 | `jmp addr32` | reserved 0 | target address |
| 1 | `call addr32` | reserved 0 | target address |
| 2 | `jmp [addr32]` | reserved 0 | address of the target word |
| 3 | `call [addr32]` | reserved 0 | address of the target word |
| 4 | `lea Rd, [PC+d32]` | Rd | signed displacement from the instruction address |
| 5 | `lea Rd, [SP+d32]` | Rd | signed displacement from `SP` |
| 6 | `ld Rd, [PC+d32]` | Rd | signed displacement from the instruction address |
| 7 | `ldbu Rd, [PC+d32]` | Rd | as above, byte, zero-extend |
| 8 | `ldbs Rd, [PC+d32]` | Rd | as above, byte, sign-extend |
| 9 | `ldhu Rd, [PC+d32]` | Rd | as above, halfword, zero-extend |
| `0xA` | `add Rd, #imm32` | Rd | immediate |
| `0xB` | `sub Rd, #imm32` | Rd | immediate |
| `0xC` | `cmp Rd, #imm32` | Rd | immediate |
| `0xD` | `and Rd, #imm32` | Rd | immediate |
| `0xE` | `or Rd, #imm32` | Rd | immediate |
| `0xF` | `xor Rd, #imm32` | Rd | immediate |

Ops 0–3 have `RRRR = 0`; ops 2–3 load the target word from the payload address,
then branch. Ops 4–9 are PC-relative to the instruction address (not the next
instruction); op 5 is relative to `SP`. `CALL` pushes the next instruction
(`PC + 6`) and branches. Ops `0xA`–`0xF` have the usual ALU flags of §13.5
(`add`/`sub`/`cmp`: `Z N C V`; `and`/`or`/`xor`: `Z N`, `C = V = 0`).

#### `FA` — FP load/store, 32-bit displacement

```text
FA | OOOO Fd MM | BBBB 0000 | d32     7 bytes
```

`OOOO` is 0 `fld`, 1 `fst`, 2 `flds`, 3 `fsts`. `MM`: 00 `[Rb+d32]` with `BBBB`
the base; 01 `[PC+d32]` with `BBBB` reserved 0; 10 and 11 reserved. The
displacement is signed and relative to the instruction address in the PC form;
`d32` is always present. No flags; no alignment requirement.

#### `F2` and `FC`–`FF`

`F2` is reserved for 64- and 128-bit integer operations; `FC`–`FF` are reserved.
All raise `#UD`.

### 13.7 Semantics notes

**Memory.** Byte, halfword and word accesses are unsigned-sized; `ldbu`/`ldhu`
zero-extend and `ldbs`/`ldhs` sign-extend; stores write the low byte/halfword.
No access requires alignment. A 32-bit access crossing a mapped-range boundary
faults; there is no page boundary to split. `stb`/`sth` write the low bits, and
`st [addr], Rd` stores the full word. `lea` computes an address without checking
that it is mapped.

**Arithmetic.** `add`/`addc`/`sub`/`subb`/`cmp`/`neg` set `Z N C V`; `C` is carry
out for addition and no-borrow for subtraction/comparison. `inc`/`dec` in the
short class update only `Z`/`N` in the emulator. `mul` and `mulh` update only
`Z`/`N` in the emulator; `mulh` is unsigned high in both forms. `div`/`divs`
write the quotient, clear `C`/`V`, set `Z`/`N`, and trap vector 3 on zero. The
ISA's `MUL`/`MULH` flag rule is `C = V = 0`; the ISA's `MULH` is signed;
`divs` of `INT32_MIN / -1` wraps in the ISA while the Normal form traps and the
generic form is host-dependent. Use `add`/`sub` rather than `inc`/`dec` when
`C`/`V` are consumed.

**Logic.** `and`/`or`/`xor`/`not` set `Z`/`N` and clear `C`/`V`. `not` is a
one-operand instruction; there is no two-operand bit-field or count-leading-zero
instruction in 1.x.

**Shifts.** Counts are `x & 31`. `shl`/`shr`/`sar` set `Z`/`N`, clear `V`, and
set `C` to the last bit shifted out (`SHL`: bit `32 - n`; `SHR`/`SAR`: bit
`n - 1`). With `n = 0` the result is unchanged and `Z`/`N` are set from it; the
ISA leaves `C` unchanged, the emulator clears it. A register count is masked to
five bits; an immediate count above 31 is rejected by the assembler and behaves
as `count & 31` if hand-encoded.

**Branches and calls.** `jmp`/`call`/`bra`/`bcc` set `PC`; `call` pushes the
return address (`PC + 2` for compact, `PC + 3` for rel16, `PC + 6` for `F9`) and
then branches. `ret` pops the return address into `PC`. No branch checks
alignment. `jmp`/`call` with a register target use the value in the register;
the `F9` memory forms dereference the target word. A stack push/pop failure is a
protection or address fault, not an alignment trap.

**Mask push/pop.** `push #mask` stores one word per set bit in ascending
register order (`R0` first, `R15` last), each at `SP - 4`; the highest-numbered
register ends at the lowest address. `pop #mask` reads in descending order
(`R15` first, `R0` last), which exactly reverses a push of the same mask. Bits 0
and 1 move the constants 0 and 1; bit 11 moves the flags word and a `pop` that
restores it updates `Z N C V T` only (`K` and `I` are hardware-owned; an
explicit write also stores the reserved high bits in the emulator). Bits 14 and
15 are reserved by the ISA; the emulator does not reject them and moves
`PC`/`SP`. The instruction is atomic with respect to interrupts (none are
delivered).

**Frames.** `ENTER #frame, #mask`: `SP -= 4; [SP] = FP; FP = SP;` then
`PUSH #mask` (ascending), then `SP -= frame`. `LEAVE #mask`:
`SP = FP - 4 * popcount(mask)`; `POP #mask` (descending); `FP = [SP]; SP += 4`.
`LEAVE` does not pop the return address. A normal epilogue is `LEAVE #mask; RET`;
a tail call is `LEAVE #mask; JMP target`. Computing `SP` from `FP` lets an
`alloca`-extended frame unwind. `ENTER` is atomic with respect to interrupts; no
delivery happens inside it. `frame` is a multiple of 4; `mask` bits 13–15 are
reserved by the ISA. No flags are changed.

**System instructions.** `nop` does nothing. `ei`/`di` set/clear `I` (state
only; nothing is delivered). `halt` stops the core (kernel only). `brk` raises
vector 1 with the saved `PC` on the `brk` address. `sys` is the host hypercall
(not a trap; kernel only; unknown number -> vector 3). `syscall` traps vector 9
with the saved `PC` on the next instruction. `iret` restores the frame (kernel
only; §7.4). `rdcycle` writes the low 32 bits of the counter to `R2` and touches
no flags.

**Floating point.** `F3` arithmetic is binary64, rounded to nearest even, no
traps and no status flags; an invalid operation gives a quiet NaN whose payload
and the sign of zero are unspecified beyond IEEE-754. `fcmp` sets
`N = less`, `Z = equal`, `V = unordered`, `C = 0`; ordered comparisons are false
for NaN, so the flags test predicates through `N`/`Z`/`V`. `fld`/`fst` move eight
bytes; `flds` widens a binary32 value exactly; `fsts` narrows with round-to-
nearest-even. `fpush`/`fpop` move eight bytes through the stack. `f2i`/`f2u`
trap vector 3 on NaN or an out-of-range value; `i2f`/`u2f` convert 32-bit
integers. `frnd` rounds to binary32 precision. The integer flags are untouched
by all FP instructions except `fcmp`.

### 13.8 Verified encodings

Every word below is produced by the `krc` assembler and accepted by this
emulator; `kr232 dis` shows the same bytes and the canonical lower-case text.
The assembly column here uses the assembler's shorthand (`+6`, `#-3`); the
disassembler prints a resolved target address and hex immediates instead. The
complete encoding vectors are Appendix A of [kr232-isa.md](../kr232-isa.md), and
`node tools/check-isa.mjs` (run in `vm/kr232`) checks that Appendix A round-trips
and that the first-byte map and memory map are complete.

| Instruction | Bytes |
| --- | --- |
| `push fp` | `0D` |
| `pop fp` | `1D` |
| `ret` | `70` |
| `nop` | `71` |
| `brk` | `72` |
| `sys` | `73` |
| `ei` | `74` |
| `di` | `75` |
| `halt` | `76` |
| `iret` | `77` |
| `rdcycle` | `78` |
| `syscall` | `79` |
| `inc r2` | `22` |
| `dec r2` | `32` |
| `call r3` | `43` |
| `mov r3, r0` | `80 30` |
| `add r3, r4` | `81 34` |
| `cmp r4, r0` | `88 40` |
| `ldbu r4, [r2]` | `90 42` |
| `ld r4, [r2]+` | `93 42` |
| `jmp r3` | `9F 30` |
| `mov fp, sp` | `80 DF` |
| `neg r2` | `9D 20` |
| `not r2` | `9E 20` |
| `beq +6` | `A0 06` |
| `bra -9` | `BF F7` |
| `ld r4, [r5+0x3]` | `C0 45 03` |
| `st [r5+0x3], r4` | `C1 45 03` |
| `ldhu r4, [r5+0x2]` | `DD 45 02` |
| `sth [r5+0x2], r4` | `DE 45 02` |
| `ldhs r4, [r5+0x2]` | `DF 45 02` |
| `ld r4, #0x34` | `C6 40 34` |
| `ld r4, #-3` | `C5 40 FD` |
| `setlt r2` | `D3 2B 00` |
| `shl r2, #3` | `D4 20 03` |
| `div r2, r3` | `D9 23 00` |
| `sxtb r4` | `DB 40 00` |
| `jmp +6` | `CF 06 00` |
| `call +6` | `D0 06 00` |
| `push #0x0300` | `D7 00 03` |
| `pop #0x0300` | `D8 00 03` |
| `leave #0x0300` | `DC 00 03` |
| `ld r2, #0x1234` | `52 34 12 00 00` |
| `ld r6, [0x4000]` | `66 00 40 00 00` |
| `st [0x4000], r6` | `E6 00 40 00 00` |
| `ldbu r2, [0x4000]` | `F1 02 00 40 00 00` |
| `ldhu r2, [0x4000]` | `F1 52 00 40 00 00` |
| `lea r2, [sp+0x6]` | `F1 42 06 00 00 00` |
| `fadd f0, f1` | `F3 01` |
| `fadd f2, f3` | `F3 0B` |
| `fcmp f0, f1` | `F3 81` |
| `frnd f1` | `F3 94` |
| `fld f0, [r2+0x8]` | `F4 01 20 08` |
| `fst f1, [r2]` | `F4 14 20` |
| `fsts f1, [r2+0x4]` | `F4 35 20 04` |
| `i2f f0, r2` | `F5 00 20` |
| `f2i r2, f0` | `F5 20 20` |
| `fpush f1` | `F6 01` |
| `fpop f1` | `F6 05` |
| `enter #8, #0x0300` | `F7 08 00 03` |
| `enter #300, #0` | `F8 2C 01 00 00` |
| `enter #0x1000, #0x0100` | `FB 00 10 00 00 00 01` |
| `mov r2, r3` (generic) | `F0 00 02 03` |
| `ld r2, [r3+0x4]` (generic) | `F0 0E 02 53 04` |
| `ld r2, [r3+0x6]` (generic) | `F0 0E 02 63 06 00` |
| `ld r2, [r3+0x1234]` (generic) | `F0 0E 02 73 34 12 00 00` |
| `st [r3+0x2], r2` (generic) | `F0 0F 02 53 02` |
| `mov r2, #0x4000` (generic) | `F0 00 02 10 00 40` |
| `sxth r2` (generic) | `F0 1B 02 00` |
| `ldhu r2, [r3+0x2]` (generic) | `F0 1C 02 53 02` |
| `jmp 0x0200` | `F9 00 00 02 00 00` |
| `call 0x0200` | `F9 10 00 02 00 00` |
| `jmp [0x4000]` | `F9 20 00 40 00 00` |
| `lea r2, [pc+0x100]` | `F9 42 00 01 00 00` |
| `ld r2, [pc+0x100]` | `F9 62 00 01 00 00` |
| `add r2, #0x123456` | `F9 A2 56 34 12 00` |
| `cmp r2, #0x10000` | `F9 C2 00 00 01 00` |
| `and r2, #0xFF00` | `F9 D2 00 FF 00 00` |
| `fld f2, [r3+0x100]` (wide) | `FA 08 30 00 01 00 00` |
| `fst f1, [pc+0x40]` (wide) | `FA 15 00 40 00 00 00` |

Some notes on the vectors: `ld r4, #0x34` is the three-byte Normal form, not
the five-byte Register form; `setlt r2` is `SETcc` with condition 11; `neg`/`not`
are Compact ops 29/30 with `Rb = R0`; `div r2, r3` carries the reserved zero
third byte; `jmp +6`/`call +6` are `rel16` from the next instruction while
`jmp 0x0200`/`call 0x0200` are `F9` absolute calls; generic stores keep the data
register in specifier 1 and the address in specifier 2.

---

## 14. Source, kernel, BIOS and build layout

### 14.1 Repository map

| Path | Contents |
| --- | --- |
| `vm/kr232/src/` | host emulator: `machine.cpp`, `decoder.cpp`, `memory.cpp`, `devices.cpp`, `loader.cpp`, `frame.cpp`, `host_fs.cpp`; front end `app.cpp`, `commands.cpp`, `vm_run.cpp`, `display.cpp`, `input_encoding.cpp`; `entry.cpp`; `adapter/` (KDBG adapter for the embedded debugger) |
| `vm/kr232/include/kr232/` | core headers: `machine.h`, `decoder.h`, `memory.h`, `devices.h`, `loader.h`, `frame.h`, `version.h` |
| `vm/kr232/targets/kr232/` | guest code compiled by `krc`: `kernel/kernel.s` (the M5 test kernel); `probe.cpp` is a configure-time canary for the host/guest guard |
| `vm/kr232/tests/` | unit tests (`test_machine.cpp`, `test_decode.cpp`, `test_devices.cpp`, `test_loader.cpp`, `test_app.cpp`, ...) and assembly/C fixtures under `fixtures/` |
| `vm/kr232/cmake/` | fixture builder (`BuildKr232Fixtures.cmake`), CLI/kernel/package/drift checks, guest-toolchain lookup |
| `vm/kr232/examples/` | KR232-specific programs: `counter.c`, `squares.c`, `letters.c`, `formtest.cpp`, `balanced-tree.cpp`, `mandelbrot.cpp`, `throwtest.cpp`, `display-resize-test.cpp`, `stng/` |
| `vm/kr232/docs/` | this reference and `platform-matrix.md` |
| `vm/kr232/tools/` | `check-isa.mjs` (spec lint) and the surface-2 schema check |
| `krc/targets/kr232/runtime/` | guest runtime sources: `crt0.s`, `crt0_user.s`, `libc.c`, `libc_full.c`, `libc_user.c`, `fileio_full.s`, `eh.s`, `display.c`, `display_call.s`, `cons.c`, `cons_user.c`, `gfx.c`, `gfx_user.c`, `fb_user.c`, `input.c`, `input_user.c`, `syscall.s`, `syscall6.s` |
| `krc/sysroot/kr232/include/` | guest headers: `stdarg.h`, `bits/*`, `<kr232/cons.h>`, `gfx.h`, `fb.h`, `input.h`; common headers including `<krc/display.h>` are in `krc/sysroot/include/` |
| `krc/docs/` | `KrcKrldUserGuide.md` (current guide), `abi-kr232.md`, `object.md`, `symbols.md`, `stdlib.md`, the imported `krc-user-manual.md`, and the KDBG/ABI/codegen design record |
| `krcm/` | shared CLI model/parser/help, display service, presenter and the memory hypercall; `krcm/docs/display-abi.md`, `memory-abi.md`, `vm-cli.md`, `presenter.md` |
| `debugger/` | shared krdbg surface, embedded entry (`debugger/apps/demo/main.cpp`), `docs/KRDbgUserGuide.md`, `docs/dap.md`, adapters under each VM, tests and the DAP server |
| `scripts/` | `gate-*.ps1`/`.sh`, `release.*`, `verify-release.*`, `refresh-canonical-bins.*`, row counts |
| root `*.md` | `README.md`, `migration.md`, `cli-contract.md`, `gaps.md`, `docs/README.md`, `docs/dbg-command.md` |
| release tree | `examples/`, `runtime/`, `kros/`, `bin/`, `include/`, `lib/`, `share/krc/sysroot/`, `share/doc/kr/` (§1.2) |

The host/guest rule is enforced at configure time: a host target that names a
file under `targets/` fails the configure (`kr232_guard_host_sources`).
`KR232_LAYOUT_SELFTEST=ON` adds `targets/kr232/probe.cpp` to a host target on
purpose, so the guard's self-test proves it fires.

### 14.2 Build targets and options

`vm/kr232/CMakeLists.txt` defines:

| Target | Role |
| --- | --- |
| `kr232_core` (`kr232::core`) | machine, loader, decoder, devices, memory, frame, host filesystem, version; links `krcm::display` |
| `kr232_app` | the `krcm::app` application: options, `vm`/`dis`/`size`, the display host, input encoding; links `kr232_core` and `krcm::app` |
| `kr232_embed` | the embedded debugger entry, present when `KR_WITH_DEBUGGER=ON`; links the krdbg surface, the KR232 adapter and the platform layer |
| `kr232` | the executable: `krcm::app_entry` plus `kr232_app` (and `kr232_embed` when the debugger is on) |
| `kr232_tests` | the unit binary: machine, decoder, devices, loader, memory, fs, frame, app conformance rows |
| `kr232_fixtures` | custom target that builds the kernel and every fixture from source with the in-tree `krc` |

`KR232_WITH_PRESENTER`, `KR_WITH_DEBUGGER`, `KR232_BUILD_KERNEL`,
`KR232_WARNINGS_AS_ERRORS` and `KR232_INSTALL` are the component switches; §1.1
lists the first four. `KR232_LAYOUT_SELFTEST` is the negative guard row.
`KR232_RUNTIME_DIR`, `KR232_SYSROOT_DIR` and `KR232_PACKAGE_FIXTURE` point at the
guest sources and the package fixture; in the merged tree they default to
`krc/targets/kr232/runtime`, `krc/sysroot/kr232/include` and
`krc/tests/fixtures/c/kr232_user_packages.c`.

The fixture builder (`cmake/BuildKr232Fixtures.cmake`) compiles each fixture with
`krc -c --target kr232` and links with `krc image --target=kr232`, from the
repository root, so a fixture is rebuilt from source on a clean tree and its
recorded paths are stable. `kr232_fixture_drift` rebuilds every image and
compares it; `kr232_unit`, the `kr232_fs_*` rows, the kernel/user rows, the
CLI/schema rows and `kr232_dbg_headless` are the test surfaces. Run a subset
with:

```powershell
ctest --preset windows-msvc-debug -R "^kr232_" --output-on-failure
```

A `kr232_fixture_drift` failure that names an image is a compiler or fixture
change; a clean configure rebuilds the fixtures. `KR232_BUILD_KERNEL=OFF` skips
the fixture and kernel rows but keeps the CLI and unit rows.

### 14.3 Kernel, BIOS and the release `kros/`

KR232 has **no BIOS and no ROM**. The reset word and vectors live in RAM at
`0x0100`, the top 64 KiB is reserved and traps, and there is no firmware stage.
The only kernel in the tree is the test kernel at `vm/kr232/targets/kr232/kernel/kernel.s`
(§7.6). The release-layout trial stages it under `kros/kr232/` with
`kernel/kernel.s`, `images/kernel.kr232` and a README; `kros/README.md` states
that it is a minimal test kernel, not a full OS, and that full OS/BIOS support is
future work. `kros/kr32/` holds the KR32OS source tree and is not used by KR232.
There is no embedded OS loader or `os` command: `kr232` loads one image, or a
kernel image with `--user` and a user image.

### 14.4 Spec lint and checks

Run from `vm/kr232` (Node is the only requirement):

```sh
node tools/check-isa.mjs
```

It checks that Appendix A's encoding vectors round-trip, Appendix B covers every
first byte, Appendix C tiles the 4 GiB map, the device page rows tile their
960 KiB window, and every table is well formed. It prints one line and exits 0
on success. The CTest suite is the executable evidence: the machine, decoder,
loader, device, filesystem and app tests, the kernel/user fixtures, the
`dis`/`size`/`--dump` rows, `kr232_dbg_headless`, and the fixture drift check.
This reference does not change the row count; the gate's row table remains the
measured record.

### 14.5 Release build

`scripts/release.ps1` (Windows) / `release.sh` (Linux) configure a Release build,
install it into a staged prefix, and pack `bin/`, `include/`, `lib/` and `share/`
(the staged sysroot and contracts) into one deterministic
`kr-<version>-<platform>.zip` with `SHA256SUMS`; archives are not committed.
`scripts/verify-release.ps1`/`.sh` build twice, compare the archives byte for
byte, unpack one, run all three VMs (including their embedded debuggers
headlessly) and compile/link/run a guest with the packaged tools and sysroot.
The release-layout trial adds `examples/`, `runtime/` and `kros/` to a staged
tree; its `docs/release-layout-trial.md` records the layout and the
source-path/build findings, and `runtime/README.md` records the prebuilt-object
and rebuild recipes. Those three directories are not produced by the canonical
`scripts/release.ps1` install.

---

## 15. Known limitations and gaps

This section lists what the machine deliberately does not provide, what the
current implementation does not yet provide, and where the release-layout trial
records an open example. The living worklist is [gaps.md](../../../gaps.md); the
ISA's deferred list is §16 of [kr232-isa.md](../kr232-isa.md), and the ABI's is
"Deferred" in [abi-kr232.md](../../../krc/docs/abi-kr232.md).

### 15.1 Machine and ISA

- **No paging, no translation, no per-process isolation.** Protection is two
  range checks; user programs share `0x08000000`–`0x0FFFFFFF` and can read each
  other. There is no virtual memory, no page table and no control register.
- **No interrupts.** Vectors 5–7 have no source; `I`/`EI`/`DI` are state only.
  The timer, keyboard and graphics pages are polled. There is no interrupt
  controller, no `IMR`/`IRQ` control register and no preemption.
- **No atomics.** No `LL`/`SC`, no atomic memory operation and no fence; the
  machine is uniprocessor and 1.x defines no ordering model beyond instruction
  boundaries. Threads and TLS are absent.
- **No 64-bit integers.** `long long`, `__int64`, `intmax_t` > 32 bits and the
  `F2` escape are absent; 64-bit arithmetic is an `ADDC`/`SUBB` chain on the
  32-bit datapath. There is no 64-bit `MULHU`; `MULH` is the only high multiply.
- **No bit operations or indexed addressing.** No `CLZ`/`CTZ`/`POPCNT`, no
  bit-field instructions, no `[Rb + Ri]` mode, no scaled index. There is no
  remainder instruction; the backend synthesises it.
- **No alignment trap for code or data.** Instructions and data may be unaligned;
  a device register is the exception (must be an aligned 32-bit access).
- **No BIOS/ROM.** The top 64 KiB is reserved and traps; the reset word and
  vectors are in RAM. There is no double-fault path: a trap-frame push failure
  halts.
- **Single-step `T` is not implemented.** The bit is stored; no breakpoint trap
  is raised. See §6 and §16.
- **The generic `F0`/`F9` forms and the wide branches have no far conditional
  branch.** `Bcc` reaches ±256 bytes and `rel16` ±32 KiB; a farther conditional
  needs an inverted branch around a `JMP addr32` trampoline.

### 15.2 Devices and display

- **`DRAW_TEXT` always refuses.** The 10×20 atlas belongs to the terminal page
  and the front end; the graphics page has no guest-visible font, so
  `DRAW_TEXT` accepts the command and returns `STATUS.ERROR` with no pixels
  changed. It does not read its source or check its length; `gfx_draw_text`
  exposes that refusal.
- **`UPLOAD` validates the whole source rectangle before copying.** A source
  rectangle that leaves RAM sets `ERROR` and changes no pixel; keep both the
  source and destination rectangles valid for a successful upload.
- **No pointer, serial or interrupt devices.** Pages 3, 5 and 7 and 12–239 are
  reserved and trap, including their `ID` read. Keyboard is the only input
  device; there is no mouse/touch device from the guest's point of view.
- **Whole-frame `FLIP` only.** There is no dirty-rectangle upload channel, no
  command FIFO and no partial present; `gfx_present`/`con_present` are flips.
  `gfx_present` does not copy an off-screen surface.
- **No alpha, sound or multiple windows.** XRGB8888's top byte is ignored; there
  is no blending.
- **Kernel-mode `gfx_fill_rect`/`gfx_clear` are guest pixel loops** in
  `gfx.c` (about 15 million steps to clear 800×600); the host `FILL_RECT` path is
  used by `gfx_user.c` for user mode. The blitter moves bytes, not rectangles;
  `FILL_RECT` owns geometry.
- **Kernel-mode `input_pending` returns the queued event count** (the page 6
  `STATUS` count byte in bits 8–15), matching `SYS 24` and the user wrapper.
  `--keyboard-input` sets scancode 0; there is no scancode table.
- **The blitter's range test is not a backing test.** A descriptor that names
  the unbacked gap passes the range check and then sets `ERROR`, possibly after
  moving bytes. Validate ranges against RAM/aperture for an atomic command.
- **The sample kernel's command-block validation is complete, and its range bound
  is the true user-RAM top.** `write`, `read`, `memory` and `blit_*` validate
  their whole data ranges against `0x08000000`–`0x10000000` (exclusive; ADR 0083's
  last user byte is `0x0FFFFFFF`); `copy`/`line`/`text`/`upload`/`fb_info`
  validate the whole 20/24/12-byte command block through `user_range_valid`
  before reading or writing fields. Lower-bound, upper-bound and wrap checks are
  all applied. The blitter's own range test is still not a backing test (previous
  bullet): callers that must be atomic validate the range before programming it.
- **The package headers are narrower than the planning sketch.** The staged
  `<kr232/cons.h>`, `gfx.h`, `fb.h` and `input.h` are the shipped API (§10.8);
  `kr232-devices.md` §11's larger `gfx_surface`/`gfx_text`/`input_poll` sketch is
  not what compiles. `fb_back()`/`fb_front()` and VRAM reading do not exist in
  user mode.

### 15.3 C, C++ and runtime

- **No `long long`, no 64-bit library functions.** The profile rejects the type;
  `intmax_t`/`uintmax_t` are 32-bit; `time` returns the low 32-bit word through
  the C wrapper.
- **One FP format.** `float` is binary64 and eight bytes; `long double` is
  `double`; there is no binary32 type in the compiler's data model.
- **No multiple inheritance or virtual bases.** Single-inheritance vtables and
  the `_ZTI` walk are the supported model.
- **No threads, atomics or TLS.** There is no `<thread>`, `<atomic>`, `.tls`
  ABI or thread library.
- **`.init_array`/`.fini_array` are walked by both kernel-mode and user-mode
  startup.** Non-main constructor globals register their per-TU initializer and
  destructor there; the main unit's wrapper runs its own sequence.
- **The user runtime has no stdio or file API, but now has an allocator.**
  `libc_user.c` has `putchar_`, `puts_`, `sleep`, the memory functions and the
  shared family allocator (`malloc`/`calloc`/`realloc`/`free`/`_heapwalk`);
  `printf` and files remain kernel/full-runtime only.
- **The kernel heap has a 64 KiB stack guard band and user images have a large
  heap.** Kernel images reserve `0x07FF0000`..`0x08000000` for the kernel stack
  (`__stack_top = 0x08000000`), so the heap ends at `0x07FF0000`; user images get
  `__heap_start` at their image end through `__heap_end = __stack_limit =
  0x0FFF0000` with `__stack_top = 0x10000000`. `free` is O(1), `malloc` remains
  O(n) lowest-address first-fit, `realloc` grows/shrinks in place, and moving
  compaction is not performed (ADR 0083).
- **`dynamic_cast` needs the full runtime.** The minimal runtime (`libc.c`)
  lacks `__krc_dynamic_cast`; a `dynamic_cast` against it fails at link.
- **Exceptions need `eh.s` and a far-call link.** A throwing program linked
  without `eh.s` fails at link; uncaught exceptions and non-throwing-contract
  violations exit 134. `eh.s` is not needed for a non-throwing program.
- **No `argc`/`argv`.** `main` should be `int main(void)`; `--` guest words are
  ignored, the full runtime's `argc`/`argv` return 0/-1, and the user entry
  reaches `main` with `R2` holding the entry address (not an argument).

### 15.4 CLI and toolchain

- **No `--ram`.** Memory is fixed at 256 MiB; the option is reported n/a.
- **No `--serial-input*`, `--trace-tail`, `--trace-leave`, `--trace-sp`,
  `--trace-fault` or `--fs-disable`.** Each is reported n/a by name; `--trace`
  is a trap ring, not a per-instruction stream.
- **No `--arg` and no `--name=value`.** Guest words after `--` are ignored;
  values must be a separate argv word (`--display null`, not `--display=null`).
- **No automatic runtime link.** Every link line names its startup and library;
  the full tier needs `--far-calls` on the program and on `libc_full.c`/
  `fileio_full.s`, plus the far package copies. `krld` cannot widen a call after
  the object is written.
- **`--stats` reports only `steps`.** `instructions`, `cycles` and `traps` are
  printed as 0 by the current VM.
- **`--dump frame-hash` is not printed on a trap or breakpoint stop.** It is
  printed on the halt, budget and display-close paths; `--dump display` is
  printed on trap, halt, budget and display-close, not on a breakpoint stop.
- **`--screenshot` before a presented image is a host error.** With
  `--display-source framebuffer` and no `FLIP` there is nothing to save;
  `--screenshot` with `--display-source auto` saves the text grid before a flip.
- **The default run opens a window.** `--display null` is the headless switch;
  `--screenshot` with no `--display` implies headless, `--console` alone does
  not.
- **`dbg` does not forward the family execution/presentation options.** The
  embedded session is configured by the debugger's own options/settings;
  `--screenshot`, `--display`, `--user`, `--fs-*` and `--max-steps` are parsed
  but have no effect on `kr232 dbg`.
- **`dbg` takes one image or one source.** The kernel-plus-user pair is a
  `krdbg_demo` harness scenario (`--kr232-kernel`/`--kr232-program`), not a
  `kr232 dbg` option.
- **No `shell`, no `kr232-dis`, no `os`/BIOS command.** `dis` and `size` are
  commands; the debugger is in the VM executable.

### 15.5 Debugger and KDBG

- **No register-location (`P`) records.** Current images report `locations=0`;
  a value kept in a register has no range record. Named locals keep frame homes;
  `-O2` inlining removes some helper frames and their locals. Use `-O1` for
  faithful stepping/call stacks, `-O0` for the literal mapping.
- **KDBG is not DWARF.** It carries sources, lines, functions, globals,
  variables, types, scopes and varinfo; there is no column guarantee, no
  disassembly record, no loaded-sources list and no sourceReference text.
- **`dbg --dap` is stdio only and synchronous.** `pause` cannot interrupt a
  running `continue`; there is no restart, conditional/hit/log breakpoint,
  variable/memory write, disassemble or loaded-sources request. `args` and `cwd`
  are accepted and ignored.
- **Kernel/BIOS debugging is limited to the one image.** The KR232 kernel carries
  KDBG line records; there is no BIOS (so no BIOS records) and no embedded OS
  loader. KR32OS live kernel stepping is not part of this VM.
- **`--break`'s `[r8]` window is historical.** Under the current ABI `R8` is
  callee-saved and `R7` is the address scratch; the dump still scans around
  `R8`.

### 15.6 Release layout and examples

The release-layout trial's `examples/README.md` records the current matrix. The
portable set is eleven flat examples that build and run on all three targets;
`examples/pending/` records the rest. KR232-relevant entries:

- `virtual.cpp` exits 1 on KR232 (its `area == 6.25` check) while KR32/KR216 pass
  with 42; recorded as an open codegen/runtime finding.
- `cxx_tls.cpp` needs `long long`, which the KR232 profile does not support.
- The interactive games (`blackjack.cpp`, `tictactoe.cpp`, `startrek.cpp`) run
  and exit 0 with `--display-inputfile`, but are pending a transcript-based
  check: the full startrek transcript is not visible in the current 800×630
  display page on KR232 (and KR216's `printf` lacks width/precision forms).
- `fileio.c` expects a filesystem setup; it is not a self-contained example.
- `examples/`, `runtime/` and `kros/` are staged by the trial, not by
  `scripts/release.ps1`; the canonical install produces `bin/`, `include/`,
  `lib/` and `share/`. The trial's prebuilt runtime objects and the generic
  debugger chain's compile-from-source fallback are two paths to the same
  sources; `runtime/README.md` records the rebuild recipe and the remaining
  canonical-layout work.

---

## 16. Implementation notes

These are behaviours verified against the built executable and the current
sources at this revision; they are the places where a reader of the ISA or a
pre-merge document would otherwise be surprised. `kr232-isa.md` remains the
machine's specification; where the emulator differs, the difference is recorded
here and in [gaps.md](../../../gaps.md).

### 16.1 ISA rules the emulator does not enforce

| Area | ISA | Current emulator |
| --- | --- | --- |
| `R14` writes | An ordinary write to `PC` other than a branch/call/return/trap/`IRET` is discarded; execution continues at the next instruction | A write through `mov`/load/ALU changes `PC`, and the step then adds the instruction length. `ld r2, #target; mov pc, r2` branches to `target + 2` (verified: exit 7 from a target at `0x20E`). Treat `R14` as read-only; branch with `jmp`/`call`/`RET`. |
| Short `push`/`pop` of `R14`/`R15` | `push R14`, `push R15`, `pop R14`, `pop R15` are illegal | Decoded and executed as pushes/pops of `PC`/`SP`; the assembler encodes `push r14` as `0x0E`. |
| Mask bits 14/15 | Reserved; the ISA says they must be zero | The machine's `push`/`pop` and `leave` mask loops iterate all 16 bits and move `PC`/`SP`, and `leave`'s `popcount` includes them. The assembler accepts `push #0x4000` (and does not check `leave`'s mask); `enter` rejects bits 13–15 at assembly time, though a hand-encoded `ENTER` mask would be processed by the same 16-bit loop. |
| `ENTER` frame alignment | A multiple of 4 | The assembler rejects a non-multiple frame; the decoder and machine accept a hand-encoded one and move `SP` by that amount. |
| `F9` ops 0–3 `RRRR` | Reserved zero | The decoder accepts a non-zero `RRRR` and the machine ignores it for those ops. |
| `T` single-step | Raises a breakpoint trap after each instruction while set | Stored as an ordinary flag bit; no trap is raised (verified: a program setting `T` runs to its own exit). |
| `inc`/`dec` flags | `ADD`/`SUB` flags: `Z N C V` | Only `Z`/`N` are updated; `C`/`V` keep their previous values (verified with carry tests). |
| Shift count 0 | Result unchanged, `C` unchanged, `V = 0` | `C` is cleared (verified: `C` set, `shl #0`, carry branch not taken). |
| `MUL`/`MULH` flags | `Z N`; `C = 0`, `V = 0` | Only `Z`/`N` are updated; `C`/`V` are unchanged. |
| `MULH` signedness | Signed high word of the product | Unsigned high word in both Compact and `F0` forms (verified: `mulh(-1, 2)` gives 1, not `0xFFFFFFFF`). |
| `DIVS` `INT32_MIN / -1` | Wraps to `INT32_MIN`, no trap | Normal form raises vector 3; `F0` form does not check and is host-dependent. Avoid the case. |
| `R11` reserved bits 7–31 | Read as zero; writes ignored | An explicit write to `R11` (`ld`, `mov`, `pop #mask`) stores bits 7–31 and reads them back; ordinary flag updates touch only bits 0–5. Branch conditions ignore the reserved bits. |
| Reset register values | `R2`–`R10`, `R12`, `F0`–`F3` undefined | Zeroed by `Machine::reset`; do not rely on it in portable code. |

The decoder does enforce the reserved opcodes, the reserved `F0`/`F1`/`F3`/`F5`/
`F6` operation numbers, `setcc` conditions 14/15, unary `Rb = R0` and `Fs = 0`,
the `F4`/`FA` base low nibble, and the `F0` "both operands need an extension"
rule. It does not reject the short `R14`/`R15` rows, mask bits, a non-multiple
`ENTER` frame or a non-zero `RRRR` on `F9` ops 0–3; a non-zero high bit or
register field in an `F0` specifier is masked rather than rejected, so do not
rely on it trapping. Treat the assembler's checks as the contract for code you
intend to be portable; hand-encoded words can reach the machine with these
reserved cases set.

### 16.2 Traps, handlers and reset

- A trap whose vector-table word is **zero** stops the machine (`Stop::Trapped`,
  CLI exit 126). A trap whose word is non-zero enters the handler and the run
  continues; the CLI does not print a trap report for it. The sample kernel
  installs only vector 9, so any other trap in a kernel/user pair is unhandled.
- A frame push or handler-word read that fails halts the core with no status;
  the CLI reports `halted status 0 after N steps` because no guest status was
  set. There is no double-fault vector.
- `BRK` saves the `BRK` address (not the next instruction); a handler adds 1 to
  `[SP + 8]` to resume past it. `SYSCALL` advances `PC` before trapping, so its
  saved `PC` is the next instruction. An unknown `SYS` enters vector 3 with the
  saved `PC` on the `SYS` instruction (it does not advance).
- `IRET` with a zero cell at `0x140` takes an access trap. `IRET` restores
  `R12`, `PC`, `SP` and all flags; it is the only way to clear `K`.
- `HALT` (instruction or page 10) stops with status 0. `SYS 0` stops with the
  full 32-bit value in `R2`; the runner returns that value, and a host OS may
  narrow it. A `--max-steps` stop is 124, an unhandled trap 126, and a host or
  usage error 125.
- Page 10 `RESET` requests `Machine::reset`: registers, filesystem state and
  `PC` return to reset; the device pages are not re-initialised by that path.
  `HALT`/`RESET` requests are serviced after the current instruction retires.
- The emulator's cycle counter increments on a retired instruction (a handled
  trap counts as a retired instruction; an unhandled trap and a halt do not).
  `RDCYCLE` and `CYCLE_LO` expose the low 32 bits and `CYCLE_HI` the high 32;
  the timer's tick is the same counter. `--stats`'s `cycles` field is not filled
  by this VM.

### 16.3 Loading, `--base`, `--flat`, `--user`

- The loader dispatches on the `K232` magic, not the extension. A file named
  `.bin` can be a container, and a container renamed `.bin` still loads as one.
  `--flat` forces the raw path. `--base` affects only the flat path; a container
  uses its header base and entry. A flat image at base 0 reads the reset word at
  `0x0100`; at another base its entry is the base. `--base` never moves `SP`.
- A container base must be `0` or `0x08000000`; the entry must lie in the
  image's half of the map; each section must stay in that half and in the file.
  A base-0 kernel image's header entry is written to `0x0100` before reset. A
  relocatable `.kro` is not accepted as an image.
- `--user` loads the second image at `0x08000000` (container base
  `0x08000000`, or a flat file loaded at that base), keeps the kernel's `PC`,
  and writes the user entry to `R2`. A user image based below `0x08000000` is
  refused with the `--base=0x08000000` message. The sample kernel enters the
  user image with `SP = 0x0FFFFFF0` and user flags `0`; it stores the frame in
  `[0x140]` and `IRET`s.
- `dis` on a container lists only executable sections; on a flat image it uses
  the reset word as the start address regardless of `--base`. `size` on a flat
  image prints only `flat image: N bytes (no section table)`. `--dump
  disassembly` on `vm` is a raw listing from `--base` over the whole file and
  stops before loading.

### 16.4 Streams, observation and presentation

- Guest stdio is the DISPLAY terminal. A non-console run prints no guest text
  to stdout unless `--dump display` (or `--console`) is used; the default
  window is the live output. In `--console` mode the guest's terminal bytes go
  to stdout, the report and display summary go to stderr, and the driver's
  `--stats` line still goes to stdout (the guest stream).
- `--dump display` prints `console:` first when page 2 `OUT` has output, then
  `transcript:`; console bytes below `0x20` other than newline and tab are
  dropped from the dump, and grid rows have trailing spaces trimmed. `--dump frame-hash`
  prints `frame <16 hex>`; the hashed bytes are `width * 4` per row of the
  committed frame, skipping stride padding; before any flip the hash is
  `cbf29ce484222325`. The `display:` summary hash is the presenter's hash of the
  presented image and is not the frame hash.
- `--dump frame-hash` is not printed on a trap or breakpoint stop; `--dump
  display` is printed on a trap but not on a breakpoint stop. A breakpoint stop
  still prints the display summary.
- `--screenshot` without `--display` selects the null backend; `--screenshot`
  with `--display-source framebuffer` before a `FLIP` fails with
  `no frame was presented, so there is nothing to screenshot` (exit 125). A text
  presentation can be screenshotted (auto or text source).
- `--display auto` presents the terminal grid before the first commit and the
  committed frame after it; `--display-source text` always presents the grid;
  `framebuffer` presents nothing before the first commit. A text presentation
  at the default 130% for the 80×30 grid is 800×630; 100% is 640×480; a
  committed 800×600 frame is 800×600 regardless of font scale.
- `--display null` still presents (null backend), so the summary, screenshot and
  display quit policy work headlessly. `--display window` with a presenter build
  that has no window backend is a host error.
- `--trace` keeps a 40-entry ring and prints it only in a trap report; a normal
  run prints nothing for `--trace`. `--symbols` accepts only the text listing
  (`function NAME 0xSTART-0xEND` lines); an unreadable file is a host error
  (125), not a warning. `--break` prints r2–r8, fp, sp, `[r8-8]`…`[r8+16]` and
  `[fp-4]`…`[fp-16]`; `--watch` watches one word, `--watch-page` one 4 KiB page,
  `--watch-fp` changes to `R13`.
- `--stats` is printed by the driver after the stop; KR232 fills only `steps`,
  so `instructions=0 cycles=0 traps=0 steps=N` is the current shape.

### 16.5 Debugger front end

- `kr232 dbg` reads `--load`, `--toolchain`, `--source-root`, `--break-line`,
  `--run`, `--frames`, `--headless`, `--no-stop-at-main`, `--print-status` and
  `--dap`. The family execution/presentation options are accepted by the parser
  but not applied to the embedded session by this front end; verified:
  `dbg --headless --screenshot out.ppm` writes no file, and `dbg --headless
  --display null` behaves identically to the default headless run.
- `--headless` renders one debugger frame and prints `frame hash <16 hex>
  <W>x<H>` (for example `frame hash F05108535F7CF6F4 1440x900`); `--print-status`
  adds `status: ...`. These hashes are of the debugger canvas, not the guest
  display, and are not comparable with `--dump frame-hash`.
- `dbg --dap` was probed with an `initialize` request: it answers with a
  `Content-Length`-framed response and an `initialized` event on stdout, with
  the settings log on stderr. The DAP server is the same one the `krdbg_demo`
  harness drives; `--dap` owns stdout.
- The kernel-plus-user pair remains a harness scenario (`krdbg_demo
  --kr232-kernel ... --kr232-program ...`); the surface `dbg` command does not
  expose it. `--user` is not forwarded by `dbg`.

### 16.6 Runtime, packages and filesystem

- `libc_full.c`'s `malloc` is the shared family heap over `__heap_start`..`__heap_end`
  (for a kernel image, the loaded image end to `0x07FF0000`, below the 64 KiB
  kernel-stack reservation; for a user image, the image end to `0x0FFF0000`,
  below the user-stack reservation). Blocks use eight-byte `{size, next}` headers
  with 8-byte-aligned requests; the free list is unordered and doubly linked with
  a physical-predecessor pointer in each allocated block, `malloc` is
  lowest-address first-fit with splitting (O(n) over free blocks), `free` is O(1)
  with both-side coalescing and top absorption, and `realloc` grows or shrinks in
  place when adjacent space or the top allows. `_heapwalk` reports the free list
  and top region without validating the list; the heap is not compacted.
  `libc_user.c` includes the same allocator; the minimal `libc.c` has none. The
  full runtime's `argc`/`argv` helpers return 0/-1. `SYS 1`/`2` are the display
  streams; file I/O is `SYS 37`/`38` (the library's `read`/`write` dispatch on
  descriptor 0/1 to the display and other descriptors to the file calls).
- The console input queue holds 16 bytes and the keyboard FIFO 64 events; the
  console `IN` empty sentinel is `0xFFFFFFFF`, as is an empty keyboard `DATA`.
  The terminal does not mirror to the console. `SYS 4 debug_write` writes to
  host stderr directly and is not the console page.
- The package headers are the shipped API; `kr232-devices.md` §11's planning
  sketch is not. Kernel-mode `input_pending` returns the queued event count,
  matching `SYS 24` and the user wrapper. Kernel `gfx_clear`/`gfx_fill_rect` are
  pixel loops; user `gfx_fill_rect` is one host command. `gfx_present` and
  `fb_flip` flip only.
- The sample kernel's `write`/`read` validate the whole data range against
  `0x08000000`–`0x10000000` (exclusive; the true user-RAM top, §10.9), including
  wrapping sums; its `copy`/`line`/`text`/`upload`/`fb_info` command-block calls
  validate the whole 20/24/12-byte block through `user_range_valid` before
  reading or writing any field. `SYS 5` is not forwarded by the sample kernel; user mode uses the package
  `SYSCALL` numbers. `SYS 6` validates its 24-byte block, operation, fill unit
  and ranges in the host before moving anything.
- `--fs-root` defaults to `.`, and the host creates the directory if needed;
  `--fs-quota` defaults to 1 MiB (`0` unlimited); `--fs-read-only` refuses every
  write-side operation before touching the disk. Descriptors start at 3; the
  sandbox refuses absolute paths, `..` and canonical escapes, answering `-1`
  I/O, `-4` invalid and `-5` no-space. `dup`/`dup2`/`isatty`/`pipe`/`fcntl` are
  not provided.

### 16.7 Documentation state

- `kr232-isa.md` §13 still describes `SYS` descriptors 0/1 as the console and
  §15.55 records a terminal-to-console mirror; the current contract is
  `kr232-devices.md` §4/§7 (the console is the debug serial stream; stdio is
  the display; no mirror). `kr232-devices.md` §11 sketches a larger package API
  than the staged headers. `krc/docs/object.md`, the writer, the loader and
  [abi-kr232.md](../../../krc/docs/abi-kr232.md) record the container ABI version
  as **3**, and the loader rejects any other value. Where these documents
  disagree with the code, this section records the code's behaviour; the frozen
  ISA is not rewritten here.
- The imported sections of `vm/kr232/README.md` and `vm/kr232/examples/README.md`
  name `--display=null`, `krdbg_demo`, sibling checkouts and the surface-1 help;
  the imported toolchain manual still uses `--transcript`. The current CLI is
  surface 2: `--display null`, `--dump display`, `--dump frame-hash`, `--dump
  disassembly`, `kr232 dbg`, and the merged-tree paths in this document.
  Where an owning document lags the code, this section records the code's
  behaviour; the owning documents remain the normative target.
