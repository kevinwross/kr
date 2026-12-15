# Runtime splitting P4: V/W debug filtering and the next-split decision

Status: task-120 implementation and decision record, extended by task-130 with the
P3 link-surface and archive decision in §4. Measurements are Windows MSVC Debug in
`build/gc-fix`; §1–§3 were taken at tip `e4df939` (plus the concurrent task-120
edits), §4 at tip `57fed9b`. The feasibility report, ADR and implementation log
remain owned by root/task-113; this note records the measurements and the
decisions those documents should fold in.

## 1. Per-function V/W debug filtering

### What changed

`linker::merge_debug_records` now resolves each `V`/`W`/`I` record's function field
to the text section that owns the function and drops the record when GC removed that
section. The mapping is built per object from the function's text symbol
(KR32/KR232), the `F` record's display name and begin label, and the `K` record's
function identity and begin label (KR216). Unrecognised function fields (for
example a hand-written bridge with no F/K records) are kept.

The filter only runs when a GC plan exists. With GC off every record is merged
exactly as before, so no-GC images are byte-identical. The retained `V`/`W`/`I`
records and their `K`/`F` anchors are unchanged; only records for collected
functions disappear.

### Measurements

`kdbg` is the `.kdbg` section size; loaded bytes exclude `.kdbg` and `.debug_info`.
KR32 has no per-function text sections (its `.text` stays one section per object),
so V/W filtering is intentionally a no-op there.

| Image | Loaded B | File B before → after | KDBG B before → after | Vars before → after |
|---|---:|---:|---:|---:|
| KR232 full GC (`krc_run_kr232_gc_full`) | 16,466 | 187,450 → 154,287 | 169,941 → 136,778 | 690 → 116 |
| KR232 weak/strong GC | 3,262 | 67,419 → 28,663 | 63,270 → 24,514 | 690 → 18 |
| KR232 unused-descriptor GC | 3,581 | 75,613 → 32,503 | 71,113 → 28,003 | 764 → 21 |
| KR216 `gc_puts` | 576 | 24,104 → 7,150 | 23,025 → 6,071 | 309 → 10 |
| KR216 `gc_exception_cleanup` | 7,407 | 52,939 → 38,592 | 43,863 → 29,516 | 298 → 42 |
| KR216 `gc_unused_descriptor` | 2,193 | 29,988 → 13,023 | 27,103 → 10,138 | 322 → 22 |
| KR216 guest `cpp_exceptions` | 1,553 | 24,149 → 9,804 | 21,978 → 7,633 | 272 → 16 |
| KR216 guest `hello` | 574 | 24,197 → 7,243 | 23,120 → 6,166 | 309 → 10 |
| KR216 guest `cpp_containers` | 3,737 | 42,251 → 24,251 | 37,221 → 19,221 | 362 → 47 |
| KR32 `atexit_gc` | 74,312 | 952,757 → 952,757 | 221,797 → 221,797 | 653 → 653 |

Indirect variables for collected KR232 functions also disappear (15 → 0 in the
three KR232 GC images above). Retained indirect records stay: the by-value
aggregate tests report 4, 1 and 1 indirect variables respectively
(`aggregate_argument_ownership`, `nested`, `struct`). Kept functions' variables
remain in every image, and the controlled two-function fixture
(`gc_unused_function.c`) shows only `main.visible` under GC and both
`main.visible` and `unused_library_function.hidden` under `GC_SECTIONS=OFF`.

No-GC controls are unchanged in size and record counts:

| Image | Loaded B | File B | Vars |
|---|---:|---:|---:|
| KR232 full no-GC | 59,504 | 617,278 | 762 |
| KR216 `puts` no-GC | 26,213 | 132,427 | 309 |
| KR32 `atexit` no-GC | 77,140 | 1,004,591 | 694 |
| KR32 `puts` no-GC | 77,060 | 1,003,767 | 694 |

Byte checks with the pre-change canonical linker (`bin/debug/krld`, revision
`b17e58a`) and the new linker, linking the same no-GC inputs, are identical:
KR216 `puts` `E9A9135D…D80A7C`; KR232 crt0 + program + packages + `libc_full` +
`fileio_full` `F77A0C14…E5B03A`.

### Remaining limit

`I` records are filtered with `V`/`W`. The filter keys on the function identity in
the record; a KR216 non-clone display-name collision where one definition is
collected and another retained can leave the dropped one's records addressable by
the shared display name. Clones use their unique debug id and are filtered
correctly. Fixing the collision would require a producer-side function identity;
not changed.

## 2. Next-split decision

**Decision: KR32 function/dynamic sections is the next split mechanism by value,
but it is deferred to a dedicated follow-up after P4. Lazy archive extraction is
not next; archives stay eager. KR232 `.data` splitting and narrow-first fallback
are also deferred on measurement.**

### KR32 function/dynamic sections — strongest value, not safe in P4

Measured current image (`atexit_gc_linked.kr32`): loaded **74,312 B** (`.text`
68,364 + `.data` 1,608 + `.cpp_except` 4,340), file 952,757 B, 217 functions.
No-GC is 77,140 B loaded / 1,004,591 B file, so current GC saves only **2,828 B**
(the unreferenced display object). The report's per-function model estimates
**56.6–75.1 KB** saved per image (and up to 4.64 KB more if descriptors are
pruned), consistent with 68.3 KB of monolithic text in the measured image.

That is the biggest remaining win, but not safe in this task: KR32's assembler
uses a fixed `Section { Text, Data, Exception }` layout and one text string;
`kr32_backend.cpp` emits one `.text`; `libkrcrt.kro` is built as one object from
the 86,600 B `libc.c`; and changing the layout churns KR32 images, debugger
fixtures/goldens, the VM images and runtime recipes. KR32 is also memory-rich
(74 KB is 0.06% of 128 MiB), so this is an image-size/cleanliness win, not a fit
win. Recommended follow-up: make sections dynamic, emit `.text.<fn>`, keep
`.cpp_except` pruning, rebuild `libkrcrt.kro`, regenerate KR32 fixtures/goldens,
and re-measure.

### Lazy archive extraction — measured, not next

Eager no-GC archive probe (`gc_archive_main` + archive holding `gc_archive_used`
and `gc_archive_unused` with its 4 KiB table):

| Link | Loaded B | File B | KDBG B |
|---|---:|---:|---:|
| Eager no-GC (archive input) | 30,370 | 137,459 | 102,853 |
| Same program naming only the used member | 26,229 | 132,756 | 102,407 |
| Eager with `--gc-sections` | 109 | 1,301 | 913 |

Lazy extraction would save **4,141 B loaded** and **4,703 B file** on that no-GC
link, i.e. the unused member's 4,104 B data + 37 B text. The GC link already drops
it. Against that, lazy extraction changes no-GC archive semantics, needs an archive
symbol index, unresolved-symbol worklist, pull order, `--whole-archive` escape and
dependency closure, and has the known weak/startup hazard: `crt0.s`'s weak
`__krc_run_atexit` can satisfy the reference and suppress libc's strong member,
silently disabling atexit; KR232's weak unwinder stubs have the same shape.
`krc image` accepts `--gc-sections` (opt-in, like `krld`) and archives on the
same eager-expansion terms as `krld` (task-121), so the CLI surface is aligned;
lazy extraction remains deferred. Keep archives eager; pursue only with a
managed-library spec and weak/startup tests.

### KR232 `.data` splitting — measured upper bound, deferred

| GC image | `.data` B | Loaded B | Data share |
|---|---:|---:|---:|
| Full `printf`/`malloc` | 1,449 | 16,466 | 8.8% |
| `malloc`-only | 1,387 | 1,867 | 74.3% |
| Weak/strong | 1,432 | 3,262 | 43.9% |
| Unused-descriptor | 1,408 | 3,581 | 39.3% |
| `putchar` fallback | 5 | 235 | 2.1% |

Whole-object data keeps at most ~1.4 KB per libc-full image even if every data
symbol were pruned; the `malloc`-only image is the only case where this is a large
fraction. The runtime state symbols (`heap_next`, `free_head`, `krc_errno`,
stdio streams, atexit lists, locale/time/static buffers) are shared, and the
backend change would touch `kr232_backend.cpp`, which allocator task-122 is
currently editing. Defer; revisit only if small-image size becomes a stated goal.

### Narrow-first fallback — measured, not worth changing now

With per-function sections and GC, narrow calls link and run for the full
`printf`/`malloc` image: far 16,466 B loaded vs narrow 16,276 B (−190 B, 1.15%);
`malloc`-only far 1,867 B vs narrow 1,858 B (−9 B). Without GC the same full-runtime
narrow link fails with a 2-byte relocation overflow (e.g. `.text.strtol` →
`digit_value`). The debugger fallback still compiles the full runtime wide. The
byte saving is too small to justify a narrow-then-wide retry and its extra compile;
keep the wide fallback and revisit only if narrow call encoding becomes a goal.

## 3. Files and tests

- Linker filtering: `krc/src/linker/linker.cpp`.
- Tests/fixture: `krc/tests/CMakeLists.txt`, `krc/tests/fixtures/c/gc_unused_function.c`
  (renamed from `kr232_gc_unused_function.c`), new KR232/KR216 GC and no-GC dump rows
  for `main.visible` / `unused_library_function.hidden`.
- User-visible contract: `krc/docs/krc-user-manual.md` (V/W/I filtering and no-GC
  behaviour).
- Measurements: `build/gc-fix/measure/p4-before.tsv`, `p4-after.tsv`.

## Update after tasks 128/129 (2026-12-14)

The deferred KR32 function/dynamic section mechanism landed as task-128: each
function is emitted in `.text.<fn>`, the assembler's section indices are dynamic,
and GC drops unreachable KR32 functions and their descriptors. Measured runtime
savings are 57.6–76.2 KB (puts 75,276→2,067 loaded; atexit 75,356→2,167;
display 79,772→5,907); no-GC loaded byte counts are unchanged, but section-order
layout and file sizes change (one header per function). KR32 GC remains opt-in.

Task-129 closed the debug-identity and file-size follow-through: KR216 internal
and weak functions use per-object debug identities, and GC links coalesce
contiguous line runs and drop unreferenced sources/types/local statics. KR232 full
GC is 40,855 B file / 23,346 B KDBG for 16,466 loaded bytes (down from 154,287 /
136,778); no-GC KDBG is unchanged.

## 4. P3 link surface and archive decision (task-130)

Measurements are Windows MSVC Debug in `build/gc-fix` at tip `57fed9b`.

### Layout and size-report parity

`krc image` and `krld` share `krc/src/tools/tool_cli.h`: address parsing (decimal or
`0x` hex, overflow refused), the `NAME ADDRESS` layout-file reader, and the
`--print-size` renderer. Both commands now accept `--layout=FILE` and
`--print-size`; `--base` uses the same grammar. The row
`krc_image_layout_and_print_size_match_krld` moves `.text` to `0x12000` through a
layout file, compares the two tools' size reports and the container bytes
(`.text 0x12000 size=8 align=4`; images match). Invalid layout paths and lines
report the same text under each command's `krc image:`/`krld:` prefix.

### `--whole-archive`, lazy extraction and the archiver

**Decision: archives stay eager; lazy extraction and an in-tree archiver are not
adopted. `--whole-archive` is accepted by both `krld` and `krc image` as a
compatibility no-op, because every archive member is already linked whole.** The
flag makes link lines written for a lazy linker work unchanged; it adds no
behaviour, and no `--no-whole-archive` exists. If lazy extraction is ever adopted,
the flag becomes the escape hatch and needs the index/worklist semantics below.

Re-measured archive probe at this tip (`gc_archive_main.c` + archive holding
`gc_archive_used` and `gc_archive_unused` with its 4 KiB table; loaded bytes
exclude `.kdbg`/`.debug_info`):

| Link | Loaded B | File B | KDBG B |
|---|---:|---:|---:|
| Eager archive, no GC | 30,413 | 137,829 | 103,135 |
| Same program naming only the used member, no GC | 26,272 | 133,113 | 102,676 |
| Eager archive, `--gc-sections` | 109 | 1,085 | 697 |
| Used member only, `--gc-sections` | 109 | 1,085 | 697 |

Lazy extraction would save **4,141 B loaded, 4,716 B file and 459 B KDBG** on the
no-GC link — the unused member's 4,141 loaded bytes — and **0 B** with GC, which
already drops the member (`krc_run_kr216_gc_archive`, `krc_run_kr216_image_gc_archive`
and `krc_run_kr216_image_whole_archive` all report 137,829 no-GC / 1,085 GC; the
whole-archive row proves the flag leaves both images unchanged). Against that
saving, lazy extraction changes no-GC archive semantics and needs an archive
symbol index, an undefined-symbol worklist, deterministic pull order,
weak/strong resolution and `--whole-archive`/`--no-whole-archive` pairing, plus
the known startup hazards: `crt0.s`'s weak `__krc_run_atexit` can satisfy the
reference and suppress libc's strong member, and KR232's weak unwinder stubs have
the same shape. Section GC already reaches the unused member whenever the program
is GC-linked. Not justified; keep archives eager and close this part. The
archiver question is closed with it: no producer is needed while the loader is
eager.

### BuildAndRunKr232 full rows and the far-package fallback

`BuildAndRunKr232` full-runtime rows now pass `FAR_PACKAGES=ON`, which links the
far-call package copies under `PACKAGES/debug-runtime/far` — the same package set
the debugger and project full-runtime fallback links. Earlier full rows used the
narrow packages with wide program/runtime objects; that combination is not the
production fallback. Narrow package-only, fileio-first and display rows keep the
narrow package directory. On the same full objects:

| Link | File B | Loaded B | KDBG B | KDBG counts |
|---|---:|---:|---:|---|
| Full GC, narrow packages | 40,865 | 16,475 | 23,347 | 44 functions, 520 lines, 116 vars, 12 types, 12 symbols |
| Full GC, far-call packages | 40,865 | 16,475 | 23,347 | identical (packages collected) |
| Full no-GC, narrow packages | 619,427 | 59,524 | 547,844 | 275 functions, 19,958 lines, 763 vars, 79 types, 39 symbols |
| Full no-GC, far-call packages | 619,529 | 59,626 | 547,844 | identical records; +102 B loaded/file |

The far copies cost 102 B loaded/file on the no-GC full image because wide calls
encode larger; GC collects the packages, so the GC image is byte-identical under
either package set. The trim fixture's GC image is 36,414 B file / 20,559 B KDBG /
14,979 B loaded; its no-GC far-package control is 618,105 B / 546,545 B / 59,395 B
with 458 vs 19,888 line records.

An old prefix with narrow packages and full-runtime sources but no
`debug-runtime/far` now fails the full-runtime build with the missing directory
named and `refresh the toolchain prefix for the full-runtime fallback`;
`krc_kr232_old_prefix_fails_explicitly` pins that recipe, and the debugger and
project fallbacks use the same wording. The fileio-first retry still needs no far
copies and keeps the narrow packages; manual `libraries` inputs are untouched.

### Rows and limits

New rows: `krc_image_layout_and_print_size_match_krld`,
`krc_run_kr216_image_whole_archive`, `krc_kr232_old_prefix_fails_explicitly`
(+3 `krc_` rows). No `--no-whole-archive`; no archiver; lazy extraction and
archive-index work remain closed as a decision rather than a deferred
implementation. `krc image` still reads layout files only in the `--layout=FILE`
form (matching `krld`) and applies them before assembling inputs; the resulting
image/layout contract is identical. The feasibility report and implementation log
are updated by root/task-113, not here.

## Small-image decision (task-132, P5)

KR232 `.data` remains one section per object. Measured retained data is 1,387–1,449 B:
8.8% of the full `printf`/`malloc` GC image (16,466 B), 74.3% of `malloc`-only
(1,867 B), 43.9% of weak/strong (3,262 B), 39.3% of unused-descriptor (3,581 B)
and 2.1% of `putchar` (235 B). The upper bound for data splitting is that whole
section, and it would add data-symbol/weak/debug handling to the KR232 backend and
assembler. Narrow-first linking with GC saves 190 B on full `printf`/`malloc`
(16,276 vs 16,466) and 9 B on `malloc`-only; without GC narrow full-runtime linking
still overflows rel16. With no explicit small-image target, both changes are
declined on measurement; revisit only if a minimum-image requirement is set.
