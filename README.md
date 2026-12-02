# kr

One repository for the KR teaching machines — **kr32**, **kr232** and **kr216** — together
with their compiler (`krc`, `krld`), the shared host layer (`krcm`) and the debugger
(`krdbg`).

**Status:** the migration (P1–P7) is complete, and the debugger is hosted by the VMs
themselves: `<vm> dbg <image>` opens it in process. Windows Debug/Release and Linux gcc
Debug/Release, clang and sanitize are green at measured row counts; the two packages
install and separate consumers build; compiler parity is byte-identical; the release
archives are reproducible.

**kr16 is out of scope.** It keeps its own repository and is not imported, built or released
from this tree. The compiler's kr16 target support is removed with it.

## Build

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

| Document | Purpose |
|---|---|
| [migration.md](migration.md) | the plan: scope, target tree, build topology, agent concurrency, import plan, phases, risks, decisions |
| [cli-contract.md](cli-contract.md) | surface 2: commands, option table, exit policy, and the `krcm::app` driver |
| [docs/dbg-command.md](docs/dbg-command.md) | the in-VM debugger command: design, milestones, and the decisions behind it |
| [gaps.md](gaps.md) | the living gap register and worklist |
| [p0-checklist.md](p0-checklist.md) | P0's execution checklist: measurements, licence, corpus, doctor baseline |
| [p0/](p0/) | P0 working papers — doctor baseline and the parity-corpus manifest |

## Ground rules

- The old repositories (`krcompiler`, `kr32`, `kr216`, `kr232`, `krdbg`) are frozen as
  reference only: no tracked file is edited, added, deleted or committed there, and this
  tree neither builds nor reads them.
- Linux builds run from the ext4 mirror (`~/mirrors/<repo>`), never from `/mnt/c`.
- Inner loop: Windows x64 Debug. Batch gate: Windows Debug + WSL. Milestone: Release,
  sanitize, and ARM64 when it is unsuspended.
