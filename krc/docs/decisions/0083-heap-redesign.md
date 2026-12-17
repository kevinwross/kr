# ADR 0083 — Heap redesign: O(1) free, KR232 guard band and user allocator

Status: accepted (2026-12-17; implemented in task-200, verified on Windows Debug 1685/1685 before the final gate)
Date: 2026-12-17
Owners: heap-redesign (runtime + linker); lead integrates.

## Context

The shared family heap (`krc/targets/common/runtime/heap.inc`) served KR32, KR216 and
KR232 over the linker's `__heap_start..__heap_end`. Task-167 recorded four limits:

1. `free` is O(n): there is no footer, previous pointer or boundary tag, so `free`
   scans the address-ordered free list to find its insertion point and physical
   predecessor.
2. The heap is not compacted: external fragmentation can refuse a request that
   would fit after moving live blocks.
3. The KR232 heap has no stack guard band: the linker gave every target
   `__heap_end = 0x08000000` and the kernel stack grows down from reset SP
   `0x08000000`; a large heap and a deep kernel stack meet in kernel RAM.
4. KR232 user images have no allocator: a user image at `0x08000000` ends at or
   above `__heap_end = 0x08000000`, so its heap is empty, and `libc_user.c`
   linked no `malloc`/`free`/`calloc`/`realloc`/`_heapwalk`.

The constraints were: preserve the ABI and KDBG, the shared heap's block layout
(4-byte `{size, next}` header with 2-byte requests on KR216; 8-byte header with
8-byte requests on KR32/KR232), the existing `_heapwalk`/`struct heap_info`
surface and every existing heap test; keep the shared source one file included
by all three runtimes; do not regress the KR232/other target rows.

## Decision

Keep the header layout and allocation outcomes, and add free-side metadata in
the unused words:

* **Free flag.** Bit 0 of the `size` word is the free flag. Sizes are always
  aligned (2 on KR216, 8 on KR32/KR232), so the bit is otherwise zero and the
  size word keeps its width and position. `_heapwalk` masks it out.
* **Allocated blocks.** The `next` word of an allocated block is its physical
  predecessor when that predecessor is free, otherwise 0. It is read and
  verified in `free` (free flag and adjacency) and is updated in O(1) at the
  physical successor whenever a block's state or size changes.
* **Free blocks.** `header->next` is the free-list next pointer and the first
  payload word is the free-list previous pointer. The smallest free payload is
  one alignment unit (2 bytes on KR216, 8 on KR32/KR232), which equals or
  exceeds the pointer size on every target, so the back-link always fits —
  including the 2-byte KR216 split remainder that the family test pins. The
  free list is a doubly-linked **unordered** list. Adjacent free blocks never
  exist: every `free` coalesces with both physical neighbours before returning.
* **O(1) `free`.** Read the physical predecessor from the header's `next`,
  probe the physical successor at `header + header_size + size` (aligned, and
  below `heap_next`), unlink a free successor through its own list links, and
  either merge into the free predecessor (which keeps its list position) or
  push the merged block at the head. Any merged block that reaches the bump
  cursor is returned to the top region. No loop, no search.
* **`malloc` keeps observable first fit.** It scans the unordered list and
  takes the lowest-address free block that fits, which is the block an
  address-ordered first-fit list would have taken, with the same split rule
  (split only when the remainder holds a header plus one aligned payload;
  otherwise the block keeps its full recorded size). The free-list order is
  not observable through `_heapwalk` (only aggregates are reported) or through
  allocation results. The scan is O(n) in free blocks, the same worst case
  first fit always had; the per-block work was reduced (inline masked size
  compare, single best-address register) after measurement.
* **Fresh blocks.** Requests round up to the alignment with a minimum of one
  alignment unit, so a zero-byte request still occupies a payload word (it can
  never overlap the next header) and no free block can be smaller than its
  metadata. The block below `heap_next` is always allocated or absent, so a
  fresh block records no free predecessor.
* **In-place `realloc`.** `realloc` grows a block into the top region or an
  immediately following free block (splitting the remainder when it is large
  enough), and shrinks in place by splitting off a free remainder, coalescing
  it with a free successor when the old block was followed by one. Otherwise
  it keeps the family allocate-copy-free shape. `realloc(p, 0)` still allocates
  a distinct non-null replacement, copies nothing, frees `p` and returns the
  replacement. A failed request leaves the original intact.
* **Compaction tradeoff.** A C allocator cannot compact live blocks: the
  program may hold a block's address in a register, a stack slot, a global or
  memory the runtime cannot see, and moving the block would silently
  invalidate those pointers. The safe alternatives are the ones implemented:
  every free coalesces immediately, top reclamation returns trailing blocks to
  the cursor, `realloc` avoids a move and a new hole when adjacent space
  allows, and `malloc` reuses the lowest-address fit. External fragmentation
  can still refuse a request that moving live blocks would fit. This is a
  documented product limit, not a silent omission; `heap_reuse.c` pins both the
  refusal and the recovery after coalescing.
* **KR232 stack guard band (linker).** For KR232 kernel images
  (`base != 0x08000000`): `__stack_top = 0x08000000` (the reset SP),
  `__stack_limit = 0x07FF0000`, `__heap_end = __stack_limit`. The 64 KiB below
  the stack top is the kernel stack reservation; the heap cannot enter it. For
  KR232 user images (`base == 0x08000000`): user RAM is
  `0x08000000..0x0FFFFFFF` and the kernel enters user mode with SP
  `0x0FFFFFF0`; the linker sets `__stack_top = 0x10000000`,
  `__stack_limit = 0x0FFF0000`, `__heap_end = __stack_limit`, and
  `__heap_start = align_up(image_end, 4)`. The user stack keeps its 64 KiB
  reservation below the top of user RAM and the heap spans the user image tail
  up to it. KR32 (stack above `0x08000000`) and KR216 are unchanged.
* **KR232 user allocator.** `libc_user.c` includes `heap.inc` with the same
  parameters as `libc_full.c` (8-byte alignment, 32-bit size word). `calloc`
  clears through the family `SYS 6` memory hypercall above 32 bytes, which the
  kernel validates against user RAM; no kernel allocator is involved.

All new helpers keep the two existing static symbols (`heap_next`,
`free_head`) and add no static data, so the GC-pruned rows still drop the
allocator text and data when a program never allocates.

## Invariants

1. No two physically adjacent free blocks exist after any operation.
2. Every allocated block's `next` is its physical predecessor exactly when that
   predecessor is currently free and adjacent; otherwise it is 0. It is
   maintained by updating the physical successor of the block whose state or
   extent changed (free, merge, split, in-place realloc).
3. Free-list blocks never touch the top cursor; a merged block reaching
   `heap_next` leaves the list and moves the cursor down.
4. The block immediately below `heap_next` is allocated or absent.
5. `size` is aligned and bit 0 is the free flag; `_heapwalk` masks it.
6. Free-list `payload[0]` (previous) and `header->next` (next) are valid for
   every free block, including the smallest split remainder.

## Complexity

| Operation | Before | After |
|---|---|---|
| `free` | O(free blocks): scan for insertion point and predecessor | O(1) |
| `malloc` | O(first fitting position), worst O(free blocks) | O(free blocks) full scan, lowest-address fit |
| `realloc` grow/shrink | always allocate-copy-free | O(1) when adjacent space/top allows; otherwise allocate-copy-free |
| `_heapwalk` | O(free blocks) | O(free blocks) |

The `malloc` worst case is unchanged; its best case is slower when the first
free block fits but a lower-address fitting block exists later. Measurement
quantifies that trade-off.

## Measured before/after

Old = `bin/debug` `krc`/`krld` + HEAD `heap.inc` baseline runtime (older heap
only; the current toolchain sources around it); new = this tree. VM step counts
from `--stats`; every run exited 42. Bench sources are under
`build/heap-redesign/bench/` (measurement only, not committed).

| Benchmark | KR32 old → new | KR216 old → new | KR232 old → new |
|---|---|---|---|
| Free scaling: 384 × 16-byte holes; 384 blocks above them freed (old scans the list per free) | 3,567,031 → 1,508,769 (−57.7%) | 8,668,381 → 3,549,328 (−59.1%) | 8,230,218 → 3,747,385 (−54.5%) |
| Realloc churn: 300 × (A32, B32, G32; free B; realloc A into A+B) | 432,446 → 385,046 (−11.0%) | 751,982 → 499,681 (−33.6%) | 682,643 → 508,645 (−25.5%) |
| Mixed stress: 384 holes + 384 rounds of malloc(16) lowest-hole reuse and malloc(32) full scan | 12,977,738 → 14,711,075 (+13.4%) | 28,802,222 → 31,840,182 (+10.5%) | 26,538,603 → 23,029,389 (−13.2%) |

The mixed stress row is the malloc trade-off: `malloc` still scans every free
block to prove the lowest-address fit, whereas the old list could stop early
when a low-address block fitted; the free and realloc benchmarks show the
free-side win.

Linker map symbols (`build/heap-redesign/maps/`):

| Image | Symbol | Old | New |
|---|---|---|---|
| KR232 kernel probe | `__heap_start` | 0x00000220 | 0x00000220 |
| | `__heap_end` | 0x08000000 | 0x07FF0000 |
| | `__stack_top` | 0x08010000 | 0x08000000 |
| | `__stack_limit` | 0x08000000 | 0x07FF0000 |
| KR232 user probe | `__heap_start` | 0x08000018 | 0x08000018 |
| | `__heap_end` | 0x08000000 (below the start: empty heap) | 0x0FFF0000 |
| | `__stack_top` | 0x08010000 | 0x10000000 |
| | `__stack_limit` | 0x08000000 | 0x0FFF0000 |

KR32 and KR216 symbol sets are unchanged (`0x08010000`/`0x08000000` and
`0xF000`/`0xE000`).

KR232 user allocator: linking `user-heap.c` against the old `libc_user.c`
fails with `krld: undefined symbol '_heapwalk'` (no allocator symbols); with
this change it links and runs under the sample kernel: exit 0, transcript
`user heap ok`, 306,122 steps. The 32 MiB block occupies
`0x0800xxxx..0x0A00xxxx` in user RAM; `calloc` clears through SYS 6; a request
for the whole heap and `~0u` are refused; churn returns the heap to empty.
The existing `user-memory` image grows by 0x1118 (4,376) bytes for the
allocator (`__heap_start` 0x081D8178 → 0x081D9290) and still passes; the
`user-sleep` image is rebuilt the same way.

## Compatibility

* **ABI/KDBG**: unchanged. No image section, symbol type or KDBG record is
  added or moved. Linker changes only alter synthetic `__stack_*`/`__heap_*`
  values for KR232; KR32/KR216 are byte-identical for the same inputs. KDBG
  `image_base` handling is untouched.
* **`_heapwalk`**: same `struct heap_info`, same fields and semantics (bounds,
  `total_bytes`, `top_bytes`, free-block count/sum/extremes/mean; 0 on empty
  list; -1 for null). The list is now unordered; the fields are aggregates an
  address-ordered walk would report identically. `heap.inc` comments and the
  `stdlib.h` comment should drop "address-ordered" when docs are updated.
* **Layout/tests**: header size, alignment, split boundary, top accounting and
  `_heapwalk` numbers are unchanged; `heap_family.c`, `heap_calloc.c`,
  `heap_exhaustion.c`, `heap_cpp.cpp`, the KR216 heap rows, `heap_above_code`
  and the GC-pruned rows pass unchanged.
* **Zero-byte requests**: now occupy one alignment unit rather than zero
  payload bytes, so every block has a payload word and cannot overlap the next
  header. `realloc(p, 0)` still returns a distinct non-null replacement.

## Tests and rows

New fixtures (all exit 42 unless noted):

* `krc/tests/fixtures/c/heap_reuse.c` — in-place realloc grow into a free
  successor and back, shrink/grow with an allocated guard, in-place top
  growth/shrink, split-remainder reuse, and the external-fragmentation refusal
  plus recovery after coalescing.
* `krc/tests/fixtures/c/heap_stress.c` — 600-round mixed churn over 32 slots
  including unaligned requests, then 128 non-adjacent 16-byte holes with 128
  target frees whose neighbours are allocated; markers, hole survival and
  final top reclamation.
* `krc/tests/fixtures/c/heap_guard.c` — `__heap_end == __stack_limit`,
  stack reservation size, KR232 `__stack_top == 0x08000000` and heap limit
  64 KiB below it, whole-heap refusal, filling to the limit (last byte before
  `__heap_end`, sub-header top remainder, next allocation refused).
* `krc/tests/fixtures/c/heap_free_scaling.c` — the free-cost shape above,
  with hole/guard/target markers and full coalescing back to the top.
* `vm/kr232/tests/fixtures/user-heap.c` — user-mode heap: bounds in user RAM
  and below the 64 KiB user stack reservation, `_heapwalk`, reuse, coalescing,
  32 MiB block, calloc via SYS 6, in-place realloc, exhaustion refusal, churn;
  prints `user heap ok`, exit 0.

Suggested rows (not added; CMakeLists/row-counts are lead-owned):

* 16 shared-heap rows — reuse the existing `shared_heap` blocks in
  `krc/tests/CMakeLists.txt` with `for f in reuse stress guard free_scaling`:
  - KR32: `krc_link_kr32_shared_heap_${f}` (LinkRuntime: `${KRC_STAGE_RUNTIME}/libkrcrt.kro`,
    `${KRC_STAGE_RUNTIME}/crt0.s`, source `fixtures/c/heap_${f}.c`,
    output `kr32_heap_${f}_linked.kr32`) and `krc_run_kr32_shared_heap_${f}`
    (RunKr32Image, `EXPECT_EXIT=42`, `MAX_STEPS=40000000`, DEPENDS the link row).
  - KR216: `krc_run_kr216_shared_heap_${f}` (BuildAndRunKr216, `RUNTIME=targets/kr216/runtime`,
    source `fixtures/c/heap_${f}.c`, `WORK=krc_run_kr216_shared_heap_${f}`,
    `EXPECT_EXIT=42`, `MAX_STEPS=20000000`).
  - KR232: `krc_run_kr232_shared_heap_${f}` (BuildAndRunKr232, `CRT0=targets/kr232/runtime/crt0.s`,
    `LIBC=targets/kr232/runtime/libc_full.c`, `EXTRA=targets/kr232/runtime/fileio_full.s`,
    `INCLUDE=${KRC_STAGE_SYSROOT}/kr232/include`, `FAR_CALLS=ON`,
    `WORK=krc_run_kr232_shared_heap_${f}`, `EXPECT_EXIT=42`, `MAX_STEPS=40000000`).
* One KR232 user-allocator row, `kr232_kernel_user_heap` in
  `vm/kr232/CMakeLists.txt`, using `CheckKr232Kernel.cmake` with
  `KERNEL=${KR232_KERNEL_IMAGE}`, `PROGRAM=${KR232_FIXTURE_DIR}/user-heap.kr232`,
  `EXPECT_EXIT=0`, `EXPECT_TRANSCRIPT=user heap ok`, `MAX_STEPS=1000000`
  (measured 306,122 steps). `vm/kr232/cmake/BuildKr232Fixtures.cmake` gains,
  after the user-memory/user-sleep entries:
  `compile("${OUT}/user-heap.o" "${fixtures}/user-heap.c")` and
  `link("user-heap.kr232" --base=0x08000000 --entry=_start "${OUT}/user-heap.o"
  "${OUT}/crt0_user.o" "${OUT}/syscall.o" "${OUT}/libc_user.o")`.
* Suggested unit assertions in `test_linker.cpp` for the KR232 kernel/user
  bounds (not edited here to avoid overlapping the compiler workstreams).

Evidence run in `build/team-heap-redesign` (MSVC Debug, final heap.inc):
existing heap rows 25/25; new fixtures all exit 42 on KR32/KR216/KR232 and
user-heap exit 0 (manual recipes matching the row scripts); runtime/consumer
rows 12/12 (`krc_kr232_runtime`, `kr216_guest_runtime` and C++ guests,
`kr32_run_cxx_libc`/`_matrix`/`_balanced_tree`, KR232 GC/no-GC full,
`kr232_kernel_memory`/`_sleep`/`_calls`); `krc_tests` 765/765 on the current
tree (an earlier 749/750 run failed only in an unrelated in-flight
`test_irgen` row that has since been fixed); linker-filtered unit cases 7/7.

Rechecked after task-207's backend fix with the current `krc`/`krld` in
`build/team-heap-redesign`: KR232 `heap_guard` and `heap_reuse` exit 42, KR32
`heap_guard`/`heap_reuse` exit 42, and the KR232 kernel map still gives
`__heap_end = __stack_limit = 0x07FF0000`, `__stack_top = 0x08000000`
(`krld` built 04:05 from the changed `linker.cpp`). A `heap_guard` exit 4 on
KR232 is the stale-linker signature (`__stack_top` 0x08010000 /
`__stack_limit` 0x08000000): rebuild `krld` and `krc` in the build tree (the
`krc image` path links in-process, and `BuildAndRunKr232` uses
`$<TARGET_FILE:krld>`). A stale staged `libkrcrt.kro` is the corresponding
KR32 signature; rebuild `krc_target_runtime_kr32` or the full tree.

A broad `ctest -R "kr232_"` run (190 rows) passed 186/190; the four failures
were not heap rows: `krc_run_kr232_negative_zero_printf` and
`krc_run_kr232_float_ebg_negative_zero` (task-198/G-240 printf rows whose
transcript wraps differently in the display grid),
`kr232_fixture_drift` (`display-stdio.kr232` was rebuilt while
`libc_full.c` was edited concurrently at 04:58), and
`krdbg_kr232_fixtures_match_source` (`symbols_cpp.kr232`, which links no heap
code, differed from concurrent compiler edits). Fixture regeneration at the
integration tip should clear the two drift rows.

## Residuals and follow-ups

* **No moving compaction** (documented above). External fragmentation remains
  possible; the fixture pins the refusal and non-destructive failure.
* **`malloc` is O(n) in free blocks**; the unordered list needs a full scan to
  prove the lowest-address fit. If a future target needs O(1)/log n malloc, a
  different free-list structure (and likely more per-block metadata) is a new
  decision.
* **KR232 backend store miscompile (pre-existing, task-207).** While porting
  the heap, KR232 codegen dropped or misdirected a store when the address and
  value were both spilled temporaries: e.g.
  `((struct heap_header *)merged_end)->next = merged` emitted
  `lea r7, [sp+116]; ld r6, [r7]; st [r7], r6` (the address register is
  replaced by the value slot), and `big[0] = 0xA5` under pressure likewise.
  The original `build/heap-redesign/repro.c` used to demonstrate this was not
  a valid signal: its `holds(a, 32, 0x11)` checks all 32 bytes while only the
  first was written, so it also exits 18 on KR32; task-207's
  `spilled_pointer_store_semantics.c` is the valid regression. narrow-casts
  fixed the folded-GEP store lowering (address computed in R3 at GEP emission),
  after which the old `(header)->next = ...` and `big[0]` shapes are correct.
  heap.inc's call-boundary helpers (`heap_set_size`, `heap_set_predecessor`,
  `heap_mark_free`, `heap_list_push`/`heap_list_unlink`) remain in place; they
  compute correctly and were verified on KR232. The user-heap fixture still
  writes its 32 MiB endpoints through SYS 6 `memset` (it exercises the memory
  hypercall there, not the byte-store path).
* **`_heapwalk` still does not validate the list** (same diagnostic contract).
* **Docs to update at integration** (not edited here; lead-owned):
  - `krc/sysroot/include/stdlib.h`: the `_heapwalk` comment's "address-ordered
    free list" becomes the unordered list with lowest-address fit; note that a
    zero-byte request occupies one alignment unit, and that KR232 user images
    now have the heap over the user bounds.
  - `krc/targets/common/runtime/README.md`: describe the free flag, physical
    predecessor, unordered doubly-linked list, O(1) free, in-place realloc and
    the compaction limit.
  - `vm/kr232/docs/KR232ProgrammersReference.md` §3.2/§4.3/§8.3/§15.3/§16.6:
    kernel stack reservation `0x07FF0000..0x08000000` and heap end; user image
    heap `0x08000000..` tail to `0x0FFF0000` with the 64 KiB user stack
    reservation; user runtime provides the allocator; O(1) free, unordered
    list/lowest-address fit, in-place realloc, compaction residual.
  - `vm/kr32/docs/KR32ProgrammersReference.md` §4.3/§8.2 and
    `vm/kr32/docs/abi.md` (O(1) free, in-place realloc, residual no moving
    compaction; KR32 bounds and stack unchanged).
  - `vm/kr216/docs/KR216ProgrammersReference.md` heap sections (O(1) free,
    unordered list, in-place realloc, residual compaction; bounds unchanged).
  - `krc/docs/abi-kr232.md`, `krc/docs/abi-kr216.md`, `krc/docs/object.md`
    (heap wording/alignment; KR232 user heap bounds).
  - `krc/implementation.md`, `vm/kr232/kr232-impl.md`,
    `vm/kr216/kr216-impl.md`, `vm/kr32/implementation.md` entries; row counts
    (`scripts/row-counts.tsv`, `migration.md` §7.2) with the +17 rows; ADR
    index (`krc/docs/decisions/README.md`, ADR 0083) and, if the lead keeps it,
    a `gaps.md` note replacing the old residual limits. `p0/parity-corpus.tsv`
    stays frozen per ADR 0076; the KR32 `libc-test` runtime bytes change like
    every runtime change, so the historical note pattern from task-167 applies.
  - Lead regenerates the KR232 fixtures (`kr232_fixture_drift`) and any debugger
    fixtures at the final tip; during this work `display-stdio.kr232` and
    `symbols_cpp.kr232` drifted from concurrent compiler/printf edits, not
    from the heap.

This ADR and the fixtures are the proposed record; `build/heap-redesign/`
holds the measurement bench sources and the KR232 reproducer for task-207.
