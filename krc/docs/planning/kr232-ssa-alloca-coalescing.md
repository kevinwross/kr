# KR232 store-only SSA-alloca coalescing

Status: implemented (option A, free-pinning/last-owner); planning measurement 2026-12-03
Owner: compiler agent
Scope: implemented in `krc/src/backend/kr232_backend.cpp`; see the implementation
results below and `krc/implementation.md`.
Related: `krc/docs/planning/kr232-parameter-alloca-coalescing.md`,
`krc/implementation.md` (2026-12-03T15:10 parameter-alloca entry),
`vm/kr232/kr232-impl.md`

## Objective

The parameter phase coalesced a parameter's duplicate alloca onto its ABI home.
This phase addresses the other store-only recorded alloca: a source variable
whose CIRGen alloca has exactly one store, and whose stored value is an SSA
instruction defined immediately before that store.

```llvm
%status.addr = alloca i32, align 4
%call = call i32 @produce()
store i32 %call, %status.addr
```

At `-O2` the current backend emits two frame homes and a copy for `status`
(`probe.c` compiled with `bin/debug/krc.exe`, 2026-12-03):

```asm
  call produce
  mov r6, r2
  st [r13-4], r6      ; %call's own SSA value home
  st [r13-8], r6      ; copy into status.addr, the debug variable's home
```

Coalescing the alloca onto the SSA value's home removes the alloca's frame word
and the copy store, and points the variable's `.debug_var` record at the slot
the value already occupies. Program reads of the value are unchanged: the slot
already is its home.

The deferred note this plan answers is `implementation.md` 2026-12-03T15:10:
"The store-only SSA alloca case (status) is deliberately deferred because it
needs debug-slot pinning."

## Non-goals

- No IR or pass change, no new optimisation pass, no mem2reg/address-taken
  promotion.
- No explicit debug-slot pinning in this phase: candidates whose colour slot is
  not already safe are refused (see *Design* §§2–3).
- No reverse alias (moving the value's home onto the alloca slot); it was
  measured and rejected, *Design* §1.
- No non-recorded, aggregate, floating-point or sub-word allocas. One kr232 word
  (4 bytes) only.
- No ABI, object-format, symbol-format or KDBG-format change.
- No other target, and no change to `parameter_alloca_aliases` semantics.
- No assembly peephole: frame layout and debug offsets must agree before
  emission.

## Candidate shape

A candidate is the pair (recorded alloca, stored value) satisfying all of:

1. the alloca's name is a recorded variable name: `<variable>.addr`, or
   `<variable>.addr.<n>` for a shadowed declaration (the shape
   `is_recorded_variable` accepts, `krc/src/ir/passes.cpp:347-365`), and is not
   `<parameter>.indirect`;
2. the alloca's allocated type is one kr232 word (4 bytes) and is not floating
   point or an aggregate, and the stored value has exactly that type;
3. the alloca has exactly one non-debug use in the whole function, a `store`
   whose address operand is the alloca. No load, GEP, bitcast, call argument,
   PHI incoming, store value, volatile access or other operand form;
4. the stored value is an `ir::Instruction` (not a function parameter, constant,
   global or another alloca), one word, non-floating, defined in the same block
   and immediately before the store (adjacent, global instruction index
   `definition + 1 == store`);
5. the instruction's opcode is one whose emitter case materialises the result
   into its frame home (`store_result`). `Phi` and `Alloca` are refused (kr232
   does not lower a phi, and an alloca's value is an address the emitter never
   stores to a home). The two folds that skip `store_result` cannot match a
   value used as a store *value*: a folded GEP is the sole use of a store's
   *address* operand (`kr232_backend.cpp:2501-2549`), and a folded `ICmp` is
   the sole use of a `CondBr` (`:2360-2365`);
6. the stored value's colour slot is the last owner of its colour in
   `plan_one_word_value_slots` (the free-pinning condition, below);
7. the alloca is not already claimed by `parameter_alloca_aliases` and its
   variable name does not name a function parameter (no conflict was measured,
   but the guard is cheap);
8. if in doubt, do not coalesce. A missed optimisation is preferable to a wrong
   debug offset.

## Measured evidence (planning audit)

IR and assembly were audited with the current compiler
(`bin/debug/krc.exe`, 2026-12-03) using `--dump-ir -S` on the representative
four-source set of the parameter plan
(`krc/targets/kr232/runtime/display.c`, `vm/kr232/examples/formtest.cpp`,
`vm/kr232/examples/balanced-tree.cpp`,
`krc/tests/fixtures/c/exception_cleanup.cpp`) and on a 43-translation-unit
breadth set (25 corpus files, the 7 `vm/kr232/examples` `.c`/`.cpp` files that
compile, and the 11 kr232 runtime `.c` files; `tests/corpus/.../cxx_tls.cpp` is
refused by the profile as `long long` and is excluded). Counts come from a
throwaway hand-written IR parser, not from an instrumented backend; the
implementation must re-count with the real detector.

| Measure at `-O2` | Four sources | 43-TU set |
|---|---|---|
| functions | 92 | 502 |
| recorded `.addr` allocas | 199 | 1,348 |
| store-only recorded allocas (no loads) | 68 | 664 |
| candidate sites (predicate above, before free-pinning) | **14** | **154** |
| - of which 4-byte (i32/pointer) types | 14 | 147 |
| - of which sub-word `i8` (deferred) | 0 | 7 |
| - of which the copy store is one instruction | 14 (every inspected copy is one `st`) | not sampled |
| free-pinned (`last owner` of its colour) | **14 / 14** | **135 / 154** |
| value single-use, reverse-alias direction | 0 | 1 |

Candidate counts by optimisation level, four-source set: `-O0` **0**, and
`-O1`/`-O2`/`-Os` **14** each (68 store-only allocas at `-O1+`). The shape is
created by E8, not by CIRGen alone; see *Interaction with E8 and
`alloca_promotion`*.

Current emitted baseline on the four sources at `-O2`, measured as instruction
lines (lines beginning with two spaces and a mnemonic) and `enter #N` frame
bytes; it matches the parameter phase's recorded after-numbers
(`implementation.md` 2026-12-03T15:10):

| Source | Instructions | Frame bytes |
|---|---:|---:|
| `display.c` | 559 | 584 |
| `formtest.cpp` | 578 | 428 |
| `balanced-tree.cpp` | 2,736 | 1,724 |
| `exception_cleanup.cpp` | 2,331 | 1,484 |
| **Total** | **6,204** | **4,220** |

Per measured site the removal is one alloca frame word (4 bytes, since a
one-word alloca cannot clear `holds_eight_bytes`) and the copy-store sequence.
Every inspected copy is a single `st`: `display_rows`, `display_get_grid`,
`display_get_cursor`, `display_get_color`, `display_get_click`,
`display_read_line`, `edit_field`, `return_path`, `IntegerTree::compare` (twice)
and `IntegerTree::balance`. In the display, formtest, exception-cleanup and
`IntegerTree::balance` functions the coalesced alloca is the last allocated
slot, so only that word leaves the frame. `IntegerTree::compare` is the
counter-example whose second local (`b` at `-36`) shifts when the first alloca
word (`a` at `-32`) disappears, so offset drift must be handled generally.
`IntegerTree::balance`'s value colour (`-12`) is also reused by earlier
intervals in its block, which is the "earlier occupant" case below.

Planning estimate before refusals, four sources: -14 instructions (-0.23%) and
-56 frame bytes (-1.33%). Breadth set: -154 instructions (-0.43%) and -616
frame bytes (-1.68%) of 35,743 instruction lines and 36,732 frame bytes; the
free-pinned subset alone is -135 / -540 (-0.38% / -1.47%). This is a small
result by the parameter plan's own "small" threshold and needs the acceptance
gate below.

## Design

### 1. Alias direction

Two alias directions exist for the same candidate shape. Only one is chosen.

**D1 (chosen): coalesce the alloca onto the SSA value's home.** The alloca's
word is not reserved; the store is suppressed; `slot_of[alloca]` is the value's
colour slot, so `alloca_offset()` and the `.debug_var` record name that slot.
Gain: guaranteed one frame word per site plus the copy. Cost: the variable's
debug home moves, and the value's colour slot must be safe (free-pinning /
explicit pinning).

**D2 (rejected for this phase): coalesce the value's home onto the alloca
slot.** The alloca word stays, the value is excluded from the colour plan and
its home is the alloca slot. It needs no pinning and leaves the debug home
where it is, but it changes every colour assignment in the function: excluding a
value can shift the colour region and therefore every alloca debug offset, and
its frame win is only 0–1 word per site depending on what the colouring does
with the freed colour, not the guaranteed word D1 removes. Its simple
single-use form was measured at 1 site in the breadth set and 0 on the four
sources, so it is not the profitable reading of the deferred note. It remains a
fallback if D1's debug-home change is rejected by the owner.

Explicit pinning (extending a colour slot's expiry to protect it) is the
"debug-slot pinning" the deferred note names. It is deferred again: the
free-pinning subset is 100% of the representative set and 88% of the breadth
set, and pinning can cost the word it saves.

### 2. Free-pinning condition

`plan_one_word_value_slots` reuses a colour only inside the block that first
took it, and only when the current owner's expiry is before the next interval's
start (`kr232_backend.cpp:411-429`). Therefore the only thing that can write an
SSA value's colour slot after the value's definition is a later interval in the
same block. If the value is the **last owner** of its colour after the full
plan is computed, nothing later can clobber it, and the slot behaves as a pinned
home even though the plan never pinned it:

- the last owner's own store (`store_result`) is the slot's final write;
- every later program read of the value reads that slot and sees the value;
- the debug record uses the same `slot_of` entry, so the debugger reads the
  same value;
- no alloca, parameter, two-slot float or aggregate destination can share the
  slot: those regions are disjoint from the one-word colour region.

The check is base-independent (the colour index is not the offset), so the
detector can run the plan with any base and get the same answer as the emitter's
layout. A candidate that is not the last owner is refused, not pinned.

### 3. Debug-slot liveness questions the implementation must answer

- **Home-write timing.** Suppressing the copy store moves the variable's home
  write from the copy to the value's definition one instruction earlier on the
  same source line. This is the same statement; no program read is affected, and
  no intervening code can observe the difference.
- **Uses after the store.** Snapshotting to the value's home is only sound if
  every read of the value happens after the store. Adjacency (definition then
  store, same block) proves it: a later same-block use follows the store, and a
  use in another block is dominated by the defining block, whose store executes
  on every path out of it. The predicate therefore requires adjacency; the
  audit found all 154 candidates adjacent, so the rule is free.
- **Earlier occupant of the slot.** Free-pinning permits an earlier interval in
  the same block to have used the colour before this value's definition. Between
  the variable's declaration and its initializer the debugger may therefore show
  that earlier temporary's value instead of the alloca's uninitialised bytes.
  The source variable is indeterminate there, so this is a debug-display
  limitation to document and test, not a program-correctness issue. A stricter
  "sole owner" rule (value is both first and last owner) would remove it at the
  cost of further refusals and can be measured as a variant.
- **Home written exactly once.** The alloca has exactly one store, so after its
  value is written the variable never changes; nothing else writes the colour
  slot (previous point), so the debug value stays correct to the end of the
  function even though the colour plan's last owner may outlive the value's
  last program use.
- **No debug record duplication.** The existing alloca `.debug_var` /
  `.debug_varinfo` pair is rewritten with the value's offset, once. The value
  itself is not recorded and must not gain a record.

## Interaction with `eliminate_redundant_loads` and `alloca_promotion`

- **E8 creates the candidate.** At `-O0` the four-source set has no candidates:
  no recorded alloca is store-only there, because without E8 every read is a
  load, so the locals this phase needs are read back. At `-O1+`,
  `eliminate_redundant_loads` (`krc/src/ir/passes.cpp:924-946`, contract in
  `krc/src/ir/passes.h:158-192`) forwards the load, leaving the recorded alloca
  with only its store; 68 store-only allocas then exist on the four sources and
  14 are candidates. The phase is the backend complement of E8: E8 removes the
  read, this change removes the now-duplicate home and its copy.
- **E8 keeps the recorded store.** It never removes a stored value or a recorded
  `<variable>.addr` store; only loads are rewritten or dropped.
- **`eliminate_dead_alloca_stores` keeps the candidate.** It removes stores and
  the alloca only for an unrecorded, load-free alloca; a recorded
  `<variable>.addr` keeps both (`krc/src/ir/passes.cpp:948-970`). An unrecorded
  store-only alloca is therefore gone before codegen, which is why the detector
  only ever sees recorded allocas.
- **`alloca_promotion` never touches it.** The driver passes
  `promote_recorded = options.optimize >= 2 && target_describes_promoted_locals`
  with `target_describes_promoted_locals == false` for kr232 at every level
  (`krc/src/toolchain/toolchain.cpp:766-780`), so a recorded alloca reaches the
  backend intact at `-O0` through `-O2` and `-Os`. This plan does not change
  that policy.
- **The detector runs on the final module.** Counts and aliases are computed
  from the post-pass IR the backend receives, so the shape's frequency is a
  property of the optimisation level; every level must be measured.
- No IR-level state is added, so the change cannot alter what any pass sees.

## Frame layout and debug-offset invariants

- **One detector, both layout paths.** `ssa_alloca_aliases(function)` sits
  beside `parameter_alloca_aliases` (`kr232_backend.cpp:174-252`) and is called
  from `frame_bytes()` (`:444-505`) and from the emitter's slot assignment
  (`:1986-2047`) exactly as the parameter alias map is. The parameter detector
  runs first; a candidate it claims is skipped.
- **Layout.** `frame_bytes()` skips a coalesced alloca's reserved word, as it
  already does for parameter aliases. The emitter's alloca-storage loop skips
  it and `slot_of[alloca]` is set to the value's slot after the colour plan is
  merged, so `alloca_offset()` (`:2063-2071`) and every body accessor that
  reads `slot_of` resolve to the value's home. The value stays in the colour
  plan: its word is not removed by this change.
- **Emission.** Suppress the coalesced store (extend the existing
  `coalesced_stores` set, `:1986-1996`, checked at `:2731-2735`). The value's
  definition already writes the home; no second write is emitted.
- **Debug records.** The `.debug_var` offset is
  `-(4 + 4 * slot)` for a one-word object (`:2184-2226`); with the alias it names
  the value's slot, and the size stays the allocated type's size. KDBG is
  unchanged; no record is duplicated.
- **Offsets after the removed word.** Allocas allocated after the coalesced one
  shift one word; every derived offset (body accesses, `.debug_var`,
  `.debug_var_indirect`, listing) must come from the one map. Fixtures and
  goldens may drift and must be regenerated, never normalised.
- **`ENTER` versus `frame_bytes()`.** On kr232 these are not the same number:
  `frame_bytes()` omits the parameter and return-pointer slots and returns
  `4 + 4 * next_slot` (`:444-505`), while `emit` computes the ENTER operand from
  its own slot count (`:2109-2123`). For `display_rows` the emitted ENTER is
  `#40` while `frame_bytes()` would report 44; `format_stats` even calls the
  kr32 backend for kr232 (`krc/src/toolchain/toolchain.cpp:134-140`). The
  phase must still update `frame_bytes()` so the `-Os` inline frame model
  accounts for the removed word, but the *authoritative* frame measurement is
  the emitted `enter #N`, not `frame_bytes()` or `--dump-stats`. Do not add a
  test asserting `frame_bytes() == ENTER`.
- **Alignment.** The removed word is in the alloca region, which the emitter
  places after the colour plan and the two-slot float region, so the expected
  ENTER delta is exactly -4 per site; `frame_bytes()` counts the alloca region
  before the plan base, so its own delta may be -4 or 0 per site if alignment
  padding absorbs the word. Measure ENTER.

## Implementation outline (follow-up task; out of scope here)

1. `ssa_alloca_aliases` detector beside the parameter detector, returning
   alloca -> {source instruction, store}; predicate above, including the
   free-pinning query.
2. Extend `ValueSlotPlan` with the last-owner information needed for the
   free-pinning query (the plan already knows each colour's final owner), or
   compute the safe-value set in the detector from an equivalent run of the
   plan.
3. Apply the alias in both layout paths and the emitter as §*Frame layout*;
   keep the parameter path first and unchanged.
4. Focused tests and measurement, then the batch gate.

No implementation, build or fixture change is performed by the planning task.

## Expected measurement method

- Baseline on the four-source set at `-O2`: **6,204** instruction lines,
  **4,220** frame bytes measured from emitted assembly; record assembly text
  size consistently (same line-ending and directive convention before and
  after).
- Candidate audit: replay the IR-dump analysis at `-O0`, `-O1`, `-O2`, `-Os`
  over the four sources and the 43-TU breadth set; report per file and function
  the number of candidates and the number refused by each predicate clause
  (type, adjacency, one-store, free-pinning, parameter conflict). Every refusal
  must be attributed by name: a candidate count that does not decompose into
  implemented plus refused-by-clause is a detector bug. The kr216 audit's
  per-clause accounting is the precedent.
- Before/after per source and total at each level: instruction lines (labels
  and directives excluded), `enter #N` sum, assembly character count, and the
  linked formtest image size as a secondary number. Compare with the
  planning estimate; explain every shortfall by a named refusal, or report it as
  unexplained.
- Frame/debug consistency: the fresh `krc_kr232_frame_layout` and
  `krc_kr232_deep_frame` rows must both pass (every `.debug_var` object ends at
  or below FP and the fixture still runs), and the emitted `.debug_var` offsets
  must be compared against the listing.
- Debugger: read the coalesced variable from a real session; the value must
  equal the source value after the initializer and remain correct later in the
  function.
- Determinism: two builds of the same inputs compare byte-for-byte.

Planning estimate for the gate: four sources -14 instructions (-0.23%), -56
frame bytes (-1.33%); breadth set -154 / -616 (-0.43% / -1.68%), or -135 / -540
after free-pinning falls to its measured subset. This is small-to-modest: keep
only if the acceptance gate below is met and the owner accepts the debug-home
movement.

## Tests

Focused, next to the existing kr232 parameter-coalescing cases in
`krc/tests/unit/test_irgen.cpp:348-398`:

- positive: a never-read one-word local initialized from a call coalesces; the
  emitted ENTER is one word smaller, the copy `st` at the alloca offset is gone,
  the value's own store remains, and the `.debug_var` offset equals the value's
  slot offset;
- positive: the record is rewritten, not duplicated;
- positive: a shadowed `<variable>.addr.<n>` name is handled like the
  parameter phase handles it (or explicitly refused, whichever the predicate
  documents);
- negative, each must remain uncoalesced: the alloca is loaded; address taken
  through GEP/bitcast/call/PHI; more than one store; stored value is a
  parameter, constant, global or alloca; the value is defined in another block;
  an instruction sits between the definition and the store; the value is a
  two-word or floating-point value; the allocated type is sub-word (deferred) or
  an aggregate; volatile; `.indirect`; the value is not the last owner of its
  colour (construct a same-block later interval that reuses it);
- frame rows: `krc_kr232_frame_layout` and `krc_kr232_deep_frame` (registered at
  `krc/tests/CMakeLists.txt:301-324`).

Debugger and fixture rows:

- `krdbg_kr232_unit`, `krdbg_kr232_symbols`, `krdbg_kr232_variables_golden`,
  `krdbg_kr232_fixtures_match_source`;
- the promoted-fixture home-slot guarantee:
  `kr232_symbols_promoted_home_slots`, `kr232_symbols_promoted_frame1_caller`,
  `kr232_symbols_promoted_address_taken`
  (`debugger/tests/test_kr232_symbols.cpp:1135-1223`). The audit predicts this
  fixture drifts: `debugger/tests/fixtures/kr232/src/promoted.cpp` built at
  `-O1` has 3 candidates (`caller.scaled`, `main.a`, `main.b`) and
  `promoted_o1.kr232` must be regenerated with
  `debugger/tests/fixtures/kr232/regenerate.ps1` and checked by
  `CheckFixtureDrift.cmake:71-84`;
- the other kr232 debugger fixtures were measured at their own build levels and
  have no candidates (`session`, `aggregate`, `loaded`, `nested_frames`,
  `min`, `display`, and the `-O0` symbols fixtures), so no golden hash should
  need re-recording; verify rather than assume;
- add one never-read coalesced local to a debugger fixture and assert its
  displayed value at a line after its initializer, mirroring the kr216 phase's
  never-read-parameter check;
- audit every `krc` fixture source compiled by a registered kr232 row at that
  row's level; regenerate only the images that change (deterministically, two
  runs with the same SHA-256) and re-record affected debugger goldens.

Focused rows:

- `krc_tests` (whole binary) and the new cases' filters;
- `ctest -R "kr232"` including the assembled/round-trip and executed rows;
- `ctest -R "determinism"` for a double-build comparison;
- the frame rows above.

Batch:

- full `windows-msvc-debug` suite, then full `linux-gcc-debug` suite, after
  fixture/golden refresh (the parameter phase's precedent);
- the host matrix is not required by the change's boundaries; the Linux row is
  still run because fixtures and goldens are shared.

## Acceptance gate

Keep the change only when all hold:

- the free-pinned subset is at least half the audit's candidate sites (the
  planning measurement is 14/14 on the four sources and 135/154 wide);
- the four-source instruction reduction is at least 0.3%, or the frame
  reduction is at least 1%, or the owner accepts the result with the numbers
  reported;
- every refused site is accounted for by a predicate clause by name;
- frame rows and debugger locals pass after deterministic regeneration;
- no code, fixture or golden is normalised to hide a divergence.

If the result is small by those measures, stop, report the numbers and ask the
owner whether to keep the change rather than widening the predicate.

## Stop conditions

Stop and report to the owner if any of these occurs:

- the free-pinning subset falls below half the candidates, or the measured gain
  is materially below the planning estimate without a named refusal;
- a candidate cannot be proven safe without relaxing the predicate (a hidden
  use, a non-adjacent store, a second alloca use, an unrecorded alloca);
- the work would need explicit pinning (extending a colour slot's expiry) to
  reach the gain; do not widen the phase — report the pinning cost instead;
- `frame_bytes()` and the emitted layout disagree about which alloca word was
  removed, or any `.debug_var` offset changes without the matching frame change;
- a fixture or golden cannot be regenerated deterministically (two runs, one
  SHA-256);
- the change would need an IR/pass change, a debug or object-format change, or
  another target;
- the existing plan, code or fixtures would have to be edited to make the
  measurement fit. This planning task never edits them.

## Risks and mitigations

| Risk | Mitigation |
|---|---|
| Debug home aliases a colour slot the body reuses | Free-pinning last-owner predicate, plus the negative test that builds a reused colour slot |
| Colour-plan re-derivation differs between layout paths | One detector run per function; the last-owner answer is base-independent; `frame_bytes()` and emission read the same map |
| Debugger shows a stale value before the initializer | Documented limitation (indeterminate variable); optional sole-owner variant measured separately |
| ENTER and debug offsets disagree | Every offset from `slot_of`/`alloca_offset`; frame rows and a value-read test |
| Fixture/golden drift is normalised instead of regenerated | Deterministic regeneration of the drifting fixtures only; drift row must pass |
| Candidate count or gain smaller than audited | Named-refusal accounting; acceptance gate stops the phase |
| Scope creep into explicit pinning or the reverse alias | The non-goals and stop condition above |

## Deliverables of the follow-up task (not this one)

- the detector, free-pinning query and the two layout-path applications in
  `krc/src/backend/kr232_backend.cpp`;
- focused positive/negative tests and the frame-row coverage;
- regenerated `promoted_o1.kr232` (and any other audited drifting fixture) plus
  the measured before/after table and decision recorded in
  `krc/implementation.md`;
- no IR pass, ABI, object, symbol, KDBG or sibling-target change.

This document is planning only: it changes no code, test, fixture or build, and
records the measurement method and the stop conditions above so the follow-up
starts from evidence rather than from the deferred note's assumption.
## Implementation result

Implemented 2026-12-03 (option A). The real detector accepted 23/23
representative candidates and 139 breadth-set candidates after refusing
EH/variadic functions; all accepted sites are free-pinned last owners. Four
source ENTER totals fell from 4,220 to 4,128 bytes (-2.18%); the 43-TU breadth
set fell from 36,732 to 36,176 (-1.514%). `promoted_o1.kr232` was regenerated and
the debugger reads a coalesced never-read local from its new home.

Known follow-up: `kr232_cfg.cpp` keeps one module-global recorded-slot set, so
removing words can make unrelated dead stores match a recorded offset and
survive the dead-store pass; this adds 9 instruction lines on the representative
set and is not semantically observable. A per-function recorded-slot set is the
correct follow-up.
