# KR32

**Current state (merged tree).** KR32 is the 32-bit teaching machine of the `kr`
repository: the `kr32` executable contains the emulator, the disassembler, the
embedded debugger (`kr32 dbg`) and the host services. The compiler (`krc`), the
assembler/linker (`krld`), the sysroot and the guest runtime are built from the
same repository root (`krc/`), not from a sibling checkout. Build the whole tree
with the root presets (`cmake --preset windows-msvc-debug`); the canonical Release
collection is `<repo>/bin` and Debug is `<repo>/bin/debug`.

The current reference is [docs/KR32ProgrammersReference.md](docs/KR32ProgrammersReference.md):
running an image, the machine a program sees, host services, the debugger and
every instruction. [docs/README.md](docs/README.md) indexes the subsystem
documents, [../../docs/README.md](../../docs/README.md) is the merged tree's
documentation index, and [../../README.md](../../README.md) covers the build, gate
and release. The ISA is v1 (frozen 2026-11-15); `kr32` is 0.3.0 and `krc`/`krld`
are 0.2.0. KR32OS sources under `kr32os/` are retained in-tree as unbuilt source
for future independent OS work; this build does not build, embed or load OS/BIOS
images, and the kr32 target catalog deliberately has no boot group. By owner
decision (G-263(b)), OS/BIOS loading is retired and no loader is planned.

The rest of this README — the standalone presets, the `krc-toolchain` CMake
package, sibling `KRCompiler` checkouts and the KR32-only scripts — was imported
from the pre-merge KR32 repository and is historical. Build and gate from the
repository root; where the imported text disagrees with `README.md`,
`migration.md` or the reference, those win.

## Build

**Historical (pre-merge).** The commands below build KR32 standalone against a
`krc-toolchain` package; the merged tree builds it with the root presets above.

The configure requires the `krc-toolchain` CMake package: it owns the guest
sysroot and the KR32 runtime, and every test image is built through it. Pass its prefix with `-DCMAKE_PREFIX_PATH`; configure prints
`KRC_SYSROOT` and `KRC_KR32_RUNTIME_DIR` and fails naming the missing file.
`krc --version` in the family prefix reports `krc 0.2.0`.

CMake and Ninja are bundled with Visual Studio 2026 but are not on `PATH` in a
plain shell. Use a Developer PowerShell or the full paths.

### Windows

```powershell
$cmake = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ctest = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"

& $cmake --preset windows-msvc -DCMAKE_PREFIX_PATH=<krc install>
& $cmake --build --preset windows-msvc-debug
& $ctest --preset windows-msvc-debug
```

`windows-msvc-release` builds the Release configuration; its package must export
the Release CRT.

### WSL / Linux

```bash
sudo apt update
sudo apt install -y build-essential cmake ninja-build pkg-config libsdl2-dev clang git
cmake --preset linux-gcc-debug -DCMAKE_PREFIX_PATH=<krc install>
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug
```

The other presets are `linux-gcc-release`, `linux-clang-debug`, and
`linux-sanitize` (AddressSanitizer and UndefinedBehaviorSanitizer). There is no
separate ARM64 preset: build natively on the Raspberry Pi builders using the
same Linux presets; see [`../../docs/arm64-build-test.md`](../../docs/arm64-build-test.md).

A WSL build belongs on an ext4 mirror, not on `/mnt/c`: mount paths in debug data
and coarse timestamps make mount builds and incremental work unreliable.
`scripts/run-gate.sh` re-executes itself in `~/mirrors/<repo>` when the source is
under `/mnt/`, and `--in-place` opts out.

### Gate

Both scripts configure a missing tree, build with a job count sized to the
machine, and run the whole suite:

```powershell
pwsh -File scripts/run-gate.ps1      # Windows
```

```bash
bash scripts/run-gate.sh             # WSL / Linux
```

SDL2 is installed locally by `scripts/install-sdl2.ps1` on Windows; see
[third_party/README.md](third_party/README.md).

### Build options

- `KR32_BUILD_UI=OFF` removes SDL2 from the build; the CLI and the non-UI tests
  still run, and `gui`/`display` report that the GUI was not built.
- `KR32_BUILD_TESTS=OFF` drops the unit tests and the krc-built test images.
- `KR32_WARNINGS_AS_ERRORS=ON` (the default) makes `/W4 /WX` or
  `-Wall -Wextra -Wpedantic -Werror` the warning gate.

The KR32OS guest sources under `kr32os/` remain in the tree as unbuilt source for
future independent OS work, but the default configure does not build or embed
them, the `kr32` command line has no OS/BIOS loader, and the kr32 catalog has no
boot group. A standalone `kr32os/build.ps1` or `build.sh` can still compile the
sources for that independent work; there is no supported host boot path and no
planned loader work.

## Commands

The `kr32` executable is a runner, disassembler and debugger. It loads `.kr32`
images; it does not assemble, link or compile them, except that the window's
**Build** and **Load** compile a `.c` or `.cpp` source with the krc package it
was configured against.

```text
kr32 version
kr32 help
kr32 dis <image> [--base <addr>] [--start <addr>] [--max-words <n>]
kr32 vm <file> [--max-steps <n>] [--trace] [--stats] [--arg <value>]
              [--input <text>] [--inputfile <path>] [--console]
              [--fs-root <dir>] [--read-only] [--quota <bytes>]
kr32 run <file>                       # alias for vm
kr32 size <file.kr32>
kr32 debug <file.kr32>
kr32 gui <image.kr32|source.c|source.cpp> [--headless] [--screenshot <ppm>]
kr32 display [<image>] [--screen-shot <ppm>] [--steps <n>]
kr32 shell
kr32 dap [<image.kr32>] [--stdio | --port <n>]
kr32 --smoke-ui
```

`vm`, `run` and `dap` accept `--help`. `--max-steps 0` runs until the
guest stops. A `.kr32` container is recognised by its `K32\0` magic, not by its
name; any other file is loaded as a flat image at `--base` (default
`0x0001_0000`). There is no OS/BIOS boot command and the target catalog
deliberately has no boot group: `kr32` runs ordinary guest images only, and
`kr32os/` is unbuilt source for independent OS work.

`--console` makes stdin and stdout the guest console; `--inputfile` feeds a
script and then continues interactively. `--watch`, `--break`, `--watch-page`,
`--watch-fp`, `--trace-tail`, `--trace-leave`, `--trace-sp` and `--trace-fault`
are the debugging instruments described in
[debug-instruments.md](debug-instruments.md).

`gui` opens the windowed debugger; a source path is compiled with krc, an image
loads directly. `--headless --screenshot` renders one frame without a window.
`display` is the framebuffer-only window and its screenshot mode.

## Layout

```text
include/kr32/      public headers (machine, devices, container, debugger, guest headers)
src/core/          ISA encoding and the CPU, devices, cluster
src/container/     .kr32 object/image format
src/dis/           disassembler
src/debug/         debug information and DebugSession
src/vm/            runner, host services and the surface-2 entry
src/adapter/       krdbg adapter for the in-process debugger
src/debug/         debug information and fault reports
src/dis/           disassembler
app.cpp, vm_run.cpp, commands.cpp  the surface-2 CLI and runner
kr32os/            retained guest OS sources (not built by default)
tools/             font8x16 host generator
tests/             unit tests, fixtures and CLI rows
third_party/       vendored headers and local SDK notes
```

## Dependencies

- C++20 compiler: MSVC 2022+, GCC 12+, or Clang 15+.
- CMake 3.25+ and Ninja.
- SDL2 2.0.20+ for the windowed debugger; see
  [third_party/README.md](third_party/README.md) or
  `sudo apt install libsdl2-dev pkg-config`. The default Windows build links it
  into `kr32.exe`, so `SDL2.dll` must sit next to the executable for every
  command; `KR32_BUILD_UI=OFF` removes that dependency.
- doctest 2.4.11, vendored as `third_party/doctest.h` (MIT).
- The installed `krc-toolchain` package (KRCompiler), for every guest image and
  for the window's Build and Load.
- Git.

Install the system packages and the krc package first; no network access is
required at configure time.
