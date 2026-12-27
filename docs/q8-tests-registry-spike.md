# Q8 spike — the compiler test registry (`krc/tests/CMakeLists.txt`)

**Date:** 2026-12-27
**Owner:** `build-review-impl` (BUILD-02)
**Status:** decided — the lead confirmed **defer** on 2026-12-27: keep the
registry hand-maintained for this review, record the Q8 deferral and schedule
the split/generator as a separate follow-up task. No refactor was performed.

## Question

Q8 covers DGX's Medium finding that the compiler test registry is one huge
generated-looking file, and Basalt's Low `WILL_FAIL` hazard. The lead's default
in the plan: *do not undertake a large generator refactor in this review; record
a follow-up and keep fixes/test rows consistent.*

## Measurements at `95862f4` (plus this review's BUILD-01 additions)

| Measure | Value |
|---|---|
| `krc/tests/CMakeLists.txt` | 815,123 bytes, 14,961 lines |
| `add_test(NAME ...)` statements | 1,343 |
| `foreach(...)` loops expanding rows | 82 |
| VM guard blocks (`KRC_KR*_VM AND ...`) | 76, each wrapped by `krc_executed_rows_begin()/end()` |
| Registered CTest rows (`windows-msvc-debug -N`) | 1,798 (1,520 `krc_*`), asserted against `scripts/row-counts.tsv` |
| VM-backed rows counted by `krc/cmake/ExecutedRows.cmake` | 637 (607 executed + 30 dependent compile/link/dump rows) |

The file is **hand-maintained**, not produced by a generator in this tree:
there is no generator script, no generated-file header, and no manifest or TSV
that the rows derive from. It grew by appending rows; row-count assertions in
`scripts/row-counts.tsv` are the only global guard on its size.

The fixture↔tier consistency gap is real but separate: `krc/tests/corpus/README.md`
states that nothing enforces its tier map, and it is a descriptive inventory,
not an input to the registry.

## Options

| Option | What it would mean | Cost / risk |
|---|---|---|
| **A. Keep the file; incremental helpers only (recommended)** | No generator now. Add targeted helper functions only when a change already touches a repeated block; keep BUILD-INT ownership, the `ExecutedRows` counts and `row-counts.tsv` as the guard rails. | No large diff during the review; long file and merge-conflict surface remain. |
| **B. Split by domain into `krc/tests/cmake/*.cmake`** | `include()` files for front end, IR/back end, linker/debug, executed rows, etc. The central file becomes an index. | Mechanical move of ~15k lines; every stream holding a pending `krc/tests/CMakeLists.txt` edit conflicts; CMake scoping and variable ordering must be preserved. Needs its own change window after the review streams settle. |
| **C. Generate from a manifest/TSV** | One row per test in a data file plus a generator checked into the tree. | Best long-term diffability, but requires encoding every row's custom command, properties, `WILL_FAIL`, dependencies and foreach expansions; highest risk of silently changing a row. A generator without a check would repeat the current risk; add a check/dry-run row. |
| **D. Full split + generator** | B and C together. | Largest change; not appropriate inside this review. |

## Baseline hazard (`WILL_FAIL`)

`WILL_FAIL` rows currently pass when a test fails for *any* reason, not only the
intended diagnostic. There are targeted `PASS_REGULAR_EXPRESSION` / refusal
helpers for newer rows, but a sweep of every `WILL_FAIL` row is a separate
test-strengthening project and is not part of this BUILD batch;
`krc/tests/expect_refusal.cmake` is the better pattern to apply when it is
scheduled.

## Recommendation

**Option A for this review: defer the split/generator to a follow-up task.**
Keep the registry hand-maintained through the review; update
`KRC_EXECUTED_ROWS_EXPECTED_*` and `scripts/row-counts.tsv` when accepted rows
change. If the owner schedules cleanup later, start with Option B (split by
domain with no behaviour change), then decide whether a manifest generator (C)
is worth it. A pre-change row inventory (`ctest -N`) captured before and after
any move is the minimum safety net.

No code or `tests/CMakeLists.txt` structure change was made under this spike.

## Decision requested from the lead

**Decision (lead, 2026-12-27): defer confirmed.** Keep the options and
measurements here as the record; schedule a separate task with a dedicated
window if the split/generator cleanup is taken up. Do not refactor
`krc/tests/CMakeLists.txt` structure during the review. The `WILL_FAIL` sweep is
recorded as a separate test-strengthening follow-up, not part of BUILD-02.
