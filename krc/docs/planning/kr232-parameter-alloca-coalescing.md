# KR232 parameter-alloca coalescing

Status: parameter phase implemented and kept, 2026-12-03; SSA phase not started
Owner: compiler agent
Related: `krc/implementation.md`, `vm/kr232/kr232-impl.md`

## Objective

Remove the duplicate frame home for a kr232 parameter that CIRGen lowers to a
store-only alloca:

```llvm
%grid.addr = alloca ptr<%display_grid>
store ptr<%display_grid> %grid, %grid.addr
```

The ABI parameter home already exists. Coalescing the alloca onto that home:

- removes one frame slot per affected function;
- removes the parameter copy (`ld [fp-param]; st [fp-alloca]`);
- points the debug variable at the ABI parameter home instead of the dead alloca.

This is deliberately narrower than general alloca promotion or the SSA-value
coalescing discussed for `%call`/`%status.addr`.

## Non-goals

- No store-only SSA-alloca coalescing (`status = ...`) in this phase.
- No general mem2reg or address-taken alloca promotion.
- No ABI, object-format or debug-format change.
- No assembly peephole; frame layout and debug offsets must agree before emission.

## Current evidence

For `display_get_grid` the IR has a parameter alloca and one store:

```llvm
%grid.addr = alloca ptr<%display_grid>
store ptr<%display_grid> %grid, %grid.addr
```

The backend currently emits:

```asm
st [r13-4], r2       ; ABI parameter home
ld r6, [r13-4]
st [r13-32], r6      ; alloca home, debug variable
```

The debug record points at `-32`. The alloca is never loaded or otherwise used.

## Safety predicate

Coalesce only when all of these hold:

1. The alloca's allocated type is one word and the matching parameter is a
   one-word non-floating parameter. Skip stack/variadic arguments for this phase.
2. The alloca has exactly one non-debug use in the whole function: a `store`
   whose address operand is the alloca.
3. The stored value is exactly the function parameter that this alloca came from.
4. The store is in the entry block.
5. The alloca is never loaded, passed as an argument, used by GEP/bitcast, used as
   a store value, used by a PHI, or otherwise observed.
6. The parameter has a normal ABI home slot. (All currently assigned parameters do,
   but the predicate should assert the slot exists.)
7. If in doubt, do not coalesce. A missed optimization is preferable to a stale
   debug variable.

The detector is conservative: only direct `store parameter, alloca` shape is
considered. Mutations, address escape and aggregate parameters stay unchanged.

## Implementation outline

### 1. Analysis before frame layout

In `krc/src/backend/kr232_backend.cpp`:

- add a detector that returns
  `std::unordered_map<const ir::Instruction*, const ir::Value*>`
  mapping alloca instruction -> source parameter;
- scan every instruction operand and incoming edge to count alloca uses;
- require the single use to be a `Store` with the alloca as address and the
  parameter as value;
- require the store to be in `function.blocks.front()`.

Call the detector from both places that calculate frame layout so they cannot
disagree:

- `frame_bytes()` skips the alloca's reserved words;
- the emitter's slot assignment skips the alloca's own `next_slot` allocation and
  maps the alloca to the parameter's slot.

### 2. Emission

- Suppress the coalesced alloca's store instruction entirely.
- Leave the parameter prologue store alone; it is now the only home.
- `alloca_offset()` resolves the coalesced alloca through the parameter slot, so:
  - the `.debug_var` / `.debug_varinfo` records point at the parameter slot;
  - any future direct access to the alloca would also see the correct home.
- Do not emit an `.debug_var` a second time; the existing alloca debug record is
  rewritten, not duplicated.

### 3. Tests

Positive:

- a one-word parameter lowered with a store-only alloca is coalesced;
- the generated frame allocation omits the extra slot;
- the store to the alloca is gone;
- the debug record names the ABI parameter offset.

Negative, each must remain uncoalesced:

- parameter alloca is loaded;
- alloca is passed to a call or has its address taken;
- alloca has more than one store;
- parameter is not the stored value;
- two-word/float parameter (out of scope for this phase).

Add the positive/negative cases at the backend-unit level in
`krc/tests/unit/test_irgen.cpp` or the closest existing backend test file.

### 4. Gain evaluation (decision gate)

Representative set, compiled with the current `krc -O2`:

- `krc/targets/kr232/runtime/display.c`
- `vm/kr232/examples/formtest.cpp`
- `vm/kr232/examples/balanced-tree.cpp`
- one C++ exception fixture (`krc/tests/fixtures/c/exception_cleanup.cpp`)

Measure before and after:

- number of functions containing a store-only parameter alloca;
- total frame bytes from `enter #N` instructions;
- number of generated assembly instruction lines (directives excluded);
- linked image size for formtest as a secondary number.

The primary judgement is the parameter-alloca pattern's frequency and the
instruction/frame reduction. A result is treated as **small** if:

- fewer than 5 representative functions are affected; or
- aggregate assembly instruction reduction is below 0.3% with only a four-byte
  frame reduction per function; or
- the implementation needs escape analysis beyond the predicate above.

If the result is small by those measures, **stop before SSA coalescing, report the
numbers, and ask the owner whether to keep the change**. Do not start the
store-only SSA alloca work without a separate decision.

If the result is meaningful:

- keep the parameter-only change;
- record the measured numbers in `krc/implementation.md`;
- propose step 2 (store-only SSA-alloca coalescing with slot pinning) separately.

## Step-3 result (2026-12-03)

Captured on the representative set, `-O2`, before and after the parameter-only
coalescing:

| Source | Instructions | Frame bytes |
|---|---:|---:|
| `display.c` | 572 -> 559 | 652 -> 584 |
| `formtest.cpp` | 610 -> 578 | 492 -> 428 |
| `balanced-tree.cpp` | 2927 -> 2736 | 2036 -> 1724 |
| `exception_cleanup.cpp` | 2356 -> 2331 | 1536 -> 1484 |
| **Total** | **6465 -> 6204 (-4.0%)** | **4716 -> 4220 (-10.5%)** |

Assembly text size fell from 219,827 to 215,139 characters (-2.1%). This is well
above the "small" threshold: the pattern is frequent, the frame reduction is
material, and the predicate remains within the planned conservative shape.

Decision: **keep the parameter-only coalescing.** Do not start the store-only SSA
alloca work in this batch; that remains a separate proposal because it needs
debug-slot pinning.

## Verification

Focused:

- backend unit tests for the predicate and emitted assembly;
- `krc_tests` and the kr232 runtime/fixture rows;
- debugger locals still resolve the coalesced parameter;
- fixture drift and the debugger kr232 fixtures/goldens;

Batch:

- full Windows Debug and Linux gcc Debug suites;
- regenerate any fixture bytes and goldens affected by the frame-layout change.

## Risks and mitigations

| Risk | Mitigation |
|---|---|
| Alloca has a hidden use the scan misses | Count every operand/incoming use; refuse on unknown forms |
| Debug variable offset and emitted access disagree | Single alias map used by frame layout, slot assignment and debug emission |
| Address-taken alloca is wrongly coalesced | Explicitly require no load/GEP/bitcast/call/PHI use |
| Frame size changes break an assumption | `frame_bytes()` uses the same alias detector as emission |
| Debugger regression | Positive debugger-locals test plus regenerated fixture tests |
| Scope creep into SSA coalescing | Hard stop after this plan's evaluation gate |

## Deliverables

- the detector and coalescing change in `krc/src/backend/kr232_backend.cpp`;
- focused positive/negative tests;
- the measured before/after table and decision;
- refreshed kr232 fixtures/goldens if the change is retained;
- no SSA-alloca change in this batch.
