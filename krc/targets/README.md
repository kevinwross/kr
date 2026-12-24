# Target sources

This directory contains source that is compiled **by `krc`**, not by the host compiler.

- `common/runtime/` — portable runtime pieces shared by every target.
- `kr32/runtime/` — `crt0.s`, `libc.c`, `fileio.s` (host services), and `eh.s` (exceptions).
- `kr16/runtime/` — `crt0.s`, `libc.c`, `fileio.c` (stream layer), and `host.s` (SYS wrappers).
- `kr216/runtime/` — `crt0.s`, `libc.c`, `eh.s`, `syscalls.s`, `display.c`, and the selectable formatter units `printf_standard.c` / `printf_minimal.c` (with `printf_internal.h`).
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

The catalog here is the toolchain base layer. Optional overlay documents layer over
it: a user overlay at `<user config dir>/targets/<id>/overlay.json` (beside the active
user settings document) and a project overlay at
`<project root>/.krdbg/targets/<id>/overlay.json`, with precedence project > user >
toolchain. An overlay is a separate `krdbg-target-catalog-overlay` v1 document that adds
or patches groups, items, memory regions and examples by id; it cannot remove base
entries or change toolchain identity fields. Overlay paths are relative to that layer's
allowed root (the user overlay directory or the project root), and the merged catalog
is validated once after all layers are applied. See
[`debugger/docs/target-catalog-overlays.md`](../../debugger/docs/target-catalog-overlays.md)
and ADR 0087 (`krc/docs/decisions/0087-target-catalog-overlays.md`). Overlays are not
stored in this directory; they belong to the user's configuration or a project root.

- `runtime/` — the runtime/startup/package units, selected by the `runtime` and
  `libraries` groups. `kr32/runtime` and `kr216/runtime` are the staged runtime sources;
  `kr232/runtime` is the package/startup/full-runtime source set.
- Boot groups — only kr232 declares a `section: "boot"` group. kr32 has none
  because OS/BIOS loading is retired by owner decision (G-263(b); `vm/kr32/kr32os/`
  remains unbuilt source), and kr216 deliberately has none (G-263(c)) because the
  machine has no kernel/privilege split. These omissions are documented target
  limitations, not missing catalog data; a target with no boot group gets no Boot
  card.
- `kr232/kernel/kernel.s` — a copy of the minimal test kernel from
  `vm/kr232/targets/kr232/kernel/kernel.s`, named by the kr232 `kernel` group's
  `minimal` item. Keep the copy in sync with the VM source (or stage the VM file over
  it) when the kernel changes.
- `examples/` — copies of the target's example sources from `vm/<id>/examples/`, named
  by catalog `examples`. They are catalog-relative so the installed prefix resolves the
  same paths as the source tree.

`catalog.json` is data only: it describes selectable project options and memory
regions, never compiler flags for code generation or a new ISA rule.
