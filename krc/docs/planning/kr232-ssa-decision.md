# KR232 SSA-alloca coalescing — owner decision brief

Status: decision brief, 2026-12-03; planning only
Owner: compiler agent (decision to the repository owner)
Scope: no code, test, fixture, build or commit accompanies this document.
Related: `krc/docs/planning/kr232-ssa-alloca-coalescing.md` (design and
measurement), `krc/docs/planning/kr232-parameter-alloca-coalescing.md` (landed
precedent), `krc/implementation.md` 2026-12-03T15:10 and 2026-12-03T18:42.

## Decision requested

Approve **A**: implement the free-pinning / last-owner form of store-only
SSA-alloca coalescing, refusing every candidate that is not the last owner of
its colour. Do **not** fund **B** (explicit debug-slot pinning) before A, and
keep **C** (stop/defer) as the audit's stop path under the plan's acceptance
gate.

The deferred note this phase answers says the SSA case is deferred because it
"needs debug-slot pinning" (`implementation.md` 2026-12-03T15:10). The
measurement says the measured subset does not need pinning: 14/14
representative and 135/154 breadth candidates are already the last owner of
their colour (plan *Measured evidence*).

## Evidence base

Plan audit, 2026-12-03, `bin/debug/krc.exe -O2`, representative four sources
plus a 43-translation-unit breadth set. Counts come from a throwaway IR parser,
not an instrumented backend, so the first implementation step is a real
detector count; the decision below is conditioned on that replay.

| Measure | Four sources | 43-TU set |
|---|---:|---:|
| functions | 92 | 502 |
| recorded `.addr` allocas | 199 | 1,348 |
| store-only recorded allocas | 68 | 664 |
| candidates (before free-pinning) | 14 | 154 |
| of which 4-byte | 14 | 147 |
| of which sub-word `i8` (refused by type) | 0 | 7 |
| free-pinned (last owner) | 14 / 14 | 135 / 154 |

Baseline at `-O2`: 6,204 instruction lines and 4,220 frame bytes on the four
sources; 35,743 and 36,732 on the breadth set. `-O0` has zero candidates: the
shape is created by E8 (`eliminate_redundant_loads`), so this is an `-O1+` gain.

Planning gain before refusals: four sources -14 instructions (-0.23%) and
-56 frame bytes (-1.33%); breadth -154 / -616. The free-pinned breadth subset
is -135 / -540 (-0.38% / -1.47%); up to 7 of those 135 are sub-word and are
refused by the type clause, so the implemented breadth subset is 128-135 sites,
about -0.36% instructions and -1.39% to -1.47% frame bytes.

## Options

| Option | Shape | Expected gain | Debugger-visible risk | Cost and ordering |
|---|---|---|---|---|
| **A** free-pinning / last-owner | Detector beside the parameter detector; coalesce only when the value is the last owner of its colour; refusal otherwise | Four sources: -14 insn (-0.23%), -56 frame (-1.33%) -> meets the plan gate on frame; breadth: -128/-512 to -135/-540 (about -0.36% / -1.4%) | Debug home moves from the alloca slot to the SSA colour slot; before-initializer display may show an earlier occupant; a wrong last-owner answer would show a stale value | Same footprint as the landed parameter phase (detector, last-owner query, two layout paths, store suppression, tests, fixture refresh); no IR/ABI/format change; one follow-up batch |
| **B** explicit pinning first | Extend a colour slot's expiry so any candidate can pin its home, then coalesce all candidates | Zero on the four sources (all 14 already free-pinned); 19 non-free-pinned breadth candidates, of which up to 7 are sub-word and out of scope anyway, leaving 12-19 one-word sites - <=0.05% instructions / <=0.2% frame before pinning cost; "pinning can cost the word it saves" (plan *Design* 1), so the net per-site frame gain can be zero | A larger risk: it changes colour assignment, so every debug offset in an affected function can move, and it must prove the pinned expiry in both layout paths | Allocator change plus tests; more fixture/golden churn; must never precede A — it delays the whole measured win for no representative gain |
| **C** stop/defer | Record the numbers, stop; no code | None | None | Zero; correct only if the audit/gate fails or the owner rejects the debug-home movement. If the home must not move, the pinning-free reverse alias (D2, plan *Design* 1) has 0 representative and 1 breadth site, so rejection reduces to C |

## Debugger-visible correctness risk

Program semantics are unaffected. A candidate alloca has exactly one
non-debug use, a store, is never loaded and never has its address escape, so
coalescing changes only where the debug record points; suppressing the store
removes a write no program read observes. The risks are confined to debug
information:

1. **Wrong last-owner answer.** A later same-block interval could clobber the
   variable's home, and the debugger would then show a stale value - the exact
   failure the deferred note feared. The safety argument is the colour plan's
   reuse rule (`krc/src/backend/kr232_backend.cpp:411-429`): a colour is reused
   only inside the block that first took it and only when the current owner's
   expiry is before the next interval's start, so the last owner is stable for
   the rest of the function. Mitigate with one detector run shared by both
   layout paths and the plan's negative test that constructs a later reuse.
2. **Earlier occupant.** Before its initializer the variable can display an
   earlier interval's temporary instead of undefined bytes. The source variable
   is indeterminate there, so this is a debug-display limitation to document
   and test, not a correctness issue; the strict sole-owner variant (first and
   last owner) removes it, and its refusal cost can be measured.
3. **Fixture/golden drift.** `promoted_o1.kr232` is predicted to drift (3
   candidates: `caller.scaled`, `main.a`, `main.b`), must be regenerated with
   `debugger/tests/fixtures/kr232/regenerate.ps1` and checked by
   `CheckFixtureDrift.cmake`, two runs one SHA-256. The audit predicts no
   candidate in `session`, `aggregate`, `loaded`, `nested_frames`, `min`,
   `display` or the `-O0` symbols fixtures, so no golden re-record - verify,
   never assume.
4. **Frame/debug disagreement.** The same class the landed parameter phase
   solved with one alias map read from `frame_bytes()`
   (`krc/src/backend/kr232_backend.cpp:444-505`) and emission (`:1986-2047`,
   store suppression at `:2731-2735`). The SSA alias must join that map. Known
   trap: `frame_bytes()` is not ENTER on kr232 (`display_rows`: ENTER `#40` vs
   `frame_bytes()` 44), so the authoritative frame number is the emitted `enter #N`;
   update `frame_bytes()` for the `-Os` inline model but do not add an equality
   test.

The one owner judgement A asks for is accepting that a never-read local's
debug home is the slot its own initializer already writes - the same source
statement, no program read moved - plus the before-initializer display
limitation above.

## Evidence that would settle it

Go/no-go for A, one instrumented audit before implementation:

1. **Detector replay** at `-O0`, `-O1`, `-O2`, `-Os` over the four sources and
   the 43-TU set: free-pinned share at least half of candidates (expected 14/14
   and 135/154) and every refused site attributed to a predicate clause by
   name. If the real detector does not reproduce the free-pinned share, C.
2. **Measured before/after** at `-O2`: emitted `enter #N` sum and instruction
   lines for the four sources and the breadth set; expect about -14 / -56 and
   -128/-512 to -135/-540. The plan keeps A at >=0.3% instructions or >=1%
   frame on the four sources, or with the owner accepting the reported numbers.
3. **Debugger session**: read a coalesced never-read local after its initializer
   and later in the function; the value must be correct; record the
   before-initializer display; optionally measure the sole-owner variant.
4. **Frame rows and fixtures**: `krc_kr232_frame_layout` and
   `krc_kr232_deep_frame` pass; every changed `.debug_var` offset has a matching
   frame change; drifting fixtures regenerate deterministically; double-build
   byte-identical.
5. **Owner acceptance** of the debug-home movement. If rejected, C.

For B specifically, the evidence that would change the ordering is an
instrumented count showing materially more non-free-pinned one-word sites than
the 12-19 the table bounds, together with a measured positive net frame delta
under pinning. The planning evidence points the other way: zero representative
sites and a possible zero net word.

## Recommendation and order

**Recommend A now.**

Order: (1) instrumented audit and per-clause accounting, read-only; (2)
`ssa_alloca_aliases` beside `parameter_alloca_aliases`
(`krc/src/backend/kr232_backend.cpp:174-252`) plus last-owner information in
`ValueSlotPlan` (`:309-312`), computed once and read by both layout paths; (3)
apply the alias in `frame_bytes()` and the emitter's slot assignment and extend
`coalesced_stores`; (4) focused positives and negatives, including the
reused-colour negative and a debugger fixture local; (5) fixture/golden
regeneration and the measurement; (6) one batch gate (Windows Debug + Linux gcc
Debug), as the parameter phase did.

Defer B to a separate proposal after A's measurement. Keep C's stop gate: if
the audit cannot reproduce the free-pinned subset, or the measured gain is
materially below the estimate without a named refusal, stop and report the
numbers rather than widening the predicate or adding pinning.

This brief changes no code, test, fixture or build; its only write is this file.
