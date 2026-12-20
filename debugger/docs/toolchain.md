# Host toolchain

The host runs the installed KRCompiler package; it never links the compiler and
never reads a KRCompiler build tree.

## Targets

krdbg loads three image formats, and its source builds through `krc`/`krld` cover
the same three. kr16 is out of scope for this tree, and kr64 has a compiler
profile but no code generator, so neither is a loadable or buildable target:
krdbg's target table is the compiler's runnable profiles (`krc::target`).

| Target | Image | Source build in krdbg |
|---|---|---|
| KR32 | `.kr32` | yes |
| KR216 | `.kr216` | yes — the staged kr216 runtime is compiled and linked |
| KR232 | `.kr232` | yes |

The matching adapter is built by the VM component (`vm/kr32`, `vm/kr216`,
`vm/kr232`); the debugger CMake sets its `KRDBG_HAVE_KR*` switch from the
`krdbg_kr*` targets that exist in the configure. A debugger-only configure
without the VM components builds the fake-target harness and no adapter.

The image fixtures under `tests/fixtures/<vm>/` are checked in. Rebuild them
with the `regenerate.ps1` or `regenerate.py` in that directory when their source
changes; each directory's README names the inputs.

## Pin

KRCompiler `402cfaf` (item 4.14) installs:

```text
<prefix>/bin/krc
<prefix>/bin/krld
<prefix>/share/krc/sysroot/kr32/lib/{crt0.s,fileio.s,eh.s,display.kro,display_call.s,libkrcrt.kro}
<prefix>/share/krc/sysroot/kr216/lib/{crt0.s,syscalls.s,eh.s,libc.c,display.c}
<prefix>/share/krc/sysroot/kr232/lib/{crt0.s,...}
```

Pass the installed prefix with `--toolchain <prefix>` or set
`KRDBG_KRC_PREFIX`. `krdbg_host` validates `bin/krc`, `bin/krld` and the sysroot
before running either tool.

Configuring krdbg itself needs the package: pass `-DCMAKE_PREFIX_PATH=<prefix>`
to the configure step. `scripts/gate-windows.ps1` resolves that prefix from
`KRG_PREFIX`, `KRG_KRC` or `../build/family-prefix` and passes it; on Linux the
package must already be discoverable by CMake. The vendored KDBG copy under
`third_party/krc-debug/` supplies decoder source and the parity test; it does not
remove the `krc-debug`/`krc-toolchain` package requirement.

## Canonical collections

The repository-root collections are toolchain roots beside the installed prefix:
`<repo>/bin` holds the Release `krc`, `krld`, `kr32`, `kr216` and `kr232`, and
`<repo>/bin/debug` holds the Debug build. Each collection also stages
`share/krc/sysroot`, so `<vm> dbg --load <source>` resolves the compiler, linker
and sysroot beside it without `--toolchain`.

A default preset's `kr_bin` target fills its collection during `cmake --build`.
The supported way to refresh the final set is `scripts/refresh-canonical-bins.ps1`
(Windows) or `scripts/refresh-canonical-bins.sh` (Linux): a running collection
executable is locked on Windows, so the in-place build copy cannot be the final
step while a VM, the debugger or the compiler is in use. The refresh script
builds in its own directory with `KR_BIN_COLLECT=OFF`, stages and verifies the
whole set (including the built compiler's revision), replaces it only when no
collection executable is held or `-StopRunning` explicitly stops those
processes, and writes a `.revision` stamp holding the git revision, the
configuration, the compiler version, the platform and the SHA-256 of every
executable and of the sysroot manifest. `-Check` recomputes the stamp hashes and
the sysroot manifest and fails when the stamp names a revision other than the
tree's HEAD (or `-Revision`); `-AllowStaleRevision` verifies integrity only.

The commands, the stamp format, the lock/stop semantics and the Windows/Linux
limits live in [scripts/README.md](../../scripts/README.md).

## Host commands

```sh
# build and load a C, C++ or assembly source
krdbg_demo --headless --load source.cpp --target kr32 \
    --toolchain build/m5-toolchain
krdbg_demo --headless --load source.c --target kr216 \
    --toolchain build/m5-toolchain
krdbg_demo --headless --load source.c --target kr232 \
    --toolchain build/m5-toolchain

# load an existing image directly
krdbg_demo --headless --load image.kr32 --source-root .
krdbg_demo --headless --load image.kr216
krdbg_demo --headless --load image.kr232

# rebuild a source-origin program (RESET)
krdbg_demo --headless --load source.c --target kr232 \
    --toolchain build/m5-toolchain --reset
```

`--source-root` names the directory used to resolve KDBG source paths; the
default is the process working directory. Paths are normalized to `/` before
resolution.

## Load dialog filters

The LOAD button opens the platform picker with these filters, in order:

1. `<model> projects, images and sources` — the active model's image type
   (`.kr216` in a kr216 session, `.kr32` in kr32, `.kr232` in kr232) plus `.c`,
   `.cc`, `.cpp`, `.cxx`, `.s` and the project documents; with no active target
   it is `Projects, machine images and sources` (all machine images, sources
   and project documents);
2. `<model> images` — the active model's image type only (with no active
   target: `Machine images`);
3. `Source and assembly files` — `.c`, `.cc`, `.cpp`, `.cxx` and `.s`;
4. `Project files` — `.kr32proj`, `.kr216proj`, `.kr232proj` and legacy `.krproj`;
5. `All machine images` — `.kr32`, `.kr216`, `.kr232` and `.bin`;
6. `All files`.

The first filter is selected by default, so a source file or a built image of
the active model can be picked without changing filters; the image-only,
source-only, project and all-files rows remain one choice away. The one list is
defined in `include/krdbg/file_filters.h` and rendered by the Win32 common
dialog, `zenity` and the `kdialog` fallback in that same order; kdialog's first
filter is the target-aware default too.

## Project documents on LOAD

The picker also accepts v2 project documents (`*.kr32proj`, `*.kr216proj`,
`*.kr232proj`); a legacy `.krproj` is read-only and prompts for one target
before conversion. A v2 project LOAD resolves the project target's catalog and
builds that single target through the project builder, then loads the image with
the project root as the source root, so relative KDBG paths resolve. A target
conflict is an error naming both, never a fallback to another model. The build
needs the installed tools: pass `--toolchain <prefix>` or set
`KRDBG_KRC_PREFIX`; an interactive session resolves the launch `--toolchain`
prefix for its project actions too.

A project whose document declares an external `build` command is arbitrary code,
so LOAD/OPEN does not run it silently. The host resolves the expanded argv (no
shell) and reports the waiting load; the surface shows the same TRUST & RUN /
CANCEL card the project editor's Build tab uses. TRUST & RUN records the session
trust, builds and loads; CANCEL runs nothing. A host asked to load the project
without that confirmation refuses the command and reports why — the builder-level
refusal is the same one `docs/projects.md` describes for the editor.

## Build recipes

- KR32 C/C++: `krc --target=kr32 --sysroot=<prefix>/share/krc/sysroot -O0 -c
  <source> -o <object>`, then `krld <object> <sysroot>/kr32/lib/crt0.s
  <sysroot>/kr32/lib/fileio.s <sysroot>/kr32/lib/eh.s
  <sysroot>/kr32/lib/libkrcrt.kro <sysroot>/kr32/lib/display.kro \
  <sysroot>/kr32/lib/display_call.s -o <image> --base=0x10000 --entry=_start
  --source-root=<root>`.
- KR32 assembly: the same `krld` link with the `.s` input instead of an object;
  the chain names `--target=kr32` when the program source is assembly.
- KR232 C/C++: compile the source and the installed `kr232/lib/crt0.s` to KRO
  objects, then link the packages in `kr232/lib` with `krld -o <image>.kr232
  --entry=_start` and `--gc-sections` by default. A `.s` program is passed to
  `krld` with `--target=kr232` so its own assembler parses it. A program that
  needs file or console I/O first retries with `fileio_full`; one that needs
  malloc, stdio or
  the full file API recompiles wide and links `libc_full`, `fileio_full`, `eh`
  and the far-call packages in `kr232/lib/debug-runtime/far`, the same package
  set `BuildAndRunKr232` links with `FAR_PACKAGES=ON`. Both retry links inherit
  the `ld.gc_sections` choice; an old prefix without the far packages fails the
  full retry with an error naming that directory and asking to refresh the
  toolchain prefix. A kr232 container records its own base, so the link takes no
  `--base`.
- KR216 C/C++: compile the source, compile the staged runtime
  (`kr216/lib/{crt0.s,syscalls.s,eh.s,libc.c,display.c}`), then link the objects
  with `krld -o <image>.kr216 --entry=_start` and no explicit `--target`. A `.s`
  program has no compiled object to carry the target, so the chain passes
  `--target=kr216` to `krld` for that link; a raw `.s` link would otherwise
  default to the kr32 assembler. The host build chain drives this; a prebuilt
  image still loads directly.

The external settings contract is `krdbg_settings --describe-settings` and
`krdbg_settings --settings <file.json>`.

## Build failure output

`BuildChain::BuildResult` keeps the tool output of every command it ran in
`log` (`error` names the failing step). Loading a source builds it first, so the
host returns `error` followed by `log` for both a failed BUILD and a failed
source LOAD; the surface receives that complete string and retains it.

- A failed single-source BUILD opens a read-only BUILD ERROR popup with the
  complete text, word-wrapped and scrollable with PageUp/PageDown, Up/Down and
  Home/End. COPY or Ctrl+C writes the exact retained string through
  `IHostServices::set_clipboard_text`; a host without a clipboard reports the
  failure in the popup and keeps the text. The wrapped view preserves leading
  spaces so a compiler's source excerpt and its caret stay column-aligned.
- The status bar shows only the failing tool's first line. CLOSE hides the
  popup; the toolbar's ERROR button (visible while text is retained) reopens it.
- A source LOAD or RESET whose host action returns compiler/linker diagnostics
  opens the same popup. A plain one-line refusal (for example a missing
  toolchain) stays in the status bar.
- A successful BUILD, LOAD or RESET clears the retained text and hides ERROR.
- The settings dialog's **Apply & Reload** rebuilds through the same host reload
  path. A failed rebuild opens the same complete BUILD ERROR popup: the dialog
  stays open with the changed settings still editable, Escape/CLOSE closes only
  the popup, and COPY carries the whole compiler/linker text.
- A rejected **Apply** validation lists every field failure in the same popup
  under the heading `SETTINGS ERROR`; CLOSE returns to the still-editable
  dialog.
