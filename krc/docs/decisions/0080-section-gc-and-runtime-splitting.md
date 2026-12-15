# 0080 — Section-level GC and runtime splitting

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-14 |
| Scope | `krld` GC, `.cpp_except` pruning, KRO debug/source merging, link recipes, runtime packaging |
| Supersedes | — |

## Context

Each KR32 and KR216 image links its whole C runtime (`libc.kro`, about 77 KB on
KR32 and 26 KB on KR216; the latter is 39.9% of the 64 KiB address space).
KR232's package path is small (about 3.5 KB) but the full-fallback path links a
60 KB `libc_full.kro`. The investigation in
[`docs/runtime-splitting-feasibility.md`](../../../docs/runtime-splitting-feasibility.md)
measured the possible savings. It also found that `krld`'s existing section-level
GC (`--gc-sections`) was the smallest mechanism that already fits the linker:
KR216 already emits `.text.<function>` sections, while KR32/KR232 emit one
`.text` per translation unit.

The prototype exposed two defects and a coverage gap:

1. GC target resolution built one name map with `emplace` from every symbol,
   including locals. `eh.kro`'s local `__krc_eh_terminate` could therefore
   shadow `libc.kro`'s global and drop the real definition.
2. `.cpp_except` tables were kept for every retained object but their
   relocations were not traversed; an unused function with a descriptor could
   be dropped while its descriptor survived, failing with
   `symbol '<fn>' is defined but has no address in the image`.
3. `.init_array`/`.fini_array` sections were not rooted, no test row exercised
   `--gc-sections`, and the documentation claimed archive members were selected
   lazily when `krld` actually links every member.

## Decision

1. **Use section-level GC, not a managed archive, as the first mechanism.**
   `--gc-sections` becomes the supported way to drop runtime code/data. No
   archiver, lazy member extraction, or new container format is introduced.
   Archive members remain eagerly linked; `docs/object.md` states this.
2. **GC target resolution follows the final link rules:** locals resolve only
   within their own object; globals and weak definitions use the existing
   strong-over-weak, first-definition resolution. The GC map is built from that
   resolution rather than from a flat symbol walk.
3. **`.cpp_except` is pruned after text collection.** Descriptor records for
   collected functions are removed, surviving records are rebased into one
   contiguous table, and `__krc_eh_start/end` bound the result. `krld` parses
   the KR32, KR216 and KR232 descriptor formats; malformed or unknown tables
   fail loudly.
4. **Roots.** Every `.init_array` and `.fini_array` section is a root and its
   relocations are traversed. Synthetic symbols (`__heap_start`,
   `__krc_eh_start`, `__init_array_start/end`) remain post-GC layout artifacts
   and are targets only from already-reachable sections. Weak/strong startup,
   `atexit` and KR232 unwinder stubs resolve by the canonical rules independent
   of input order.
5. **Debug data follows retained functions.** `merge_debug_records` skips
   collected objects, and V/W/I records inside a retained object are attributed
   to their function's text section and dropped when GC removes that section.
   F/L/G records already disappear with their labels; no-GC links stay
   byte-identical. A non-clone KR216 display-name collision can still leave a
   dropped definition's V/W records addressable under the shared display name.
6. **GC defaults are per target and opt-out where enabled.** KR216 and KR232
   turn `--gc-sections` on by default in their build recipes, the display/guest
   builders and the debugger/project build chain; `GC_SECTIONS=OFF` or
   `ld.gc_sections=false` opts out, and explicit no-GC rows keep the escape hatch
   tested. KR32 and the raw `krld --gc-sections` flag remain opt-in until
   function sections or a lazy archive justify the churn.
7. **KR232 function sections and far-package fallback.** The KR232 backend emits `.text.<symbol>` per
   function and returns to the named section after `.cpp_except`; the assembler
   accepts dynamic text sections and records real section names, and the object
   writer drops the empty base `.text` when named sections exist. `.cpp_except`
   pairing reuses the linker pruning. KR232's full-runtime fallback tries
   `fileio_full` alone before compiling/linking `libc_full`, then falls back to
   the full wide runtime when symbols remain; GC makes narrow calls viable for
   large retained subsets.
8. **Coverage:** unit cases pin canonical resolution, local/global collision,
   strong-over-weak, first weak, KR216/KR32/KR232 descriptor pruning,
   `.init_array`/`.fini_array` roots and debug filtering; CTest rows run GC and
   no-GC controls for C, C++ EH, cleanup, destructors, `.init_array`, archives,
   KR32 `atexit` and KR232 weak overrides.

## Consequences

- No object, KRO, ABI or ISA change. GC is a link-time transformation; no-GC
  image bytes are unchanged (nine SHA-256 comparisons before/after the fix).
- Measured KR216 retained payload falls from 26,183 B to 63 B for `min`, from
  26,310 B to 654 B for `malloc`, from 26,232 B to 9,871 B for `printf_int`,
  and from 30,833 B to 2,190 B for `cpp_string`; C++ vector/RTTI now link in
  native input order (2,109 B / 538 B). The `min` heap start moves from
  `0x686C` to `0x0240`, reclaiming roughly 16–26 KB for programs.
- KR232 full-runtime images now shrink from 59,504 B loaded without GC (56,118 B
  with object-level GC only) to 16,466 B (`printf`/`malloc`), `malloc`-only to
  1,867 B and the `putchar` fallback to 235 B; file size remains debug-heavy
  because kept objects carry object-wide debug records. KR32 still needs
  function sections/dynamic sections in its assembler for comparable splitting.
- Section naming `.text.<fn>` remains target-specific; this decision does not
  mandate function-level data splitting or an archive format.
- The archive claim in `docs/object.md` is corrected; lazy archive extraction
  remains a possible later design, evaluated in the report.
- KR216 internal/weak functions now carry per-object debug identities, and GC
  links coalesce contiguous line runs and drop unreferenced sources, types and
  local statics (task-129). Retained types/lines/statics and exported globals stay;
  KR32's retained `.debug_info` bridge is not trimmed.
- KR32 now emits per-function `.text.<fn>` sections (task-128); KC/KR32 GC stays
  opt-in and no-GC bytes/addresses change with the named-section layout. Lazy
  archive extraction remains deferred; archives stay eager.
