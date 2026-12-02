# KR32

KR32 is a 32-bit teaching computer: an ISA, an emulator, a debugger and the
KR32OS boot images, built into one `kr32` executable. Guest C and C++ is
compiled by the installed **krc** toolchain (`krc` and `krld`, from KRCompiler);
this repository contains no compiler, assembler, linker or libc.

The library is the complete reference: [KR32ProgrammersReference.md](docs/KR32ProgrammersReference.md)
covers running an image, the machine a program sees, and every instruction.
[docs/README.md](docs/README.md) indexes the subsystem documents,
[implementation.md](implementation.md) is the working checklist and running log,
and [KR32-plan.md](KR32-plan.md) is the architecture and decision record.

**Status:** implementation active. The ISA is v1 (frozen 2026-11-15) and the
`kr32` executable is 0.3.0. The emulator, disassembler, debugger, DAP server,
host services, devices, KR32OS and the display path are implemented; the C and
C++ front end, libc, ABI and object model now live in KRCompiler.

## Build

The configure requires the `krc-toolchain` CMake package: it owns the guest
sysroot and the KR32 runtime, and every test image and the embedded OS images are
built through it. Pass its prefix with `-DCMAKE_PREFIX_PATH`; configure prints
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

The other presets are `linux-gcc-release`, `linux-clang-debug`,
`linux-sanitize` (AddressSanitizer and UndefinedBehaviorSanitizer) and
`linux-arm64-release` for a native ARM64 host. Build natively; do not
cross-compile.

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
- `KR32_EMBED_OS=OFF` builds without the embedded KR32OS images; `kr32 os` then
  needs explicit `--os`/`--bios` paths.
- `KR32_CHECK_OS_IMAGES=ON` (the default) rebuilds the OS images twice and
  requires both builds, and the copy the VM embedded, to match byte for byte.
- `KR32_BUILD_TESTS=OFF` drops the unit tests and the krc-built test images.
- `KR32_WARNINGS_AS_ERRORS=ON` (the default) makes `/W4 /WX` or
  `-Wall -Wextra -Wpedantic -Werror` the warning gate.

KR32OS is built from `kr32os/` by the same configure: `kr32os/build.ps1` or
`build.sh` compiles the BIOS and kernel with `krc` into
`build/<preset>/os-images`, and `tools/embed_os` turns the pair into the
generated `embedded_os.cpp`. The images are per host because the compiler embeds
source paths in the debug sections, so they are build products and are not
committed. `KR32_CHECK_OS_IMAGES` is the reproducibility row.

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
kr32 os [kernel] [--embedded] [--bios <rom>] [--serial-input <text>]
kr32 size <file.kr32>
kr32 debug <file.kr32>
kr32 gui <image.kr32|source.c|source.cpp> [--headless] [--screenshot <ppm>]
kr32 gui --os [--embedded] [--headless]
kr32 display [<image>] [--os] [--screen-shot <ppm>] [--steps <n>]
kr32 shell
kr32 dap [<image.kr32>] [--stdio | --port <n>]
kr32 --smoke-ui
```

`vm`, `run`, `os` and `dap` accept `--help`. `--max-steps 0` runs until the
guest stops. A `.kr32` container is recognised by its `K32\0` magic, not by its
name; any other file is loaded as a flat image at `--base` (default
`0x0001_0000`). `vm` with `--os` and `os` boot KR32OS, resolving the images from
`KR32OS_BIN`/`KR32OS_BIOS`, the build tree, or the embedded pair.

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
src/vm/            runner, host services, thread/futex services
src/dap/           Debug Adapter Protocol
src/ui/            portable windowed debugger (no OS/SDL headers)
src/platform/      SDL2 window and OS boundary
src/cli/           command dispatcher and runner
kr32os/            the guest BIOS and kernel, built with krc
tools/             embed_os and font8x16 host generators
tests/             unit, integration, boundary
cmake/             build helpers and the platform-boundary check
third_party/       vendored headers and local SDK notes
```

`src/platform` is the only OS/SDL boundary; `tests/boundary` enforces that
`src/ui` never includes an OS or SDL header.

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
