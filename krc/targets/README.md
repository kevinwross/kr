# Target sources

This directory contains source that is compiled **by `krc`**, not by the host compiler.

- `common/runtime/` — portable runtime pieces shared by every target.
- `kr32/runtime/` — `crt0.s`, `libc.c`, `fileio.s` (host services), and `eh.s` (exceptions).
- `kr16/runtime/` — `crt0.s`, `libc.c`, `fileio.c` (stream layer), and `host.s` (SYS wrappers).
- `kr216/runtime/` — `crt0.s`, `libc.c`, `eh.s`, and `syscalls.s`.
- `kr232/runtime/` — the kernel and user startup files, `libc.c`/`libc_full.c`/`libc_user.c`, the syscall stubs, and the console, framebuffer, and input drivers.

Host compiler sources live under `src/` and are built by MSVC/GCC/Clang. The target-facing
header and library tree is `sysroot/`; it is read by `krc` and never host-compiled.

Build output is staged under `build/<preset>/stage/` by the host build system; see
[docs/tree.md](../docs/tree.md).

## Target catalogs

Each target directory also carries `catalog.json`, the installed option catalog the
debugger and project builder read (`share/krc/targets/<id>/catalog.json` after install;
see `debugger/include/krdbg/target_catalog.h` and
`docs/project-workflow-implementation.md` §4). Catalog asset paths are relative to the
catalog directory:

- `runtime/` — the runtime/startup/package units, selected by the `runtime` and
  `libraries` groups. `kr32/runtime` and `kr216/runtime` are the staged runtime sources;
  `kr232/runtime` is the package/startup/full-runtime source set.
- `kr232/kernel/kernel.s` — a copy of the minimal test kernel from
  `vm/kr232/targets/kr232/kernel/kernel.s`, named by the kr232 `kernel` group's
  `minimal` item. Keep the copy in sync with the VM source (or stage the VM file over
  it) when the kernel changes.
- `examples/` — copies of the target's example sources from `vm/<id>/examples/`, named
  by catalog `examples`. They are catalog-relative so the installed prefix resolves the
  same paths as the source tree.

`catalog.json` is data only: it describes selectable project options and memory
regions, never compiler flags for code generation or a new ISA rule.
