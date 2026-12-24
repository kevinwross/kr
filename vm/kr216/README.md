# kr216

**Current state (merged tree).** KR216 is built from the `kr` repository root with the root
presets; `krc`/`krld` and the guest runtime are in the same tree (`krc/`). The canonical Release
collection is `<repo>/bin` (Debug: `bin/debug/`). The current reference is
[docs/KR216ProgrammersReference.md](docs/KR216ProgrammersReference.md); the merged tree's
documentation index is [../../docs/README.md](../../docs/README.md), and build/gate/release notes are in
[../../README.md](../../README.md).

KR216 has no kernel/privilege split. Its project catalog deliberately has no
`section: "boot"` group, so the debugger editor shows it no Boot card and every
project build is a single ordinary image (owner-decided documented limitation,
G-263(c)).

The sections below were imported from the pre-merge KR216 repository: the standalone build,
sibling `krcompiler` and `krdbg` checkouts, `surface 1`, bare-image form, `kr216-dis`, and
`--display=null` describe that layout and are historical. The current CLI is surface 2
(`kr216 vm IMAGE --display null --dump display`, `kr216 dbg`, `<vm> dbg`); where the imported text
disagrees with the root documents or the reference, those win.

kr216 is a 16-bit little-endian virtual CPU designed as a first-class C++ target. It has 16
general registers, uniform addressing with a variable-length encoding (1–6 bytes per
instruction), an IEEE-754 binary64 FPU, and a 64 KiB address space. This repository owns the
ISA, the reference emulator, the disassembler, the image loader, the KDBG debug payload and the
integration tests that prove the compiler and the machine agree. In the pre-merge layout the
compiler and runtime lived in a sibling `krcompiler` checkout and the debugger in `krdbg`; in the
merged tree they are `krc/` and `debugger/` (with the debugger embedded as `<vm> dbg`).

The machine runs C++ classes, single inheritance and virtual dispatch, `new`/`delete`,
templates, `double`, RTTI, exceptions with destructor cleanup, and a `std::string`/`std::vector`
subset. The benchmark corpus measures **2.5699 bytes per static instruction** at the compiler's
at `-O1`, above the 2.5 target, so `density_benchmark` fails; the gap is recorded as
compiler-side codegen work in the compiler repository.

## Prerequisites

- Windows: Visual Studio 2026 (18) with the x64 C++ workload and CMake 3.31+. `build.cmd` finds
  them without a Developer PowerShell.
- Linux: GCC 12+ or Clang 15+, CMake 3.31+ and Ninja. The presets assume they are on `PATH`.
- Python is not required. The only third-party components are in `krcompiler/third_party`.

The compiler is a separate checkout. Keep the two repositories as siblings:

```text
repos/
  krcompiler/
  kr216/
  krdbg/        optional, for debugging
```

`krc` and `krld` are discovered under `../krcompiler/build/<preset>/host/bin/Debug/`. Build
krcompiler first. Its build is:

```sh
# Linux (WSL or BitWhiz)
cd ../krcompiler
cmake --preset linux-gcc-debug
cmake --build --preset linux-gcc-debug
```

```powershell
# Windows
cd ..\krcompiler
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
```

## Build and test

`build.cmd` resolves the Windows toolchain and runs the preset's configure, build and `ctest`.
The guest rows are opt-in, so on a fresh build directory it runs the **27 host tests** only. To
run the whole suite, configure once with `-DKR216_BUILD_GUEST_TESTS=ON`; `krc` and `krld` must be
reachable through `cmake/KrGuest.cmake` (a sibling `../krcompiler` build tree, or `KRG_KRC` and
`KRG_KRLD`). The display and CLI rows need the installed `krc-presenter`, `krc-display` and
`krc-vmcli` packages from one prefix (the same export set); configure with
`-DCMAKE_PREFIX_PATH=<prefix>`, and `-DKR216_DISPLAY=OFF` builds the emulator without the
presenter as a documented headless build path (its runs pass `--display=null`, because the
surface default window needs the presenter):

```powershell
# Windows, from a Developer PowerShell (cmake on PATH); build.cmd then reuses this cache:
cmake --preset windows-msvc-debug -DKR216_BUILD_GUEST_TESTS=ON
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

```sh
# Linux
cmake --preset linux-gcc-debug -DKR216_BUILD_GUEST_TESTS=ON
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug
```

With the guest rows enabled the tree's gate registers **94** `kr216_` rows: the
instruction/encoding/frame/trap/FP/fuzz suites, the `krvm surface 1` CLI rows, guest
programs compiled by `krc` and run on the emulator (including the SYS 6 memory
hypercall), the exception and container programs, and the display rows.

## Build and run a C++ program

The examples are self-contained. Each script compiles the runtime, compiles the example with
the kr216 sysroot, links the image and runs it on the emulator, which presents the program's
text display in a platform window.

```powershell
examples\build.cmd virtual.cpp
examples\build.cmd exceptions.cpp
examples\build.cmd containers.cpp
```

```sh
sh examples/build.sh virtual.cpp
sh examples/build.sh exceptions.cpp
sh examples/build.sh containers.cpp
```

`virtual.cpp` defines an abstract `Shape` and a `Square` override returning `double`, calls the
override through a base pointer and prints the area scaled by 100. `exceptions.cpp` throws a
class inside a `try`, verifies that a local destructor ran during unwinding, and catches it by
reference. `containers.cpp` builds a `std::string` and a `std::vector<int>`.

### Packaged release

`release.cmd` stages `dist/kr216-toolchain/` (binaries, runtime, sysroot, examples and this
README) and writes `dist/kr216-toolchain.zip` plus `dist/SHA256SUMS-windows.txt`. On Linux,
`scripts/package-release.sh` writes the `.tar.gz` and `SHA256SUMS-linux.txt`. The extracted tree
is self-contained: run `examples\build.cmd virtual.cpp` from it without either source checkout.
`VERSION.txt` records the version and the compiler/emulator revisions; the release tag is
`kr216-v0.1.2`.

By hand, the steps are:

```sh
krc -c --target=kr216 runtime/crt0.s -o crt0.kro
krc -c --target=kr216 runtime/syscalls.s -o syscalls.kro
krc -c --target=kr216 runtime/eh.s -o eh.kro
krc -c --target=kr216 runtime/libc.c -o libc.kro
krc -c --target=kr216 hello.cpp -o hello.kro
krld --gc-sections crt0.kro syscalls.kro eh.kro libc.kro hello.kro -o hello.kr216
kr216 hello.kr216
```

Each example prints its result and returns 42 from `main`. `kr216-bench` reports the guest exit
code together with code size and instruction counts.

## Debugging

The `krdbg` adapter loads a `.kr216` image, breaks on functions and source lines, shows the kr216
registers, walks the variable-length instruction stream and exposes KDBG locals and frames.
From a krdbg build with `-DKRDBG_KR216_ADAPTER=ON`:

```sh
krdbg --kr216 examples/build/example.kr216
```

### Emulator options and the trap report

> **Historical (surface 1).** This section describes the pre-merge surface-1 grammar and its
> legacy exit policy. The merged tree's surface-2 options are in
> [docs/KR216ProgrammersReference.md](docs/KR216ProgrammersReference.md) §2.4 and
> [../../cli-contract.md](../../cli-contract.md).

The emulator speaks the family's `krvm surface 1` grammar (ADR 0074, the imported `docs/vm-cli.md`):
`kr216 vm IMAGE [options] [-- guest args]`.
The `vm` word is optional, so the older bare `kr216 IMAGE [options]` form keeps working, and
options may come before or after the image. `--` ends option parsing. The surface names are
canonical; the spellings this VM accepted before the contract are deprecated aliases that still
work and print one warning, which `--quiet` suppresses:

| Option | Effect |
|---|---|
| `--max-steps N` (`--max-instructions`) | instruction budget; `0` (the default) means no limit |
| `--console`, `--console-input TEXT` (`--input`), `--console-inputfile PATH` (`--inputfile`) | debug-serial console |
| `--display[=auto\|window\|headless\|null]` | present the text display; `window` (the default) requires the platform window, `auto` is the compiled backend, `headless`/`null` is the null backend |
| `--screenshot PATH` | write the last presented screen as a binary P6 PPM; without `--display` it stays headless |
| `--display-input TEXT`, `--display-inputfile PATH` | scripted display line-editor input |
| `--kr216.display-dump` (`--display-dump`) | print the console bytes and the screen after the run |
| `--kr216.dump-disassembly` (`--dump-disassembly`) | print the executable sections' instructions first |
| `--symbols PATH` | function labels from `krc --dump-symbols image` |
| `--watch`, `--break`, `--break-max`, `--watch-page`, `--watch-fp` | the debugging instruments |
| `--exit-policy legacy\|family` | choose the exit-status policy; `legacy` is the default |
| `--quiet` | suppress the deprecation warnings |
| `-h`, `--help`, `--version`, `--dump-schema` | generated help, the surface-1 version tuple and the family schema document |

The default `legacy` policy keeps the statuses this VM's users and scripts already read: 3 for
the instruction budget, 4 for an unhandled trap, 2 for a usage or host error, and the guest's own
status verbatim. `--exit-policy family` maps a host-caused stop to 124 (budget), 125 (host error
or usage) and 126 (trap), and still passes the guest's status through.

The budget is unlimited by default: a run with no `--max-steps` executes until the guest exits or
stops for another reason. A caller that needs an execution bound passes one.

Display is on by default: a run with no `--display` and no `--screenshot` presents the text
display in a platform window (Win32 on Windows, SDL2 on Linux), and a window that cannot open is
a host error. `--display=null` (or `headless`) selects the null backend, and `--screenshot`
without `--display` writes the last image without opening a window. Automated callers pass
`--display=null` explicitly and a `--max-steps` bound; omitting the options is not headless and
not bounded.

A windowed run forwards typed text, the editor keys and mouse clicks to the display device, and
prints the backend and the deterministic presentation hash to stderr when it ends. The whole
display path is headless-capable: `--display=null` and `--screenshot` open no window, and a build
configured with `-DKR216_DISPLAY=OFF` links no presenter at all, so its headless callers pass
`--display=null` as on every other build.

A fault reports the failing access and the stack and exits 4 (126 under
`--exit-policy family`):

```
trap 4 (address error) at 0x0000 while reading 2 bytes
  pc 0x027B  boom+0x0029
  fp=0xFEE6 sp=0xFEE0 r2=0x0000 r3=0x0000 r4=0x0002 r5=0x0000
  r6=0x0000 r7=0x0005 r8=0x0000 r9=0x0000
  stack:
    #0 0x027B  boom+0x0029
    #1 0x03CD  main+0x0007
```

The `pc` line is the instruction that made the access, not the handler the machine
moved to. The stack walks `[FP]`/`[FP+2]`; when that chain cannot name the caller, the
report scans the words above the interrupted SP and prints every address that lands
inside a known function as `(candidate)`.

## Layout

| Path | Contents |
|---|---|
| `src/` | host code: memory, decoder, machine, FPU, disassembler, image loader, debug target |
| `src216/` | guest C/C++ programs used by the integration tests |
| `include/kr216/` | public host headers |
| `tests/` | CTest harness, encoder/semantics/frame/FP/fuzz suites and guest-program gates |
| `examples/` | small C++ programs and the build scripts above |
| `benchmarks/` | the fixed density corpus (string copy, printf, container, recursion, FP loop) |
| `tools/` | `kr216`, `kr216-dis` and `kr216-bench` |
| `cmake/` | guest build and density-benchmark drivers |

`kr216-isa.md` is the encoding and semantics reference; `docs/abi-kr216.md` in krcompiler is the
ABI. `kr216-plan.md` records the architecture decisions and milestones; `kr216-impl.md` tracks
their state and the verification gates.

