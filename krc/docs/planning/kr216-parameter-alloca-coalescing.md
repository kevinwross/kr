# KR216 parameter-alloca coalescing

Status: implemented, root-verified and integrated, 2026-12-03
Owner: team implementer; root reviews/integrates
Source audit: `build/audits/kr216.md`
Template: `krc/docs/planning/kr232-parameter-alloca-coalescing.md`

## Objective

Remove the duplicate frame home for a kr216 parameter that CIRGen lowers to a
store-only alloca:

```llvm
%grid.addr = alloca ptr
store ptr %grid, %grid.addr
```

The ABI parameter home already exists. Coalescing the alloca onto that home
removes the alloca word, the address-materialisation/copy sequence, and points
the parameter's debug record at the same parameter home.

## Non-goals

- No constant-compare, SP-LEA, ICmp fusion, or unconditional-JMP work.
- No kr32 changes.
- No ABI/object/debug-format change.
- No general alloca promotion or address-taken variable coalescing.
- No assembly text peephole; layout and debug offsets must use one alias map.

## Audit baseline

Representative four-source set at `-O2`: 92 functions, 8445 text instructions,
23097 text bytes. There are 127 store-only parameter allocas; 125 are one-word
(predicate-safe) and 2 are 4-byte `i32` values in `display_set_color`. The audit
estimates 1284 bytes text (~5.56%), 515 instructions (~6.10%) and 258 frame bytes
(~9.16%) recoverable. The strict one-word predicate still gives roughly 1250
bytes / 500 instructions / 250 frame bytes.

## Safety predicate

Coalesce only when all hold:

1. Non-variadic function with at most four parameters.
2. The parameter is one kr216 word (2 bytes) and is not floating point.
3. The alloca has exactly one non-debug use in the whole function: a `store`
   whose address operand is the alloca.
4. The stored value is exactly that function parameter.
5. The store is in the entry block.
6. The alloca is never loaded, passed as a value/address, used by GEP/bitcast,
   used as a store value, used by a PHI, or otherwise observed.
7. The parameter has an ABI home slot.
8. Refuse `.indirect`/aggregate parameter homes and anything ambiguous.

A missed optimization is preferable to a wrong debug offset.

## Implementation

### 1. Detector

Add a detector beside the kr216 frame-layout code, mirroring
`parameter_alloca_aliases` in `krc/src/backend/kr232_backend.cpp`:

- map function parameters by value pointer;
- count every operand and incoming-edge use of each candidate alloca;
- require the single use to be the store shape above;
- return alloca -> {source parameter, store instruction}.

Call the same detector from both `frame_bytes()`/layout and emission so they
cannot disagree.

### 2. Layout

In `layout_function` (`kr216_backend.cpp`):

- skip the coalesced alloca's storage reservation;
- map `layout.slots[alloca]` and/or `layout.allocas[alloca]` to the parameter's
  slot instead of reserving a new offset;
- keep the parameter home assignment first, and keep the removed word at the end
  of the frame so other `frame_size - slot` debug offsets stay unchanged.

### 3. Emission

- Suppress the coalesced alloca store.
- The parameter prologue store remains the only write.
- Use the parameter slot for any alloca address calculation, although the
  predicate should leave none.
- kr216 already suppresses parameter-derived `.addr` debug records, so the
  parameter record continues to point at its home; verify this rather than
  assuming it.

### 4. Tests

Positive:

- one-word store-only parameter alloca coalesces;
- frame shrinks by one word;
- no copy sequence is emitted;
- parameter debug offset is unchanged;
- nested-frames/debugger locals still read the parameter value.

Negative, each must remain untouched:

- alloca loaded;
- address taken / GEP / bitcast / call argument;
- more than one store;
- stored value is not the matched parameter;
- variadic or more than four parameters;
- float, two-word/`i32`, by-value aggregate or `.indirect` parameter;
- any unknown operand shape.

Add the focused cases to the existing kr216 backend/IRGen test surface; do not
edit shared kr232 tests except where a helper genuinely needs a target-agnostic
extension.

### 5. Verification and measurement

Focused:

- build the touched compiler/tests in `build/team-kr216`;
- run the kr216 backend/IRGen tests and the adapter/guest rows;
- compare `frame_bytes`/listing/instruction counts before and after on the four
  audit sources;
- confirm debugger locals and debug offsets.

Then:

- regenerate only the kr216 fixtures/goldens affected by changed bytes;
- run the full Windows Debug suite and Linux gcc Debug gate;
- record the before/after numbers and files changed.

## Result (2026-12-03)

Implemented as planned; predicate and numbers below. Evidence, including the
before/after `.s`/`.lst`/`.ir` dumps and the measurement script, is under
`build/team-kr216/coalescing-evidence/` (not tracked).

Measured on the audit's four sources at `-O2` with the changed compiler
(`build/team-kr216`):

| Source | Instructions | .text bytes | Frame bytes | Sites |
|---|---:|---:|---:|---:|
| `display.c` | 1108 -> 1036 | 3010 -> 2830 | 540 -> 504 | 18 |
| `formtest.cpp` | 853 -> 789 | 2345 -> 2185 | 324 -> 292 | 16 |
| `balanced-tree.cpp` | 3703 -> 3391 | 10322 -> 9542 | 1110 -> 954 | 78 |
| `exception_cleanup.cpp` | 2781 -> 2729 | 7420 -> 7290 | 844 -> 818 | 13 |
| **Total** | **8445 -> 7945 (-5.92 %)** | **23097 -> 21847 (-5.41 %)** | **2818 -> 2568 (-8.87 %)** | **125** |

This is exactly the audit's conservative one-word estimate (1250 bytes / 500
instructions / 250 frame bytes). The audit's full 127-site estimate adds the two
4-byte `i32` candidates in `display_set_color` (1284 / 515 / 258); they are
refused by the one-word rule, and 1250 + 34 = 1284, 500 + 15 = 515 and
250 + 8 = 258, so the full-estimate shortfall is entirely those two refusals.
No candidate on the set is lost to an unexplained refusal.

Decision: **keep the change.** The gain meets the acceptance threshold, the
predicate stays inside the planned conservative shape, and no debug offset moved
beyond the uniform frame shrink (the parameter `V` record is still
`frame_size - slot`; allocas after the freed word keep the same numeric offset
because both their slot and the frame size drop by the word).

Additional conservative refusals, all costless on the audit set:

- a function that returns an aggregate (it reserves a hidden R6 destination)
  is refused whole;
- every parameter must be one non-floating kr216 word (the kr232 precedent's
  all-or-nothing rule), so a function with an `i32`/float parameter coalesces
  nothing;
- the alloca must be named exactly `<parameter>.addr`, which is what refuses a
  store of one parameter into another variable's alloca and the by-value
  record parameter's `<name>.indirect` hidden-pointer spill.

Verification performed (Windows x64 Debug, own build directory
`build/team-kr216`; the root agent runs the full gates):

- `krc_tests`: 468/468 cases, 6049/6049 assertions;
- focused kr216 coalescing cases: 16 cases / 76 assertions, including the
  positive shape and the loaded, address-taken, multi-store, mismatched-value,
  variadic, >4-parameter, float, `i32`, aggregate-`.indirect` and
  aggregate-return negatives;
- `krdbg_kr216_tests`: 16/16, including a new debugger local/frame-offset check
  on a never-read parameter and the existing three-frame locals check;
- `ctest -R "krdbg_kr216"`: 7/7, including the fixture drift row;
- `ctest -R "kr216"` (120 rows): 117 passed; the three failures
  (`kr216_guest_display`, `kr216_guest_stdio`, `kr216_guest_tictactoe`) are
  pre-existing in this build tree — rebuilt and rerun with an unmodified-HEAD
  compiler they fail with identical output and display hashes;
- the four sources compile twice to byte-identical objects (determinism).

Fixtures: the optimization changes no committed kr216 fixture, because at `-O0`
every parameter the fixtures read still gets a load and no store-only parameter
alloca exists. The debugger check therefore needed a coalesced shape in a
fixture: `symbols_c.c` gains `int hold(int argument) { return 5; }`, called from
`main`, whose never-read parameter coalesces; `session.kr216` was regenerated
deterministically (two runs, same SHA-256) and the drift row passes. No goldens
changed. The implementation is in `krc/src/backend/kr216_backend.cpp`; the tests
are in `krc/tests/unit/test_kr216_backend.cpp`,
`krc/tests/unit/test_irgen.cpp` and
`debugger/tests/test_kr216_scenarios.cpp`.

## Acceptance

- All safety positives/negatives pass.
- Measured gain is at least the audit's conservative one-word estimate, or any
  shortfall is explained by a safety refusal.
- No kr232, kr32, or unrelated target behavior changes.
- Full Windows Debug and Linux gcc Debug suites green after regeneration.
- No commits or pushes by the implementer; the root reviews the diff, reruns the
  focused checks, and integrates.

## Root integration verification

After the implementer report, the root rebuilt the merged Windows Debug tree and
re-ran the checks:

- focused `krc_tests`: 468/468 cases, 6049/6049 assertions;
- `krdbg_kr216_tests`: 16/16; `ctest -R krdbg_kr216`: 7/7;
- measured root output matches the implementer's table exactly: display 1036
  instructions/504 frame bytes, formtest 789/292, balanced-tree 3391/954,
  exception_cleanup 2729/818;
- full Windows Debug: 1220/1220;
- full Linux gcc Debug gate: 1220/1220.

The implementer's isolated build directory had three `kr216_guest_*` failures
that reproduced with an unmodified-HEAD compiler; the root suite does not
reproduce them, so they were an artifact of that build/display configuration, not
a regression from this change.

## Stop conditions

Stop and report to the root if:

- a candidate cannot be proven safe without relaxing the predicate;
- the alias changes a debug offset beyond the expected frame shrink;
- fixture drift cannot be regenerated deterministically;
- the measured gain is materially below the audit estimate without an
  explainable safe-refusal count.
