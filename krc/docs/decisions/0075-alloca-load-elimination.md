# ADR 0075 — Alloca load elimination at `-O1`

Status: accepted (2026-12-01)

**Decision:** D-059. **Relates to:** D-049 (optimisation contract), D-052 (default
level), [ADR 0049](0049-register-allocation-wiring.md), [ADR 0060](0060-o1-default.md),
[ADR 0069](0069-size-optimisation-tier.md), `plan.md` §8.8, [docs/optimize.md](../optimize.md).

## Context

After E1–E6, P1/P2 and the register allocator, the `-O1` IR still carries load
traffic that is not needed. Two shapes are left:

- **A read of a slot whose value is already written on every path into it.** The
  existing `forward_alloca_loads` forwarded within one block and, for a slot with
  a single store in the entry block, across blocks. IRGen loads every variable
  read, so a named variable written on both arms of a branch is re-loaded at the
  join even though the reaching store is known.
- **A load whose result nothing uses.** IRGen emits reads for operand evaluations
  it then discards (the `while (*pointer == ' ')` lowering loads the pointer slot
  twice, once for a lvalue that is not used). `docs/optimize.md` §6 already says
  "a load from a non-volatile slot with no users can go"; E3 never implemented
  that case because it removes only pure instructions.

The slot cannot be deleted — a named variable keeps its frame home for KDBG
(ADR 0049 option A) — but a load through it is removable, so the debugger's view
is unchanged and the emitted text shrinks.

A quick probe at `-O1` over the 26-file corpus and the four runtime sources found both shapes —
forwardable loads (a unique reaching store at the load) and unobserved loads (no users) — for each
non-escaping scalar slot, so the value was measurable before the pass was built. E7 (global CSE)
was measured twice in 2026-11 (`implementation.md`, `2026-11-18T22:40` and `2026-11-19T09:29`):
built, measured at **6 instructions** over each target's corpus, and removed because the 69
candidates in `kr32/libc.c` are mostly in sibling blocks that dominance forbids. It was re-probed
for this decision and remains a fraction of what load elimination takes, so the load pass is the
next one.

## Decision

1. **`forward_alloca_loads` becomes `eliminate_redundant_loads`** in
   `src/ir/passes.cpp`, still target-independent and in the same pipeline slot:
   every `-O1` and above build, immediately before `eliminate_dead_alloca_stores`
   so a temporary that loses its last reader also loses its stores. `-O0` does not
   run it.

2. **Candidates are non-escaping slots.** A slot is a non-volatile `alloca` every
   operand use of which is a load or a store through it. Then the load and store
   instructions are the complete set of readers and writers, so no aliasing
   assumption is needed — which plan §8.4 requires. Any other use (a `getelementptr`,
   a stored pointer, an argument, a return) or any volatile access disqualifies the
   whole slot.

3. **A forward needs a unique reaching store and definite initialization.** The
   pass runs a may analysis whose state is the set of last stores reaching each
   point, and a must analysis of whether the slot is definitely initialized there.
   A load is replaced only when exactly one store reaches it **and** the slot is
   initialized on every path into it. Together those mean the store executes on
   every path to the load, and the stored value dominates its store by SSA rules,
   so the replacement dominates the load — a loop's back edge included: a loop
   that stores a different value on its back edge has two reaching stores and
   nothing is forwarded.

4. **A dead load is removed when its result has no users**, counting terminator
   operands and `phi` incoming values. The slot is a frame object the program
   cannot address, so the read neither faults nor is observable.

5. **Forwarding is gated by the target's value model.** On a backend that keeps a
   value in a register only while every use shares its defining block and no call
   sits between (KR32, the only register-allocating backend), a broader forward
   turns a register-resident value into a store and a load and measured a text
   *growth* (for example `binarytree.c` at `-O1`: −58 IR instructions but +108
   bytes). KR32 passes `LoadForwardingPolicy::RegisterLocalValues`, which forwards
   only a value readable from that same register where the load stands — same
   block, no call between, and not a call's own result — or a constant, parameter
   or global. The frame-per-value backends (KR16, KR216, KR232) take
   `LoadForwardingPolicy::All`: the forwarded value already has a slot, so the
   forward is a pure removal.

6. **One pass, one round to a fixed point.** Both halves share the same candidate
   analysis and both remove loads; the pass repeats per function until a round
   removes nothing, because a forward can expose another load and a removal can
   leave a load with no uses.

7. **No IR, object, symbol or ABI change.** No opcode, type or verifier rule is
   added; the pass changes emitted text at `-O1`/`-O2`/`-Os` only.

8. **Required supporting fix in the KR232 backend.** The pass exposed a latent
   defect in `plan_one_word_value_slots` (`src/backend/kr232_backend.cpp`): the
   first-fit one-word slot colouring treated a value's live range as the closed
   instruction interval `[definition, last use]`, but SSA allows a use in a block
   the definition dominates and that the function lists *earlier*. That value's
   interval is inverted, and a later definition in the definition block could
   reuse its slot and clobber the value before the earlier-listed use read it.
   The colouring now reserves such a slot instead of allowing reuse. Measured
   KR232 `-O0` objects are byte-identical (the shape does not occur there in the
   measured set); at `-O1` and above the layout changes only in functions that
   contain the shape. The existing `krc_link_exception_cleanup_base_kr232` /
   `krc_run_exception_cleanup_base_kr232` row is the regression test: it returned
   1 instead of 42 with the bad slot and passes with the fix.

## Measured effect

Text bytes are the sum of the KRO object's `text` sections from
`krc -c --emit-object`, per [docs/object.md](../object.md). "Corpus" is the 26
files under `tests/corpus/extracted`; each target compiles all but the files its
profile rejects (`floats.c` and `cxx_tls.cpp` on KR16, `cxx_tls.cpp` on KR232).
The runtime row is that target's own source. `-O0` is identical on every row and
target (0 IR, 0 asm and 0 text bytes of difference), so the table gives `-O1`,
`-O2` and `-Os` only.

**Corpus, 26 files (each target's rejects excluded), text bytes:**

| | KR32 | KR16 | KR216 | KR232 |
|---|---:|---:|---:|---:|
| `-O1` | 40,364 → **40,240** (−124) | 32,186 → **30,850** (−1,336) | 37,649 → **36,225** (−1,424) | 37,234 → **36,672** (−562) |
| `-O2` | 35,768 → 35,916 (**+148**) | 30,316 → **29,278** (−1,038) | 37,561 → **36,173** (−1,388) | 37,160 → **36,598** (−562) |
| `-Os` | 35,768 → 35,916 (**+148**) | 26,912 → **26,048** (−864) | 37,561 → **36,173** (−1,388) | 37,160 → **36,598** (−562) |

The corpus IR count at `-O1` falls by 39 (KR32), 177 (KR16), 188 (KR216) and 188 (KR232).

**Runtime source, text bytes:**

| | KR32 `libc.c` | KR16 `libc.c` | KR216 `libc.c` | KR232 `libc_full.c` |
|---|---:|---:|---:|---:|
| `-O1` | 89,916 → **88,800** (−1,116) | 17,834 → **16,896** (−938) | 32,348 → **32,059** (−289) | 86,620 → **83,785** (−2,835) |
| `-O2` | 82,412 → **81,612** (−800) | 17,146 → **16,224** (−922) | 32,328 → **32,051** (−277) | 86,477 → **83,642** (−2,835) |
| `-Os` | 82,412 → **81,612** (−800) | 15,738 → **14,840** (−898) | 32,328 → **32,051** (−277) | 86,477 → **83,642** (−2,835) |

The runtime IR count at `-O1` falls by 106 (KR32), 129 (KR16), 37 (KR216) and 296 (KR232).

**Files that grow are named rather than hidden.** No KR16 or KR216 file grows at any level and no
runtime row grows anywhere. KR32's gate is not perfect: `floats.c` grows 36 bytes at `-O1`, and at
`-O2`/`-Os` `balanced-tree.cpp` +72, `floats.c` +44, `binarytree.c` +36, `FileOpen.cpp` +28 and
`functions.c` 0 text (IR +1) — **+180 bytes of corpus text against the runtime's −800**. KR232 grows
`balanced-tree.cpp` +20 and `lambdas.cpp` +3, both from the one-word value-slot layout changing when
instructions are removed. The "regresses no file" rule of `docs/optimize.md` §9 is therefore met on
the KR16 and KR216 corpus, on every runtime row, and missed by the small KR32/KR232 corpus files
above; the exact KR32 effect cannot be predicted from IR because the allocator's single-block
filter is what decides it.

## Consequences

- `-O1`, `-O2` and `-Os` text shrinks on all four targets, the runtimes most, and
  `-O0` output is byte-identical. Determinism is unaffected: the analyses are
  monotone over a finite lattice and the rewrite order is the instruction order.
- A recorded `<variable>.addr` keeps its slot and its stores, so KDBG's view of a
  named local is unchanged. A load removed by the pass is an instruction whose
  source-line label disappears when it carried one; `-O1` guarantees line/function
  mapping best effort (§8.7) and E1/E2/E3 already remove instructions the same way.
- The pass costs two CFG dataflows and a fixed-point loop per function. The
  analyses are linear in instructions and edges plus the number of stores that
  reach a point; the loop runs at most a handful of rounds. No compile-time
  measurement has been taken beyond the suite's wall time.
- The remaining load traffic is deliberate: loads from address-taken slots,
  globals and pointer-indirect memory are untouched because proving them needs an
  aliasing assumption §8.4 forbids. Widening the candidate set to a pointer whose
  provenance can be proved would be a separate decision.
- The KR32 gate is a measured trade, not a property of the optimiser: a broader
  forward shrinks IR but grows text there because the allocator's single-block
  filter is the better allocator for those values. A future cross-block allocator
  (ADR 0051) would let KR32 take the full pass.

## Alternatives considered

- **E7 global CSE instead.** Built, measured at 6 instructions and removed in
  2026-11; re-probed here and still smaller than load elimination. It needs a
  dominator tree and shares only pure expressions, which E2 already covers per
  block.
- **Dead loads only.** A subset: it leaves the forwardable loads that the same
  candidate analysis already identifies, and on the frame-per-value targets the
  forward is a pure removal.
- **Forwarding without a machine model on KR32.** Measured and rejected: the text
  grows (one load becomes a store and a load when the value leaves the register
  allocation's block) even where the IR instruction count falls.
- **Fix IRGen not to emit the unobserved reads.** That would improve `-O0` too,
  but IRGen's "load every variable read" is the documented lowering shape and the
  dead read is removed per *use*, not per read site: the same load can be needed
  by one consumer and dead for another. The pass sees the whole function.
- **A text-level slot forwarding pass instead (P1 extended).** It cannot cross a
  block boundary without reconstructing the CFG, which `/docs/optimize.md` §6's
  Layer 4 budget forbids, and it would be per-target.
- **Aliasing-based elimination of loads through pointers.** Rejected by plan
  §8.4: the optimiser must not introduce type-based aliasing assumptions.
- **Deleting the slot when its loads are gone.** Rejected for a recorded
  `<variable>.addr`: ADR 0049 option A keeps the debugger's frame home, and the
  dead-store pass already removes an unrecorded temporary's stores and alloca.
