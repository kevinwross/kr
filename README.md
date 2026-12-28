# kr

One repository for the KR teaching machines — **kr32**, **kr232** and **kr216** — together
with their compiler (`krc`, `krld`), the shared host layer (`krcm`) and the debugger
(`krdbg`).

**Status:** the migration (P1–P7) is complete, and the debugger is hosted by the VMs
themselves: `<vm> dbg <image>` opens it in process. Windows Debug/Release and Linux gcc
Debug/Release, clang and sanitize are green at measured row counts; the two packages
install and separate consumers build; compiler parity is byte-identical; the release
archives are reproducible. ARM64 is built and tested natively on the Raspberry Pi
builders; see [`docs/arm64-build-test.md`](docs/arm64-build-test.md) and
`scripts/gate-arm64.ps1`. The ARM64 gate is separate from the x64 gate.

**kr16 is out of scope.** It keeps its own repository and is not imported, built or released
from this tree. The compiler's kr16 target support is removed with it.

## Build

The presets require **CMake 3.28 or newer** and use the `Visual Studio 18 2026`
generator on Windows (or Ninja with GCC/Clang on Linux). Root and component
`cmake_minimum_required` values match that floor.

Sanitizer coverage is the Linux/Clang `linux-sanitize` preset (ASan + UBSan).
`KRC_SANITIZE=ON` is refused under MSVC: the Windows dev host has no x64 MSVC
ASan runtime installed, and MSVC has no UBSan; see
[`docs/sanitizer-platform-gap.md`](docs/sanitizer-platform-gap.md).

```powershell
cmake --preset windows-msvc-debug        # one configure for the whole tree
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

```sh
cmake --preset linux-gcc-debug && cmake --build --preset linux-gcc-debug && ctest --preset linux-gcc-debug
```

The gate entry points are `scripts/gate-windows.ps1` and `scripts/gate-linux.sh`: each runs
`scripts/doctor`, configures, builds, tests and asserts the row-count table.
`scripts/gate-x64.ps1` is the local x64 matrix entry point (its Linux half is
`scripts/gate-x64.sh`). **Remote CI is not configured**, and no `check-family.ps1` exists in
this tree: every gate is a local run on the host named. See
[`docs/q4-family-gate-decision-brief.md`](docs/q4-family-gate-decision-brief.md).
The ARM64 procedure is separately documented in
[`docs/arm64-build-test.md`](docs/arm64-build-test.md) and run by
`scripts/gate-arm64.ps1` on the current Carnation pair (`bitwhiz`/`bitsplit`).
`-Site surprise` selects the equivalent `bitsmack`/`bitscratch` pair on the
separate Surprise network.

## Release

Each build fills a canonical collection under the repository root through the
`kr_bin` target:

- **Release:** `<repo>/bin` — `cmake --build --preset windows-msvc-release` (or
  `linux-gcc-release`) leaves `krc`, `krld`, `kr32`, `kr216` and `kr232` there.
- **Debug:** `<repo>/bin/debug` — `cmake --build --preset windows-msvc-debug` (or
  `linux-gcc-debug`) leaves the same five there.

Each collection also carries `share/krc/sysroot` — the staged target sysroot — so it is a
working toolchain root: `<vm> dbg --load <source>` compiles the source with the
`krc`/`krld` beside it, no `--toolchain` needed. Whichever configuration directory the
generator used, the binaries are found from the tree root. `bin/` is build output and is
not committed.

`scripts/release.ps1` (Windows) and `scripts/release.sh` (Linux) install a Release configure
into a staged prefix and pack it as one deterministic `kr-<version>-<platform>.zip` with
`bin/`, `include/`, `lib/`, the staged sysroot/runtime and the contracts under
`share/doc/kr`, plus `SHA256SUMS`. The shipped `kr32`/`kr216`/`kr232` executables include
the debugger, so a release runs `<vm> dbg <image>` with no separate debugger binary. On Linux the VM executables link the SDL2 window layer, so
the archive needs the host SDL2 runtime (`libSDL2-2.0.so.0`), as the presenting VMs already
did; the Windows binaries use the Win32 window layer. `scripts/verify-release.ps1` / `.sh` build it twice,
compare the archives byte for byte, then unpack one and run all three VMs (including their
embedded debugger headlessly) plus a compiled-and-run guest from the packaged tools and
sysroot. Archives are build output and
are not committed.

## Documents

Current documents for the merged tree. The release archive's `share/doc/kr/`
carries the root documents (`README.md`, `migration.md`, `cli-contract.md`,
`gaps.md`), `docs/dbg-command.md` and the five guides/references below.

| Document | Purpose |
|---|---|
| [migration.md](migration.md) | the plan: scope, target tree, build topology, agent concurrency, import plan, phases, risks, decisions |
| [cli-contract.md](cli-contract.md) | surface 2: commands, option table, exit policy, and the `krcm::app` driver |
| [docs/dbg-command.md](docs/dbg-command.md) | the in-VM debugger command: design, milestones, and the decisions behind it |
| [KR32 Programmer's Reference](vm/kr32/docs/KR32ProgrammersReference.md) | running, programming, debugging and every instruction of the KR32 machine |
| [KR232 Programmer's Reference](vm/kr232/docs/KR232ProgrammersReference.md) | the KR232 machine, ABI, runtime, devices and instruction reference |
| [KR216 Programmer's Reference](vm/kr216/docs/KR216ProgrammersReference.md) | the KR216 machine, ABI, runtime and instruction reference |
| [krc and krld user guide](krc/docs/KrcKrldUserGuide.md) | building, linking and targeting guest programs; exit codes and troubleshooting |
| [KRDbg User Guide](debugger/docs/KRDbgUserGuide.md) | the embedded `<vm> dbg` debugger, window, headless automation and DAP |
| [gaps.md](gaps.md) | the living gap register and worklist |
| [docs/README.md](docs/README.md) | the documentation index, link policy and the imported-history boundary |
| [p0-checklist.md](p0-checklist.md) | P0's execution checklist: measurements, licence, corpus, doctor baseline |
| [p0/](p0/) | P0 working papers — doctor baseline and the parity-corpus manifest |

`p0-checklist.md` and `p0/` are source-tree working papers and do not ship in the
archive. Documentation under `krc/docs/` and `debugger/docs/` was imported with those
components and is historical except the current guides and task owners named in
[docs/README.md](docs/README.md). In the flat release copy of this file and of the five
guides/references, links into owner specifications appear as `(source tree: path)`
references because those documents are not shipped; links between shipped documents
resolve by file name.

## Ground rules

- The old repositories (`krcompiler`, `kr32`, `kr216`, `kr232`, `krdbg`) are frozen as
  reference only: no tracked file is edited, added, deleted or committed there, and this
  tree neither builds nor reads them.
- Linux builds run from the ext4 mirror (`~/mirrors/<repo>`), never from `/mnt/c`.
- Inner loop: Windows x64 Debug. Batch gate: Windows Debug + WSL. Milestone: Release,
  sanitize, and the four native ARM64 rows. The ARM64 procedure is the two-host split
  documented in [`docs/arm64-build-test.md`](docs/arm64-build-test.md); never infer
  ARM64 results from an x64 gate.
