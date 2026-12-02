# 0069 — `-Os` is a size tier, not a second name for `-O2`

**Status:** accepted 2026-11-30.
**Date:** 2026-11-30.
**Decision:** `D-057` (and the `-Os` clause of `D-052`).
**Relates to:** `D-049` (optimisation contract), `D-052` (default level),
[ADR 0049](0049-register-allocation-wiring.md), [ADR 0060](0060-o1-default.md),
`plan.md` §8.8, [docs/optimize.md](../optimize.md).

## Context

`plan.md` §8.8 and `D-052` said that `-O2` and `-Os` take the same path in v1:
the `-O1` pipeline, `inline_small_functions`, promotion of named locals, and a
second text-pipeline fixed point kept only when it made the text smaller. The
last sentence said outright that "`-Os` takes the same path as `-O2` in v1; the
size-oriented divergence is not implemented".

That is a flag accepted and not honoured. `-O2` and `-Os` produced
byte-identical objects, `krc_optimization_levels` only checked that `-Os` was
accepted and deterministic, and the compiler had exactly one inlining policy:
a callee with one call site and at most twelve IR instructions is inlined, and a
body used at several call sites is never duplicated. Neither half of that is a
size policy — the twelve-instruction cap is a heuristic for the call-site win,
and refusing every second call site leaves the bytes on the table when a
three-instruction body is called from three places.

This ADR settles the `-Os` side of the optimisation contract. It does not
change `-O0`, `-O1` or `-O2`; `-O2`'s emitted text must be byte-for-byte what it
was before this decision. *(Amended 2026-11-30: `-O2`'s KR32 text moves by the
producer-move removal in the amendment below; its KR16 text does not.)*

## Decision

1. **`-Os` is a distinct size tier in v1.** It shares the `-O1`/`-O2` IR passes
   and the shared text pipeline, and adds:

   - **A size-oriented inlining policy** (`InlinePolicy::Size`). A
     single-call-site leaf is still inlined — whether or not the budget can price
     its instructions, because one call site cannot grow the text — and the `-Os`
     body cap is 64 IR instructions rather than `-O2`'s 12: with one call site the
     body only relocates while the CALL, the callee's frame and its `.cpp_except`
     descriptor disappear, so the text cannot grow. A body used at several call
     sites is inlined only under a strict no-growth budget:

     ```
     (call_sites - 1) * body_cost <= call_sites + 6
     ```

     where `body_cost` charges every IR instruction the largest machine
     expansion the backends produce for it (a three-operand integer operation is
     charged two operand loads, the operation and a result store) and the
     constant 6 is the minimum prologue/epilogue instruction count every backend
     emits for a function. The budget refuses: recursion, an address-taken
     callee, a callee named by a global initializer, more than eight call sites,
     any instruction whose lowering has an unbounded expansion (a call-shaped
     helper, `select`, an aggregate or intrinsic copy), and any instruction on a
     64-bit integer type. A body that does not fit is not inlined.

   - **A KR32 size peephole** (`coalesce_producer_moves`). The emitter computes
     every value in a scratch register (`R12`–`R15`) and copies it to an
     argument/return register with a `MOV`. `-Os` rewrites the producer to write
     the destination directly and drops the copy, using the shared text CFG's
     liveness: the copy's source must be dead after it, its destination must be
     untouched between the producer and the copy, and the producer must be a
     three-operand integer operation. The `-O1` copy coalescer refuses this
     across a branch-target label; the size pass accepts it only when liveness
     proves the scratch register dead on the other side.

   - **A KR16 size peephole** (`forward_kr16_store_loads`). On the 64 KiB target
     `-Os` removes a `LD Rd,[SP+k]` (or `LDB`) that reads back the value the
     immediately preceding `ST [SP+k],Rd` (or `STB`) of the same width wrote,
     when only `.Ldbg` line labels or the IR-entry `.entry` label — which no
     branch can target — sit between them.

   KR216 and KR232 run `-O2`'s pipeline unchanged. Their addressing makes a
   larger caller frame widen an address encoding, so relocating a body into the
   caller can cost bytes even at one call site; a fixture sweep found two files
   on each target where the IR inlining policy grows `.text`
   (`aggregate_arguments.cpp` +39 and `longlong_arith.c` +31 on KR216;
   `aggregate_arguments.cpp` +1 and `copy_constructor_only.cpp` +15 on KR232).
   Until the budget models frame size, the size policy is a KR32/KR16 decision
   and `-Os` on KR216/KR232 emits the same text as `-O2`. *(Superseded by the
   2026-11-30 amendment below: the budget prices frame growth and the size
   policy runs on all four targets.)*

2. **The no-growth contract is measured, not asserted.** For the fixtures in
   `tests/fixtures/c/os_size.c` and `os_size.cpp`, `-Os` `.text` must be
   strictly smaller than `-O2`'s and the program must still run; on any other
   measured fixture it must not be larger. `-Os` output is byte-identical across
   two runs. The tests are `krc_os_size_{c,cpp,kr16,kr216,kr232}`,
   `krc_link/run_os_size_*`, `krc_determinism_os_object`, and the extended
   `krc_optimization_levels`.

3. **`-O2`, `-O1` and `-O0` are unchanged.** The inliner keeps its old policy
   for them, the two new peepholes run only at `-Os`, and the shared text-CFG
   analyzer's historical reading is preserved for the existing dead-move pass.

## Measured effect

Text bytes are the sum of the KRO object's `text` sections, from
`krc -c --emit-object` (with `--emit-object` and `--target` as needed), at the
revision this ADR accompanies.

| Set | `-O1` | `-O2` | `-Os` | `-Os` vs `-O2` |
|---|---:|---:|---:|---:|
| KR32 corpus, 22 executable files | 37,996 | 33,764 | 33,640 | −124 (−0.37%) |
| `targets/kr32/runtime/libc.c` | 89,916 | 82,644 | 82,412 | −232 (−0.28%) |
| `targets/kr16/runtime/libc.c` | 17,834 | 17,146 | 15,738 | −1,408 (−8.21%) |
| `targets/kr216/runtime/libc.c` | 31,808 | 31,788 | 31,788 | 0 |
| `targets/kr232/runtime/libc_full.c` | 86,638 | 86,495 | 86,495 | 0 |
| `tests/fixtures/c/os_size.c` | 572 | 448 | 292 | −156 (−34.8%) |
| `tests/fixtures/c/os_size.cpp` | 760 | 640 | 492 | −148 (−23.1%) |

No measured file grew. The corpus delta comes from the KR32 peephole; the KR16
runtime delta is the store/load forwarding; the two fixtures exercise both the
peephole and the inlining policy. KR216 and KR232 are unchanged by design: the
size policy is disabled there because IR inlining can widen an address encoding
when the caller's frame grows, which the fixture sweep measured as growth on two
files per target. *(Amended 2026-11-30: the frame-aware budget enables the policy
there and the measured deltas are in the amendment below; the `-O2` columns move
where the KR32 peephole now runs at `-O2`.)*

## Consequences

- `-Os` is a real tier: a build with the flag is smaller than `-O2` on the
  corpora above, and the difference has a test that fails if it disappears.
- The size policy is a budget, not a proof: the cost model is a set of upper
  bounds, and the six-instruction frame floor is a lower bound. A backend change
  that makes an IR instruction expand further than its charge, or a prologue
  shorter than six instructions, invalidates the no-growth claim. The budget
  constants are recorded in `src/ir/inline.cpp` for that reason. *(Amended
  2026-11-30: the floor is target-supplied — six on KR32/KR16, three on
  KR216/KR232 — and the frame growth is priced by the backend's own layout; see
  the amendment below.)*
- The thresholds are untuned. The single-call-site body cap (64), the call-site
  count cap (8) and the frame floor (6) were chosen to be conservative; a
  measurement over the runtime and corpus shows no growth, but no attempt was
  made to find the smallest text these knobs allow. *(Amended 2026-11-30: the
  constants were measured; the amendment below records the matrix and keeps 64,
  8 and the per-op charges on evidence.)*
- The budget prices instructions, not frame growth. That is why one call site is
  accepted even when the body cannot be priced at all (a 64-bit operation is the
  case that first went wrong: refusing it made `longlong_arith.c` 340 bytes
  larger at `-Os` than at `-O2`), and why the whole policy is off on the two
  targets whose addressing widens with the frame. A sweep over every fixture that
  compiles as one unit is the regression net for both facts: on KR32 180 files
  are smaller and 393 equal, on KR16 463 are smaller and 38 equal, and on KR232
  and KR216 all are equal; no file grows. *(Amended 2026-11-30: the budget now
  prices frame growth on the two widening targets, and this round's sweep counts
  are in the amendment.)*
- The two peepholes are not run at `-O2`. They remove bytes at `-O2` too, but
  turning them on there changes `-O2`'s emitted text, which this decision
  deliberately leaves untouched until that change is measured on its own.
  *(Amended 2026-11-30: the KR32 producer-move removal now runs at `-O2` on the
  measured evidence in the amendment below; the KR16 forwarding stays `-Os`-only
  because enabling it there made `-Os` larger than `-O2` on one file.)*
- KR216 and KR232 get no size-only text pass and no size inlining. Their
  pipelines already forward some frame traffic at every level, and a size policy
  for them needs a frame-size-aware budget: enabling the current one grows text
  on two fixture files per target. `-Os` therefore emits `-O2`'s text there, and
  two test rows pin that (`krc_os_size_kr216`, `krc_os_size_kr232` assert "not
  larger", which for them means equal). *(Amended 2026-11-30: the frame-aware
  budget enables the size policy there; `krc_os_size_kr216`/`krc_os_size_kr232`
  still assert "not larger" and `krc_os_size_kr216_frames`/`_kr232_frames` pin a
  strictly smaller fixture.)*
- The inliner's cloned instructions keep empty IR names, so `--dump-ir` prints
  an inlined result and its uses as `add i32 1, 1` / `%`. That is pre-existing
  (single-call-site inlining did the same), not introduced here; it is a dump
  defect, not a codegen one.

## Alternatives considered

- **Keep `-Os` as an alias for `-O2`** (the previous contract). Rejected: the
  flag is documented, and a documented level that does nothing is a promise
  with no gate — the same defect `docs/optimize.md` F3 recorded for `-O1`.
- **Make `-Os` skip inlining.** Rejected: a single-call-site inline removes a
  call frame, so dropping it grows text. The size tier has to keep the shrinking
  inlines and reject only the growing ones.
- **Turn the peepholes on at both `-O2` and `-Os`.** Deferred rather than
  rejected: it changes `-O2`'s text, and this round's contract says `-O2` does
  not move. Once measured on its own it is the natural next step. *(Taken
  2026-11-30 for the KR32 producer-move removal only; the KR16 forwarding was
  measured and stays `-Os`-only. See the amendment.)*
- **Choose the inlining decision by assembling both variants and comparing the
  byte size.** Rejected for v1: it needs a second full emit per callee inside
  the IR pipeline, which the driver cannot express today, and it would make
  `-Os` compile time grow with the number of call sites.
- **Run the same size inlining on KR216 and KR232.** Rejected by measurement: a
  fixture sweep gives two files per target that grow
  (`aggregate_arguments.cpp`, `longlong_arith.c` on KR216;
  `aggregate_arguments.cpp`, `copy_constructor_only.cpp` on KR232), because a
  larger caller frame can push an address out of its short encoding. The policy
  stays a KR32/KR16 decision until the budget prices the frame. *(Reversed
  2026-11-30: the budget now prices the frame and the same sweep grows no file;
  see the amendment.)*
- **Make the size policy a pass of its own over the emitted text.** Rejected:
  inlining at the text level needs the callee's slot layout and register
  assignment, which is exactly the machine-IR problem `ADR 0051` is about.

## Amendment — 2026-11-30: frame-aware budget, KR216/KR232 enabled, constants measured

**Status:** accepted 2026-11-30. **Decision:** D-058 (amends D-057). This
amendment supersedes the last paragraph of Decision 1 (KR216 and KR232 run
`-O2`'s pipeline unchanged), the six-instruction frame floor stated in Decision 1
and in the Consequences, the two "Measured effect" rows that report KR216 and
KR232 unchanged, and the KR216/KR232 paragraphs of Consequences and Alternatives.
The rest of the decision stands.

The tier shipped with a budget that priced the cloned body against the calls and
the frame it removes, but not the frame the body spills into its caller. On KR216
and KR232 a frame access names its slot through a direct displacement (127 bytes
on KR216, 128 on KR232); past that the backend materialises the address in a
scratch register, which costs three instructions instead of one. A body that
merely relocates can therefore grow the caller's text, which is why the tier was
held to KR32/KR16.

### The frame-aware budget

A backend supplies the IR inliner with a `SizeInlineFrameModel`
(`src/ir/passes.h`):

- `slot_bytes(const Instruction&)`: the frame bytes cloning one instruction
  reserves — one target slot for a scalar (2 bytes on KR216, 4 on KR232), the
  rounded size plus one slot of alignment slack for a wide value, and the whole
  allocated size for an alloca. The sum over a callee's body is an upper bound on
  the caller's frame growth.
- `frame_bytes(const Function&)`: the backend's own layout for a function.
- `direct_frame_limit`: 127 on KR216, 128 on KR232.
- `frame_instructions`: the prologue/epilogue instruction count the inline
  removes — six on KR32/KR16, three on KR216/KR232 (ENTER, LEAVE, RET).

The inliner collects every function that calls the callee and accepts the inline
only when

```
frame_bytes(caller) + call_sites(caller) * body_slot_bytes <= direct_frame_limit
```

for every caller, i.e. when cloning the body cannot push an access past the
displacement. A body past `-O2`'s 12-instruction cap is inlined at one call site
only under that test; a body `-O2` would also inline keeps `-O2`'s decision, so
`-Os` cannot become larger than `-O2` wherever the `-O2` inline was the smaller
form; a body used at several call sites must also fit the instruction budget
unchanged by this amendment. An inline whose growth could widen an access is
refused, and a refused body that `-O2` does not inline leaves the file at `-O2`'s
text.

### Measured effect

Text bytes are the sum of the KRO object's `text` sections, from
`krc -c --emit-object`, at the revision this amendment accompanies. "Sweep" is
every file under `tests/fixtures/c` that compiles as one unit on the target.

| Set | `-O1` | `-O2` | `-Os` | `-Os` vs `-O2` |
|---|---:|---:|---:|---:|
| KR32 corpus, 22 executable files | 37,996 | 33,704 | 33,704 | 0 |
| KR32 `targets/kr32/runtime/libc.c` | 89,916 | 82,412 | 82,412 | 0 |
| KR16 corpus, 20 files | 30,712 | 28,956 | 25,674 | −3,282 |
| KR16 `targets/kr16/runtime/libc.c` | 17,834 | 17,146 | 15,738 | −1,408 |
| KR216 corpus, 21 files | 33,554 | 33,466 | 33,466 | 0 |
| KR216 `targets/kr216/runtime/libc.c` | 31,808 | 31,788 | 31,788 | 0 |
| KR232 corpus, 21 files | 34,687 | 34,615 | 34,615 | 0 |
| KR232 `targets/kr232/runtime/libc_full.c` | 86,620 | 86,477 | 86,477 | 0 |
| `os_size.c` (KR32) | 572 | 428 | 292 | −136 |
| `os_size.cpp` (KR32) | 760 | 628 | 492 | −136 |
| `os_size_frame.c` (KR32 / KR16 / KR216 / KR232) | 852 / 532 / 623 / 643 | 560 / 442 / 619 / 638 | 512 / 378 / 536 / 629 | −48 / −64 / −83 / −9 |

The corpus and runtime `-O2` columns on KR32 are lower than the original
measurement because the KR32 producer-move removal now runs at `-O2` (see below);
`-Os` is unchanged. KR16's `-Os` column is the store/load forwarding, which stays
`-Os`-only.

The sweep at this revision, all four targets, `-O2` vs `-Os`: on KR32 586 files
compile — 8 smaller, 578 equal, **0 larger** (`-O2` 294,516, `-Os` 293,900); KR16
510 — 472 smaller, 38 equal, 0 larger (176,360 → 161,830); KR216 563 — 3 smaller,
560 equal, 0 larger (237,648 → 237,511); KR232 546 — 2 smaller, 544 equal, 0
larger (243,451 → 243,433). No file grows on any target, and no corpus file or
runtime changes on KR216/KR232.

The KR216/KR232 case is the one the tier was disabled for. With the size policy
enabled and no frame pricing the same sweep grows `aggregate_arguments.cpp` by
39 bytes (4,400 → 4,439) and `longlong_arith.c` by 31 (2,495 → 2,526) on KR216,
and `aggregate_arguments.cpp` by 1 and `copy_constructor_only.cpp` by 18 on
KR232. With the model they are equal: the growing inlines are single-call-site
bodies past `-O2`'s cap that land in a large caller frame, and the model refuses
them. The accepted ones are three files on KR216 (`kr16_arguments.c` −41,
`os_size_frame.c` −83, `thread_local_storage.c` −13) and two on KR232
(`os_size_frame.c` −9, `thread_local_storage.c` −9). The model also refuses four
inlines that the unpriced budget accepted and that shrank the file
(`copy_constructor_only.cpp` −17 and `side_effects_once.c` −36 on KR216); refusing
them costs bytes but is what makes the no-growth claim hold.

### Constants

The original constants were conservative guesses; a matrix of variants measured
over the fixture sweep (KR32/KR16) and the KR216/KR232 fixture list is what keeps
each one, and every kept value has evidence rather than a guess:

| Change | KR32 sweep | KR16 sweep | Verdict |
|---|---:|---:|---|
| single-site cap 64 → 256 | unchanged | unchanged | keep 64; raising it changes no file |
| single-site cap 64 → 12 | +204 | +38 | keep 64; the 13–64 range does real work |
| site limit 8 → 4 or 32 | unchanged | unchanged | keep 8; not binding, no evidence to move it |
| per-op costs halved | −20 | +2, and `thread_local_storage.c` +4 | keep the charges; cheaper costs accept an inline that grows text |
| frame floor 6 → 8 | −12 | +2, and `thread_local_storage.c` +2 | keep 6 on KR32/KR16; 8 accepts a growing inline |
| frame floor 6 → 3 | +272 | +142 | keep 6 on KR32/KR16 |

The frame floor is 3 on KR216/KR232 because their prologue/epilogue is ENTER,
LEAVE and RET; measuring the three accepted KR216 inlines and two KR232 inlines
with floor 3 produces the same files and the same deltas (KR216 237,511, KR232
243,433), so the smaller, true floor costs nothing. The per-op charges are not
guesses to be minimised: the growing `thread_local_storage.c` case shows a
cheaper charge model accepting a copy whose real expansion is larger, which is
exactly the failure the no-growth contract forbids.

### The peepholes at `-O2`

The KR32 producer-move removal is a pure byte removal and runs at `-O2` as well
as `-Os` from this amendment: over the 586-file sweep its `-O2` output is 1,356
bytes smaller on 185 files and larger on none, and the suite exercises the result
at `-O2`. The KR16 store/load forwarding stays `-Os`-only: at `-O2` it removes
14,226 bytes across 471 files and grows none, but it removes 114 bytes from
`copy_constructor_only.cpp`'s non-inlined `-O2` form and fewer from the `-Os`
form the size policy produces, so `-Os` ended four bytes larger than `-O2` on
that file and the tier's no-growth contract failed. `-O2` therefore keeps its
historical text there, and the contract holds (510 files, 0 larger).

### Consequences of the amendment

- The size tier runs on all four targets. The frame model's refusal rule is what
  makes the no-growth claim on KR216/KR232; it is conservative by construction
  and gives up shrink where it cannot prove the frame stays direct (four fixture
  files on KR216, one on KR232 are left at `-O2`'s text).
- The budget's frame floor is target-supplied and matches the backend's
  prologue/epilogue, so a backend change that removes or adds a frame instruction
  invalidates the constant in a way the amendment's measurement would catch.
- `-O2`'s text moves only by the KR32 producer-move removal; the KR16 forwarding
  keeps `-O2` byte-identical to the original decision.
- The constants live in `src/ir/inline.cpp` and the frame facts in the target
  backends (`inline_slot_bytes`, `kDirectFrameLimit`); the measured values are
  in `docs/optimize.md` §14.2.
