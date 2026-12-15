# Embedding the KR compiler

`krc::toolchain` compiles KR32 and KR16 code inside the host process. It writes
no file and starts no subprocess: a host supplies source text and receives
assembly, object bytes, image bytes, structured diagnostics and listing rows.
The host reads its own inputs and writes its own outputs; the only files the
facade reads are headers a `#include` names, through the supplied include paths.
`krc` and `krld` are two consumers of the same library.

The facade header is [`include/krc/toolchain.h`](../include/krc/toolchain.h).
KDBG is a separate package: [`include/krc/debug/kdbg.h`](../include/krc/debug/kdbg.h)
and [symbols.md](symbols.md).

## Requiring the package

Both libraries are static and installed together:

```cmake
find_package(krc-toolchain CONFIG REQUIRED)
target_link_libraries(my_host PRIVATE krc::toolchain)
```

`krc-debug` provides `krc::debug` for a host that only decodes images:

```cmake
find_package(krc-debug CONFIG REQUIRED)
target_link_libraries(my_reader PRIVATE krc::debug)
```

`krcm` provides `krcm::display`, the shared host display device and
framebuffer core of [display-abi.md](display-abi.md), for a VM front end or a
debugger surface:

```cmake
find_package(krcm CONFIG REQUIRED)
target_link_libraries(my_surface PRIVATE krcm::display)
```

Configure with `-DCMAKE_PREFIX_PATH=<install prefix>`. The installed interface
exposes `include/krc` and nothing under `src/`; the compiler implementation is
inside `libkrc-toolchain.a` / `krc-toolchain.lib`.

## One configuration per prefix

The installed libraries are static and built with the dynamic CRT, and one install
exports exactly one configuration: a Debug install writes `krc-targets-debug.cmake`,
a Release install writes `krc-targets-release.cmake`, and both name the same file.
A host built for one configuration therefore has to link a package of that
configuration — a Debug host against a Release archive fails with `LNK2038`, naming
`_ITERATOR_DEBUG_LEVEL` and `RuntimeLibrary`. Since `krc-toolchain_DIR` is cached,
one build tree can only carry one of them, so a machine that builds both keeps two
prefixes and points each tree at the matching one. The development machine here
uses `C:/Users/kevin/krc` for Release and `C:/Users/kevin/krc-debug` for Debug,
installed from the same source with `cmake --install build\windows-msvc-debug
--config <Debug|Release>`.

## Ten lines to an image

```cpp
#include <fstream>
#include <iostream>
#include <vector>

#include "krc/toolchain.h"

int main() {
    std::vector<krc::toolchain::Source> sources{
        {"hello.c", "int main() { return 42; }"}};
    const auto built = krc::toolchain::build(sources, krc::toolchain::Options{});
    if (!built.ok) {
        std::cerr << krc::toolchain::format_diagnostics(built.diagnostics)
                  << built.error << '\n';
        return 1;
    }
    std::ofstream image("hello.kr32", std::ios::binary);
    image.write(reinterpret_cast<const char*>(built.image.data()),
                static_cast<std::streamsize>(built.image.size()));
}
```

`build` compiles every source in order, assembles each one and links the objects;
the result is a `.kr32` for `Target::Kr32` and a `.kr16` for `Target::Kr16`. It
links exactly the sources it was given. A runnable image also needs the target
runtime and startup object: read those bytes, wrap them in
`krc::toolchain::Object`, and call `link`, or assemble `targets/kr32/runtime/crt0.s`
with `assemble` first. The facade never finds a runtime on its own.

## The call sequence

`compile` → `assemble` → `link` exposes the stages; `build` is the three calls in
a row and returns the listing and the linked sections. Each result has `ok`:

- `compile` returns assembly (`assembly`), the textual `.debug_info` bridge
  (`debug_info`), and, when requested, `ast_dump`, `ir_dump` and `stats`.
- `assemble` takes assembly text and returns `object` bytes and `listing` rows.
- `link` takes object bytes and returns `image`, `sections`, `symbols`, `entry`
  and `base`. It infers the target from the objects. Archives are a CLI
  container, not a `link` input: `krld` and `krc image` expand `ar` members
  eagerly before calling it, so every archive is linked whole; both accept
  `--whole-archive` as a compatibility no-op. `gc_sections` then drops unreachable
  members and sections exactly as it does for objects named directly. The two
  commands share `--layout=FILE` placement and the `--print-size` report through
  `src/tools/tool_cli.h`; the same inputs produce the same addresses, report and
  image bytes.

`Options`:

| Field | Meaning |
|---|---|
| `target` | `Kr32`, `Kr16`, `Kr64`, `Kr216`, or `Kr232`; `Kr64` has a profile but no code generator, so it is accepted up to `Stage::Ir` and `Stage::Assembly` is rejected |
| `cxx` | C++ mode; named explicitly rather than inferred from a file name |
| `exceptions` | exception handling; `false` rejects `throw`, `try`, and `catch` and suppresses cleanup landing pads, which is what `-fno-exceptions` sets |
| `rtti` | run-time type information; `false` rejects `typeid` and `dynamic_cast`, clears each vtable's reserved RTTI word and omits the class metadata those constructs alone would name, which is what `-fno-rtti` sets |
| `debug` | emit the `.debug_info` bridge into a produced VM object: KR32, KR16, and KR216 from the backend, KR232 from its assembler |
| `optimize` | `0` = `-O0`, `1` = `-O1`, `2` = `-O2` (the default), `3` = `-Os` |
| `stage` | `Syntax`, `Ir` or `Assembly`; a syntax check never reaches the backend |
| `dump_ast`, `dump_ir`, `dump_stats` | fill the matching result string; `dump_ir` and `dump_stats` are filled only when `stage` is `Ir` or later, which the CLI arranges |
| `base` | `0` selects the target default: `0x10000` for KR32 and KR64, `0x100` for KR16, `0x200` for KR216 and KR232 |
| `entry` | empty selects `main` |
| `include_paths`, `defines` | passed to the preprocessor; a define is `NAME` or `NAME=VALUE` |
| `source_name` | the debug name recorded for the translation unit |
| `source_root` | rewrite recorded source paths (ADR 0020). `compile`/`build` apply it to the debug bridge, the generated assembly and `source_name`, and require an absolute directory; `link` applies it to the bridge records it merges and accepts a relative root. A relative path is never rewritten, so passing the same root at both stages is idempotent |
| `root_maps` | external header roots mapped to stable tokens, in match order (ADR 0020): `std::vector<frontend::RecordedPathMap>` whose `from` is an absolute directory and whose `to` is a non-empty relative prefix without `.`/`..`. Every stage applies them before `source_root`; the first match wins, and a malformed map is refused before a record is written. A host maps its staged or installed sysroot so headers under it record `sysroot/include/...` instead of a host path |
| `record_absolute_paths` | opt out of the fail-closed recorded-path policy (ADR 0020's third amendment). `compile`/`build` are strict whenever `source_root` or a `root_maps` entry is set: an absolute path they would record unchanged because neither covers it — a header root, or `source_name` — is reported and the translation unit is refused, naming the path and the `root_maps` entry to add. Setting this true records such paths unchanged instead, for a debug session that wants the physical location; it changes no rewrite. `link` does not consult it and keeps its tolerant rewrite, because it may be given objects compiled without the policy |
| `gc_sections` | drop sections the entry symbol cannot reach; roots are the entry and each `.init_array`/`.fini_array`; definitions resolve strong-over-weak, first-definition, locals within their own object; collected `.cpp_except` records are pruned; F/L/G debug records whose labels are gone and V/W/I records for collected functions are dropped, while no-GC links keep every debug record |
| `section_addresses` | `NAME`/`ADDRESS` placements, as a `krld` layout file holds |
| `far_calls` | KR232: emit the wide call form for a large runtime. The debugger/project full-runtime fallback and `BuildAndRunKr232`'s `FAR_PACKAGES=ON` rows require the far-call package copies staged under `kr232/lib/debug-runtime/far`; a prefix without them fails the full retry with an error naming the directory and asking to refresh the toolchain prefix, while the fileio-first retry and narrow package rows need no far copies. The external stng recipe compiles its packages wide to match |
| `symbol_sidecar` | write the KR32 `.sym` sidecar |

`cmake/LinkRuntime.cmake` wraps this facade for KR32 and KR216 only. KR232's
normal link owns a package directory plus the runtime-dependent fallback
(packages, then `fileio_full`, then `libc_full` with far-call packages), so that
retry contract stays in `BuildAndRunKr232`, `BuildAndRunStartrekng` and the
debugger's build chains. `BuildAndRunKr232` names the narrow package directory in
`PACKAGES`; a full-runtime far-call row adds `FAR_PACKAGES=ON` and links the
copies under `PACKAGES/debug-runtime/far`, matching the debugger and project
fallback. The narrow packages remain for package-only, fileio-first and display
rows; an old prefix without the far copies fails the full-runtime path with the
`debug-runtime/far` directory named.

## Ownership and errors

An input's text is borrowed for the duration of the call; every output is owned
by the caller. A user error returns `ok == false`, diagnostics with
`file`/`line`/`column`/`line_text` already resolved, and, where there is no
source location, a non-empty `error`. `format_diagnostics` renders them in the
compiler's canonical form. A violated internal invariant still throws; no
exception is turned into an empty message.

The facade keeps no mutable global state. Source ids, type canonicalisation and
the backend's debug buffer are per call, so two builds in one process do not
observe each other. The same request produces identical bytes regardless of
working directory, time or environment.

## Listing

A [`ListingRow`](../include/krc/toolchain.h) carries a section name, the
statement's address, its encoded bytes, its text and the source line a preceding
`.Ldbg` label attributed it to. `assemble` reports the address within the section;
`build` reports the final address in the image. The facade does not choose a
`.lst` format — KR32 and kr16 keep their own — so the host renders the rows.

## The installed sysroot, runtime and tools

`cmake --install` (with the default `KRC_BUILD_TOOLS=ON`) installs `krc` and
`krld` under `<prefix>/bin`, and the target sysroot and runtime under
`<prefix>/share/krc/sysroot`. `find_package(krc-toolchain CONFIG REQUIRED)`
exports:

- `KRC_SYSROOT` — `<prefix>/share/krc/sysroot`
- `KRC_KR32_RUNTIME_DIR` — `${KRC_SYSROOT}/kr32/lib`

```text
bin/
  krc[.exe]                the compiler driver
  krld[.exe]               the linker
share/krc/sysroot/
  include/                 the shared C/C++ headers, including krc/host.h
  kr32/include/bits/       stdint.h and types.h generated for the profile
  kr32/lib/                libkrcrt.kro, display.kro, display_call.s, crt0.s, fileio.s, eh.s
  kr16/include/            the KR16 profile headers
  kr16/lib/                libkrcrt.kro, libkrcrt_host.kro, libkrcrt_fileio.kro
  kr216/include/           the KR216 profile headers
  kr232/include/           the KR232 profile headers
  kr232/lib/               the KR232 runtime objects
  kr64/include/            the KR64 profile headers
```

`krc`'s compiled-in default sysroot is its build-time path, so a host that runs
the installed tool passes `--sysroot <prefix>/share/krc/sysroot` (the package's
`KRC_SYSROOT`). With that, `krc -c` and `krld` build and link from the install
alone: no KRCompiler build tree is needed on `PATH`.

To build a runnable KR32 image, compile with `KRC_SYSROOT/include` and
`KRC_SYSROOT/kr32/include` on `Options::include_paths`, assemble the three
runtime sources, read `libkrcrt.kro` as an `Object`, and link in the order the
CLI uses — user object, `libkrcrt.kro`, `display.kro`, `display_call.s`, `fileio.s`, `eh.s`, `crt0.s` — with
`entry = "_start"`. The installed tree is self-contained: no KRCompiler source
or build tree is needed.

## Reading KDBG

A KR32 or KR16 compile produces the textual `.debug_info` bridge (`debug_info`),
and `link` converts it to `.kdbg` for the image. `krc::debug::find_kdbg_section`
locates `.kdbg` in a `.kr32` or `.kr16` and reports the container's load base;
`decode_kdbg_image` finds, decodes and rejects a payload whose recorded image
base differs from that base. `encode_kdbg`, `decode_kdbg` and the text/JSON
dumpers work on bytes and need no toolchain library.

`KdbgImage::minor_version` is `1` for a payload this writer produces and `0` for
a v1 payload; a decoder accepts both, and the v1.1 fields (`locations`, `scopes`,
`variable_info`, and a type's `base`/`element`/`element_count`/`target`) are
empty for a v1 payload. `require_kdbg_feature` reports "newer KDBG" when a caller
needs a v1.1 fact from a payload this reader cannot interpret, rather than
guessing. The JSON schema is in [symbols.md](symbols.md).
