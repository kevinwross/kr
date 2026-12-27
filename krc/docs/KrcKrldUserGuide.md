# krc and krld user guide

`krc` 0.2.0 is the compiler driver and `krld` 0.2.0 its linker. They build C11 and C++17
programs for **kr32**, **kr216** and **kr232**. **kr64** is a profile with no code generator;
**kr16** is not part of this tree. `krc --help`, `krc image --help` and `krld --help` are the
authoritative option lists; guest ABI, ISA and device details are in the target references in
section 11.

## 1. Quick start (KR32)

```c
#include <stdio.h>
int main(void) { puts("Hello from krc"); return 0; }
```

```powershell
$repo    = (Get-Location).Path                # repo root; or a release root such as C:\kr
$krc     = "$repo\bin\krc.exe"; $krld = "$repo\bin\krld.exe"
$sysroot = "$repo\bin\share\krc\sysroot"      # release: "$repo\share\krc\sysroot"
$vm      = "$repo\bin\kr32.exe"; $lib = "$sysroot\kr32\lib"

& $krc -c --target=kr32 --sysroot=$sysroot hello.c -o hello.kr32.kro
& $krld hello.kr32.kro "$lib\libkrcrt.kro" "$lib\display.kro" "$lib\display_call.s" `
        "$lib\crt0.s" "$lib\fileio.s" "$lib\eh.s" -o hello.kr32
& $vm vm hello.kr32 --display null --max-steps 2000000
```

The link prints `krld: linked 7 object(s) ... (entry 65544)`; the run prints `Hello from krc` and
`HALTED exit=0`. On POSIX hosts use `/` and no `.exe`. `krc -c` compiles only; `krld` or
`krc image` links. Neither adds a runtime, display object or startup: name every input.

## 2. Layout, runtime and environment

Paths: repository tools `bin/` (or `bin/debug/`), sysroot `bin/share/krc/sysroot/`, runtime sources
`krc/targets/<target>/runtime/`, build stage `build/<preset>/krc/stage/sysroot/`. An installed
prefix has `<prefix>/bin/`, `<prefix>/share/krc/sysroot/`, `<prefix>/include/`, `<prefix>/lib/`;
the 0.2.0 release script packs it (`bin`, `include`, `lib`, `share/krc/sysroot`, `share/doc/kr`,
`share/krcm`). The proposed next-release layout (`kr/`) moves the host SDK into `sdk/{include,lib}`
with `share/` one level above it, and adds `examples/`, `runtime/<target>/` and `kros/`; it is a
trial, so do not assume it for 0.2.0. The installed `krc-config.cmake` and `krcm-config.cmake`
resolve `KRC_SYSROOT` and `KRC_PRESENTER_FONTS_DIR` from the package prefix or its parent, so
`CMAKE_PREFIX_PATH=<root>/sdk` works from that layout and a normal flat prefix still works. Build
details: [README.md](../../README.md) and [migration.md](../../migration.md).
[kr-build-instructions.md](kr-build-instructions.md) is the imported six-tree guide;
it is historical where it names sibling checkouts.

Sysroot: `include/` (shared headers and `<krc/display.h>`, `<krc/host.h>`, `<krc/cycles.h>`) and
`<target>/include/` (generated `bits/*` and target headers). Runtime: `kr32/lib/` (`libkrcrt.kro`,
`display.kro`, `.s` stubs `crt0.s`, `display_call.s`, `fileio.s`, `eh.s`), `kr216/lib/` (`crt0.s`,
`syscalls.s`, `eh.s`, `libc.c`, `display.c`, `printf_standard.c`, `printf_minimal.c`, `printf_internal.h`), `kr232/lib/` (narrow `*.kro` packages, `crt0.s`,
`debug-runtime/{libc_full.c,fileio_full.s,eh.s,far/*.kro}`). The trial release layout keeps the
runtime sources in `runtime/<target>/` and builds `prebuilt/*.kro` for kr216 and
`debug-runtime/prebuilt/*.kro` for kr232 from them with `runtime/build.ps1`; those prebuilt objects
are what the shipped example recipes link, while the toolchain's build chain compiles the sysroot
source copies. See *Prebuilt objects* in §6 and the trial `runtime/README.md` for the contract.
These are freestanding target libraries, not a host libc.

No sysroot environment variable: pass `--sysroot DIR`/`--sysroot=DIR`; `krc` searches
`<sysroot>/include` then `<sysroot>/<target>/include` after any `-I`. Without `--sysroot`, `krc`
prefers a sysroot beside the executable: `<exe-dir>/../share/krc/sysroot`, then
`<exe-dir>/../sysroot`, then `<exe-dir>/sysroot` (the first with an `include/` directory), and
only if none exists falls back to the configure-recorded build stage. An installed prefix
(`<prefix>/bin/krc`) therefore finds `<prefix>/share/krc/sysroot` automatically. The repository's
Release collection at `bin/` does **not**: its sysroot is `bin/share/krc/sysroot`, while `bin/..`
is the repository root (the Debug collection at `bin/debug` does match `../share`), so pass
`--sysroot=bin/share/krc/sysroot` for it. The debugger's `--load` passes the collection's sysroot
itself. On Linux the VMs need `libSDL2-2.0.so.0`; `krc`/`krld` do not.

## 3. Build model, formats and determinism

`krc -c` writes a relocatable KRO object, `krc -S` writes assembly, and `krld`/`krc image` assemble
`.s` and link objects into an image. There is **no one-shot compile-and-link**: sources only
compile; objects, `.s` files and archives only link. Content decides how an input is read, not its
suffix. `ar` archives are expanded eagerly and linked whole (`--whole-archive` is a no-op).

A `.kro` has `KRO\0`, a target ID, sections/symbols/relocations and the debug bridge;
`.kr32`/`.kr216`/`.kr232` are VM images (`.kr216` = `K216`, `.kr232` = `K232` with `.kdbg`, `.kr32`
carries KDBG); `--flat`, `-l`, `--map`, `--sym` produce a raw image, listing, map and KR32 sidecar
(CRC of the flat form). Formats: [object.md](object.md), [symbols.md](symbols.md).

`krc -c hello.c` writes `hello.kr32.kro` next to the source (`--target` changes the label);
`krc -S hello.c` writes `hello.kr32.s` in the current directory; `-o` overrides both. `krc image -o
hello` appends the target extension (`.flat` under `--flat`); `krld -o hello` writes `hello`
exactly. With several `-c`/`-S` inputs and no `-o`, each gets its own output; one `-o` with
several `-c`/`-S` inputs is refused as a usage error rather than overwriting. Linking several
inputs into one `-o` image is normal.
The same inputs give byte-identical objects/images: stable order, no timestamps; different absolute
roots need `--source-root`/`--root-map` (section 5). `-O2` is the default, so omitting `-O` and
passing `-O2` are identical.

## 4. Choosing a target

`--target=NAME` selects the target (default `kr32`); `krc --list-targets` prints the set and
whether a backend exists (`kr64 ... backend=no`). One invocation has one target.

| Target | Data model | `int` / `long` / pointer | 64-bit int | `float` / `double` | Space | Code generation |
|---|---|---|---|---|---|---|
| `kr32` | ILP32 | 32 / 32 / 32 | yes | 32 / 64 | 4 GiB | C and C++; full features |
| `kr216` | Ip16Long32 | 16 / 32 / 16 | yes | 32 / 64 | 64 KiB | C and C++ |
| `kr232` | ILP32, no 64-bit | 32 / 32 / 32 | **no** | 64 / 64 | 4 GiB | C and C++ |
| `kr64` | LP64 profile | 32 / 64 / 64 | yes | 32 / 64 | — | none |

**kr32** has `long long`, floating point, C++ exceptions/RTTI, atomics (`<stdatomic.h>`
`__atomic_*`, C++ `<atomic>` for scalar/pointer types) and matrix intrinsics; it is the only target
with atomics. **kr232** rejects `long long`/`__int64`, makes `float` and `double` both binary64,
and supports exceptions/RTTI but not atomics or threads. **kr216** has a 16-bit pointer and 64 KiB
space, 16-bit `int`, 32-bit `long`, 64-bit `long long`, and supports exceptions/RTTI only (no
atomics/threads). **kr64** is profile only: C checks/`-E`/dumps work; `-S`/`-c` fail (`target 'kr64'
has no code generator yet`) and C++ is refused (`does not support C++`). **kr16** is removed
(`--target=kr16` unknown); `<threads.h>` refuses to be included.

## 5. Compiling C and C++

`krc -c` writes an object, `krc -S` assembly, `-fsyntax-only` checks only and `-E` prints the
preprocessed tokens. `-c` accepts C/C++ sources; `.s` input is accepted only for KR216/KR232
(`krc -c --target=kr232 crt0.s -o crt0.kro`). `-S` and `-c` both write `-o` and cannot be
combined; a bare `krc --target=kr32 file.c` exits 2 (`no output requested`), while KR216 writes
`file.kr216.s` (or an object with `-o`).

`.cpp`, `.cc` and `.cxx` select C++; `-std=c++17` (also `c++11`/`c++14`) forces C++ for any
source, including `.c`; C is C11 (`-std=c11`, default), no other dialect. `-fno-exceptions` rejects
`throw`/`try`/`catch` and suppresses cleanup pads; `-fno-rtti` rejects `typeid`/`dynamic_cast`,
clears the vtable RTTI slot and omits class typeinfo (per translation unit). C++ subset and gaps:
[stdlib.md](stdlib.md) (current owner) and [cxx-front-end-gaps.md](cxx-front-end-gaps.md);
[release-notes.md](release-notes.md) is the imported v1.0 release note.

`-O0` (straightforward lowering, one frame slot per value) is safest for debugging; `-O1`/`-O` runs
the first pipeline; **`-O2` is the default** and equal to no `-O` flag; `-Os` is the size tier (it
follows `-O2` on KR216/KR232). Debug at `-O0`/`-O1`; `-O2` may remove frames or lines. `--far-calls`
is a KR232 compile-time option for the full runtime (section 6); the linker cannot widen calls.

`-l` writes a listing when a stage produces code: `krc -c -l hello.c` writes `hello.lst` (`-o
out.kro` gives `out.kro.lst`), `krc -S -l` also writes assembly, and `krc -l file.s` lists assembly
without an object; `--listing=FILE` names it. **A bare `krc -l hello.c` (no `-c`/`-S`) writes no
listing.** `krc image -l` writes the linked listing (`<output>.lst`); `krld` has no listing.
`--dump-symbols IMAGE` prints KDBG (`--json`; one image; exits 1 on failure). `--json` is only
valid with `--dump-symbols`; using it alone is a usage error (exit 2).

`-I` and `-D NAME[=VALUE]` are accepted (valueless `-D` is `1`); there is no `-U` or `-include`.
Include order is the quoting file's directory, each `-I`, `<sysroot>/include`, then
`<sysroot>/<target>/include`.

- `--source-root DIR` rewrites absolute paths under `DIR` to relative ones (absolute at compile
  time; relative allowed at link time; idempotent).
- `--root-map FROM=TO` (repeatable) maps an absolute external root to a stable relative token
  (`TO` non-empty relative without `.`/`..`); maps apply before `--source-root`, first match wins.
  Map the sysroot when it is outside the source root.
With either remap option the compile stage is **fail-closed**: every absolute input and every
absolute path that would be recorded must be covered. An unmapped external header is refused
before the object exists (`recorded path '...' is absolute and covered by no --root-map`); map its
root, or pass `--record-absolute-paths` (compile only) to record it instead. The link stage is
tolerant; relative inputs are portable; one source built under two roots with separate
`--source-root`/`--sysroot` gives identical objects; `__FILE__` and diagnostics still quote
physical paths.

## 6. Linking

`krld` and `krc image` share the linker and options (`--help` lists all; `--entry` defaults to
`_start`, `--base` to `0x10000`/`0x200`/`0x200` for kr32/kr216/kr232, `--gc-sections` is opt-in,
`--sym` is a KR32 sidecar). `krld --help` names the default as `0x200` for kr216 and kr232;
`krc image --help` says "the target's load address". Inputs are KRO objects,
`.s` or `ar` archives; mixed target IDs fail.

An explicit `--base=0` is refused as a usage error (omit `--base` to get the target default), and
an empty `--entry=` is refused (`--entry requires a name`; omit it for `_start`); both apply to
`krld` and `krc image`. An undefined **weak** reference resolves to 0, as with GNU ld; a strong
undefined reference is still an error. The KRO reader validates the section-payload and
string-table bounds component-wise and rejects relocation records whose offset/width leaves
their source section or whose width is unsupported, naming the object/record instead of reading
out of bounds.
**`krc image` vs `krld`:** `krc image` defaults `--target=kr32`
(selecting `.s` assembly, the appended extension and the `-o` suffix check) and supports `-l`;
`krld` infers the target from objects, needs `--target` only for `.s`, writes `-o` exactly and has
no listing. Traps: `krc image` with kr216 objects and no `--target=kr216` names the output `.kr32`
(the content is still K216); and `--sym` is a KR32-only sidecar. On any non-KR32 link — with or
without `--target`, for a declared target or one inferred from the input objects — both `krld` and
`krc image` refuse `--sym` before creating the image or the sidecar: they report
`--sym is defined for kr32 images; this target wrote none` and exit non-zero, leaving no output on
disk. Do not rely on `--sym` outside KR32.

**KR32.** With `$lib = $sysroot\kr32\lib`:

```powershell
& $krld hello.kr32.kro "$lib\libkrcrt.kro" "$lib\display.kro" "$lib\display_call.s" `
        "$lib\crt0.s" "$lib\fileio.s" "$lib\eh.s" -o hello.kr32
```

`crt0.s` defines `_start`; `libkrcrt.kro` is the C library/C++ ABI runtime; `display.kro` +
`display_call.s` are the display device (SYS 60), and **KR32 `getchar` reads the DISPLAY line
editor**, so they are required even without display calls; `fileio.s` holds host-service stubs and
`eh.s` the exception runtime. `--gc-sections` is opt-in for KR32; `getchar` input comes from the
display line editor (`--display-input`/`--display-inputfile`). `cmake/LinkRuntime.cmake` adds this
set; `krc image`/`krld` do not.

**KR216.** Compile the staged runtime sources and the program, then link:

```powershell
$rt216 = "$sysroot\kr216\lib"; $objs = @()
foreach ($f in 'crt0.s','syscalls.s','eh.s','libc.c','display.c','printf_standard.c') {
    & $krc -c --target=kr216 --sysroot=$sysroot "$rt216\$f" -o "$f.kro"; $objs += "$f.kro"
}
& $krc -c --target=kr216 --sysroot=$sysroot hello.c -o hello.kr216.kro
& $krld --gc-sections --entry=_start @objs hello.kr216.kro -o hello.kr216
```

`krld` infers the target; add `--target=kr216` only for `.s`. `--gc-sections` is the normal recipe.
`display.c` is the runtime: console stdio uses the SYS 5 display/line editor, while
`fopen`/`fdopen` and the unbuffered `FILE`/`dprintf` layer use the file descriptors from the
file API; some declared helpers are still absent (e.g. `scanf`, `remove`, `rename`). A
generic project selects `printf_standard.c` or `printf_minimal.c` through the KR216
`printf` catalog group (Standard is the default); the manual recipe above uses Standard.

**KR232.** The **full runtime** covers `printf`, `malloc`, stdio, files and exceptions; the
**narrow package set** is the debugger/project's small first link. Both are in
`$sysroot\kr232\lib`.

```powershell
$dbg = "$sysroot\kr232\lib\debug-runtime"
& $krc -c --target=kr232 --far-calls --sysroot=$sysroot "$sysroot\kr232\lib\crt0.s" -o crt0.kro
& $krc -c --target=kr232 --far-calls --sysroot=$sysroot hello.c -o hello.kr232.kro
& $krc -c --target=kr232 --far-calls --sysroot=$sysroot "$dbg\libc_full.c" -o libc_full.kro
& $krc -c --target=kr232 --far-calls --sysroot=$sysroot "$dbg\fileio_full.s" -o fileio_full.kro
$far = Get-ChildItem "$dbg\far\*.kro" | ForEach-Object { $_.FullName }
& $krld --entry=_start --gc-sections crt0.kro hello.kr232.kro libc_full.kro fileio_full.kro @far -o hello.kr232
```

- `--far-calls` is used on the program, `libc_full.c` and `fileio_full.s`; the startup can stay
  narrow (the debugger's source chain compiles it without the flag) and a wide startup links too.
  An object whose call outgrows `call rel16` stops the link with `needs --far-calls`; recompile
  that object with the flag. Link the **far** copies in `debug-runtime/far`, not the narrow
  packages, or package-internal calls can overflow (`cons_putc` → `__kr232_syscall6`).
- `fileio_full.s` defines the unwind symbols weakly: a non-throwing program needs no `eh.s`; a
  throwing program adds `eh.s` compiled wide (`krc -c --target=kr232 --far-calls --sysroot=$sysroot
  "$dbg\eh.s" -o eh.kro`). Without it: `undefined symbol '__cxa_throw'`.

**Prebuilt objects.** The trial release layout ships the runtime sources under `runtime/` and the
prebuilt objects under `share/krc/sysroot`: `kr216/lib/prebuilt/*.kro` and
`kr232/lib/debug-runtime/prebuilt/*.kro` beside the narrow/far packages, linked like the source
recipes (KR232: program wide + prebuilt `crt0`/`libc_full`/`fileio_full`/`eh` + far packages).
`runtime/build.ps1` rebuilds those objects from `runtime/` with `--source-root=<release root>`, so
their debug records name `runtime/<target>/...`; the example recipes in `examples/README.md` link
them. The generic toolchain build chain does not consume the prebuilt objects: it compiles the
runtime sources kept in `share/krc/sysroot` (the link's `--source-root` remaps those records to
`share/krc/sysroot/...`), and KR32 links its prebuilt `libkrcrt.kro`/`display.kro` with the
assembly stubs assembled at link. Both paths are supported and resolve from the release root; after
a runtime source change rebuild the prebuilt objects and the toolchain's source compile sees the
same change. If `prebuilt/` is absent use the source recipes. Run with
`<vm> vm IMAGE --display null --max-steps N`; `--dump display` shows KR216/KR232 stdio; `dis`/`size`
inspect an image.

## 7. CMake and SDK consumers

The installed packages are **`krc`** and **`krcm`** (`-DCMAKE_PREFIX_PATH=<prefix>`);
`find_package(krc CONFIG REQUIRED)` then link `krc::toolchain` and add `${KRC_SYSROOT}/include`.
`krc` exports `krc::toolchain` (compile/assemble/link in process), `krc::debug` (KDBG), headers
under `include/krc`, `KRC_SYSROOT` (`<prefix>/share/krc/sysroot`) and `KRC_KR32_RUNTIME_DIR`
(`${KRC_SYSROOT}/kr32/lib`); `krcm` exports `krcm::display`, `krcm::presenter`, `krcm::surface2`,
`krcm::app` and header-only `krcm::vmcli` (`SDL2::SDL2` on Linux). **One configuration per prefix:**
static libraries with the dynamic CRT mean a Debug/Release mismatch fails with `LNK2038`
(`_ITERATOR_DEBUG_LEVEL`/`RuntimeLibrary`).

The `krc`/`krld` executables are not CMake targets: use them from `bin/` or use `krc::toolchain`;
`<prefix>/lib/cmake/krc` holds the config. For the API read
[toolchain-embedding.md](toolchain-embedding.md). The in-tree helpers
(`krc/cmake/LinkRuntime.cmake` for KR32/KR216, `BuildAndRunKr232.cmake`, sibling recipes) are
working examples, not installed API; KR232's package/retry contract lives in `BuildAndRunKr232`
and the debugger chains.

## 8. Projects and the debugger workflow

Run `<vm> dbg <image>` or `<vm> dbg --load <source> [--toolchain <prefix>]`; `--headless
--frames 1 --print-status` scripts a run. Every VM hosts the debugger; without `--toolchain` it
looks beside its executable (`bin/krc` + `bin/krld` + `share/krc/sysroot`). `--load <source>` builds
for **the VM you invoked**, not kr32 by default. The default source root is the collection/prefix
root owning the executable (`bin/`, `bin/debug/`, or an installed prefix); a tree-built `krdbg_demo`
defaults to the checkout root, so a VM run from `bin/` needs `--source-root <repo>` to resolve
repository-root-relative records. `--source-root <dir>` overrides resolution (it does not rewrite
paths); the help and schema still print its default as `cwd`, a stale label. Session options (and
`--dap`, DAP over stdio, which owns stdout) are in `--help`. Debug at `-O0`/`-O1` (`-O2` may inline
helpers and remove frames or lines); `krc --dump-symbols` shows what the debugger sees. See
[KRDbgUserGuide.md](../../debugger/docs/KRDbgUserGuide.md),
[dbg-command.md](../../docs/dbg-command.md), [dap.md](../../debugger/docs/dap.md) and
[register-promoted-locals.md](../../debugger/docs/register-promoted-locals.md).

Projects: a directory with one active version-2 target project at its root (`"format":
"krproj"`, `"version": 2`, `"target": "kr32"|"kr216"|"kr232"`), named
`<name>.<target>.proj`. `sources`, `custom_objects`, `include_paths`, `defines`, `optimization`
(`-O0/-O1/-O2/-Os`), `listings`, `output`, `entry`, `base`, `far_calls`, `external` and the
optional trusted `build` argv command live in the document; runtime, library, boot/kernel and
other choices are catalog ids under `share/krc/targets/<id>/catalog.json`. Artifacts go under
`<build_root>/<target>/debug/` (default `.krdbg/build`); a selected kr232 kernel builds a
separate kernel image/map and the user image defaults to the catalog user region when `base` is
empty. Legacy v1 `.krproj` files (`targets` maps and per-target overrides) are read-only and open
the debugger's migration prompt; the new v2 file is written first and the old file renamed
`<old>.krproj.bak`. One active v2 project per root; `external` admits outside paths. Open
projects via the debugger; `vm/kr232/examples/stng/stng.kr232proj` is the
checked-in example (its old file is kept as `project.krproj.bak`).
See [projects.md](../../debugger/docs/projects.md) and
[project-workflow-implementation.md](../../docs/project-workflow-implementation.md).

## 9. Exit codes and troubleshooting

`krc`, `krc image` and `krld` share one exit-status convention (Q5 decision, 2026-12-27):

- **0 — success.** `--help` and `--version` also exit 0 where the surface accepts them: `krc` and
  `krld` accept both; `krc image` accepts `--help` only (`krc image --version` is an unknown option,
  a usage error, 2).
- **1 — processing, I/O, link or malformed-input failure:** missing source/image, compile or link
  error, bad layout, refused output or failed `--dump-symbols`.
- **2 — command-line usage error:** unknown option or target, missing operand or option value,
  conflicting flags (`-S -c`, one `-o` with multiple `-c`/`-S` inputs), invalid option value,
  target/suffix contradiction, `no output requested`, or a bare `krc`/`krld` with no operands.
  Usage errors print usage on stderr.

The VM commands keep their own policy: `<vm> vm` returns the guest status, 124 max-steps, 125 host
error, 126 trap; `<vm> dbg` returns 0 closed/`--frames` and 125 for a failed image/build/load. A
guest 124/125/126 is indistinguishable from the host stop.

`krc` source diagnostics are `file:line:column: error: message` plus the source line and a caret;
driver/linker errors are one line (`krc: error: ...`, `krld: ...`, `krc image: ...`).

| Message | Cause and fix |
|---|---|
| `header not found: 'stdio.h'` | Wrong/missing sysroot. Pass `--sysroot`; in the repository Release collection use `bin/share/krc/sysroot`. |
| `--source-root '...' does not contain input '...'` / `no --root-map contains input '...'` / `recorded path '...' is absolute and covered by no --root-map` | An absolute input/header is outside the remap roots; add `--root-map=<root>=<token>` or `--record-absolute-paths` for a debug session. |
| `krld: undefined symbol '...'` (`printf`, `krc_sys_sleep`, `display_read_line`, `__krc_current_exception`, `__cxa_throw`) | A runtime object is missing: C library, `fileio.s`, KR32 display objects, `eh.s`, or KR232 `eh.s` for a throwing program. |
| `krld: entry symbol '_start' is not defined` / `objects have different target IDs` / `needs --far-calls` | Add `crt0.s`/`crt0.kro` (or `--entry=NAME`); link one target at a time; recompile KR232 wide and link the far packages. |

## 10. Limitations

- **No one-shot build, no implicit runtime.** Compile and link are separate; every runtime object
  is named. There is no `-L`, no library `-l` (`krc -l` is a listing) and no shared runtime.
- **No `-g`, no strip, no assembler/archiver/dependency tracker.** Debug data is always emitted;
  `.s` is assembled by `krc -c` (KR216/KR232), `krld` or `krc image`; `ar` archives are linked
  whole and eagerly. Incremental builds and dependency scanning belong to your build system.
- **Limited flags and host library.** No `-U`, `-include`, `-Wall`, `-Werror`, `-O3`, `-fPIC`,
  `-static`, `-std=c99`, C++20 or other dialects; C11 and the C++11/14/17 subset only. The guest
  sees only sysroot headers and linked runtime objects.
- **Target/runtime/scope limits.** kr16 is gone; kr64 has no codegen or C++; kr232 has no 64-bit
  integer; `<threads.h>` is unsupported; atomics are kr32-only; kr216 has a 64 KiB space, no stdio
  file layer and some missing helpers; kr232 needs `--far-calls` for the full runtime; `-O2` can
  remove stops. No KR32OS/BIOS loading; no separate debugger binary/editor; DAP is stdio-only;
  `--layout` is placement only; no shared libraries or dynamic linking; `--gc-sections` is opt-in
  on raw commands (KR216/KR232 helpers default it on).
- **Deferred debug-format limits.** KDBG scope records have no 64-bit form: their start/end are
  u32 and truncate on images wider than 4 GiB (only reachable with the profile-only kr64 target;
  deferred). KR32 images retain the consumed `.debug_info` bridge section (asymmetric with
  KR216/KR232, which drop it); this is retained for compatibility and is deferred bloat cleanup,
  not a correctness issue.

## 11. Where the detail lives

- Targets/ABIs: [KR32 Programmer's Reference](../../vm/kr32/docs/KR32ProgrammersReference.md),
  [KR216 Programmer's Reference](../../vm/kr216/docs/KR216ProgrammersReference.md),
  [KR232 Programmer's Reference](../../vm/kr232/docs/KR232ProgrammersReference.md),
  [kr216 ISA](../../vm/kr216/kr216-isa.md), [kr216 display](../../vm/kr216/kr216-display.md),
  [kr232 ISA](../../vm/kr232/kr232-isa.md), [kr232 devices](../../vm/kr232/kr232-devices.md),
  [abi.md](abi.md), [abi-kr216.md](abi-kr216.md), [abi-kr232.md](abi-kr232.md),
  [targets/kr32.md](targets/kr32.md), [targets/kr64.md](targets/kr64.md).
- Formats/library/host/VM: [object.md](object.md), [symbols.md](symbols.md), [stdlib.md](stdlib.md),
  [cxx-front-end-gaps.md](cxx-front-end-gaps.md), [host-services.md](host-services.md),
  [display-abi.md](../../krcm/docs/display-abi.md), [toolchain-embedding.md](toolchain-embedding.md),
  [cli-contract.md](../../cli-contract.md); [release-notes.md](release-notes.md) is the imported
  v1.0 release note.
- Debugger/build: [KRDbgUserGuide.md](../../debugger/docs/KRDbgUserGuide.md),
  [dbg-command.md](../../docs/dbg-command.md), [projects.md](../../debugger/docs/projects.md),
  [dap.md](../../debugger/docs/dap.md), [README.md](../../README.md),
  [migration.md](../../migration.md); [kr-build-instructions.md](kr-build-instructions.md) is the
  imported six-tree guide.

Some pre-merge documents (including `krc-user-manual.md`, `kr-build-instructions.md`,
`release-notes.md` and much of `debugger/docs/`) still mention kr16, sibling checkouts,
`build/<preset>/host/bin/...` or the old `krc-toolchain`/`krc-debug` package names; they are kept as
history. This guide, the current `--help` output, the root README, the other four release
guides/references and the target references describe the tree at 0.2.0. Owner specifications under
`vm/*/docs`, `krc/docs`, `krcm/docs` and `debugger/docs` remain source-tree documents; the release
tree ships the root documents and the five guides/references.
