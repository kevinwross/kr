# ADR 0065: Complete exception handling on KR232

- Status: accepted — approved by the owner 2026-11-28; Q5-A is satisfied: the
  kr232 plan revision 0.19 (2.9 and M6/§15) was approved the same day
- Date: 2026-11-28
- Decision: D-054 (accepted; the Appendix A row is added with this approval)
- Supersedes: none; for KR232, D-054 supersedes D-051's `has_eh` clause, and
  ADR 0057's matching `has_eh` statement is historical rather than rewritten
- Related: ADR 0026 (exception descriptors and unwinder), ADR 0027 (destructor
  cleanup), ADR 0038 (`has_eh` is load-bearing), ADR 0055 (KR216 exceptions),
  ADR 0057 (KR232 ABI)

## Context

KR32 has complete C++ exception handling. `kKr32.has_eh` is true; the backend
lowers `Invoke`, `LandingPad` and `Resume`; every function emits a `.cpp_except`
descriptor; `targets/kr32/runtime/eh.s` provides `__cxa_throw`,
`_Unwind_Resume`, the table lookup and the frame walk; `libc` provides the
`__cxa_*` helpers; and the executed `krc_run_exceptions` and
`krc_run_exception_cleanup` rows prove it, including destructor cleanup on
propagation. KR216 has the same shape under ADR 0055.

KR232 has none of it. `kKr232.has_eh` is false, so IRGen creates no cleanup
landing pads; `src/backend/kr232_backend.cpp` implements none of `Invoke`,
`LandingPad`, `Resume` or even `Unreachable` (a `throw` fails with
`opcode 44 is not implemented yet`); `targets/kr232/runtime/fileio_full.s`
provides only a terminating `_Unwind_Resume` stub and states that there are no
unwind tables; and `docs/abi-kr232.md` says the hardware exception frame pointer
"has nothing to do with C++ exceptions". The manual records the KR232 exception
runtime as "not applicable", and the sibling `kr232-plan.md` scopes C++ to
virtual dispatch only.

This is a feature request from the owner: bring KR232 to complete exception
handling on par with KR32. It is not a defect fix, so it needs a decision rather
than a patch, because it changes the target capability set, the ABI, the object
format (a new allocated section) and the runtime contract.

KR216 is deliberately out of scope. It already has exceptions; this decision
neither changes nor re-validates them.

## Decision

KR232 gains C++ exception handling with the same language semantics and the same
`.cpp_except` table-driven design as KR32, differing only where the KR232 ISA
and ABI require it.

The paragraphs below state the proposed choice. The five questions at the end
are the points where a defensible alternative exists; the decision text is
updated to match the answers before the status becomes accepted.

### Capability and language surface

- `kKr232.has_eh` becomes **true**. That is what makes IRGen emit cleanup
  landing pads (ADR 0038) and what makes `throw`/`try`/`catch` legal for the
  target.
- `-fno-exceptions` continues to disable the feature for a translation unit or
  program; a program built with it has no `.cpp_except` section and no EH
  runtime dependency.
- The supported semantics match KR32 and go to the language contract: `throw` of
  a class type; catch by value, by reference and by `const` reference, including
  the unnamed `catch (T)` form; cleanup landing pads that run destructors in
  reverse construction order; `_Unwind_Resume` chaining; `__cxa_rethrow`; the
  exception object destroyed once when its handler exits; uncaught exceptions
  terminating the program; and catch matching through the target's typeinfo.
- A by-value handler copy-initialises the handler's parameter from the exception
  object using the class's copy constructor, or the implicit field-wise copy when
  there is none, and installs the handler's static vtable so a thrown derived
  object slices correctly. The parameter is a handler-scope automatic object and
  is destroyed on normal exit and during propagation. This was a follow-up the
  owner directed on 2026-11-29, after the first implementation round correctly
  found that every target rejected `catch (T e)`; the kr232 plan records the
  restored gate as revision 0.21.
- An exception that would be caught by no frame terminates with exit status
  **134**, the same value KR32 uses.

### Section and descriptor

`.cpp_except` becomes an ordinary allocated, read-only section of the KR232
object and run image, exactly as it is for KR32:

- The linker merges every object's `.cpp_except` by name, defines
  `__krc_eh_start` and `__krc_eh_end` around the merged bytes, and keeps the
  section reachable when section GC runs. The linker already does this by name;
  KR232's assembler and object writer must learn the section.
- Descriptor words are 32-bit, little-endian, 4-byte aligned, and every address
  is an absolute address patched by the linker:

  | Offset | Field |
  |---|---|
  | 0 | magic `0x48453233` ("32EH" in memory) |
  | 4 | `func_start` — first byte of the function |
  | 8 | `func_end` — first byte after the function |
  | 12 | `region_count` |
  | 16 | `region_count` × { `start_pc`, `end_pc`, `landing_pad` } |

- A region covers the protected call site: `start_pc` is the first instruction
  of the `invoke`, `end_pc` is inclusive and is the return address the call
  leaves, and `landing_pad` is where the unwinder enters for that site. This
  matches KR32's inclusive `start ≤ pc ≤ end` comparison.
- **A descriptor is emitted for every function that contains at least one
  `invoke`.** KR32 emits one for every function because its unwinder needs the
  frame size of every frame it walks; KR232's frame chain is fixed (`[FP]` is
  the saved FP and `[FP+4]` the return address), so the walk needs no
  per-function metadata to step a frame. A function without an `invoke` has no
  protected region and therefore no descriptor.
- The descriptor has **no `frame_size` field**, unlike KR32's and KR216's. The
  fixed chain makes it dead weight for stepping a frame, and the one value the
  unwinder could otherwise want it for — restoring SP when landing in a frame —
  is not needed in the table: the backend knows the function's frame size and
  `ENTER`'s mask when it emits that pad, and the pad prologue restores SP itself
  (see Backend). The omission is about the **table**, not about the backend:
  the frame size is still a compile-time value it computes and emits code with.

### Backend

`src/backend/kr232_backend.cpp` implements, with the same IR semantics KR32
uses:

- `Unreachable` — a terminating instruction (trap or exit), instead of the
  current "not implemented".
- `Invoke` — the call, a recorded EH region, and the normal edge; the abnormal
  edge is entered by the unwinder, not by a branch.
- `LandingPad` — the pad's first instructions restore SP before any call:
  `SP = FP − (frame_size + 4 × popcount(ENTER mask))`, the value `ENTER` left
  when it allocated the frame. The backend knows both operands at compile time
  (its frame layout already computes them), so this is emitted code, not a
  descriptor field; one encoding is `ld rX, #-(delta)` then `add r15, r13, rX`.
  After that the pad materialises the exception object and its typeinfo from
  R2/R3 into the reserved 8-byte EH scratch slot. Catch selection (which clause
  matches) is the pad's IR code, as on KR32. Skipping the SP restore would let
  the first handler that calls `__cxa_begin_catch`, a destructor or user code
  build its frame over the frames being unwound.
- `Resume` — call `_Unwind_Resume` with the exception object.
- Function prologues gain the EH scratch slot only when the function has a
  landing pad; functions without one keep their current frames.

The landing-pad register ABI is the one deliberate divergence:

- KR32 enters a pad with the exception object in **R0** and its typeinfo in
  **R1**. KR232's R0 and R1 are the constant registers, so the pad is entered
  with the **exception object in R2** and the **typeinfo in R3**. The backend
  consumes those two registers into the EH scratch slot; nothing else in the
  ABI changes.

### Runtime

A new `targets/kr232/runtime/eh.s` provides, adapted from KR32's:

- `__cxa_throw(object, typeinfo, destructor)` — writes the 16-byte header
  (`typeinfo`, `destructor`, `previous exception`, spare), publishes
  `__krc_current_exception`, and starts the walk: the walker's frame register
  R8 is loaded from **R13**, the throwing function's frame pointer, and the
  walker's PC register R9 from the return address at `[SP]`. R8/R9 are the
  unwinder's own state, not ABI inputs or outputs.
- `_Unwind_Resume(exception)` — continues the walk from the resume call site
  (return address at `[SP]`, frame unchanged).
- The walk: look up the descriptor covering R9; if a region matches, load the
  current exception from `__krc_current_exception`, set R2 to the thrown object
  (`header + 16`) and R3 to the header's typeinfo, and jump to the landing pad,
  whose prologue has already restored SP to the frame's locals base; otherwise
  step R9 = `[R8 + 4]`, R8 = `[R8]`. When R8 reaches 0 no frame handles the
  exception and the program exits with status 134.
- `__krc_eh_lookup(pc)` — scans the merged table and returns the landing pad,
  or 0. Unlike KR32 it publishes no frame size.

`libc_full.c` already provides the 16-byte exception header, `__cxa_allocate`,
`__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow`, and
`__krc_eh_matches`; these are reused unchanged. They reference
`__krc_current_exception` and `_Unwind_Resume` unconditionally, so those two
names cannot simply be removed from the runtime: every program that links
`libc_full` — with or without exceptions — must resolve them.

`fileio_full.s` therefore keeps both definitions, but as **weak** symbols: a
zero word for `__krc_current_exception` and the existing two-instruction trap
for `_Unwind_Resume`. `eh.s` defines the same two names **strongly**. The KR232
linker already prefers a strong definition over a weak one (it does so for
vtables), so:

- a program that never throws links `libc_full` and gets the weak stub — two
  instructions and a zero word, no unwinder;
- a program that links `eh.s` gets the real unwinder, which overrides the weak
  definition;
- a program that throws but does not link `eh.s` fails at link with
  **`undefined symbol '__cxa_throw'`**, because `__cxa_throw` exists only in
  `eh.s`; the weak stub cannot turn that into a silent run-time stop.

The three consumers that currently link `libc_full` without `eh.s` —
`kr232/examples/stng/build.cmake`, `krdbg/scripts/build-startrekng-kr232.ps1`
and `krcompiler/cmake/BuildAndRunStartrekng.cmake` — keep working unchanged for
that reason. They (and any other caller) gain `eh.s` only if they start using
exceptions.

### Packaging and documentation

- The staged KR232 runtime ships `eh.s`; the documented link line for an
  exception-using program adds it, as KR32's does.
- `docs/abi-kr232.md` gains an exception section: the descriptor, the
  landing-pad registers, the header layout and the terminate status.
- `docs/krc-user-manual.md` changes the KR232 exception-runtime row from
  "not applicable" to `targets/kr232/runtime/eh.s`.
- The compiler plan's §6.3 feature matrix gains the KR232 row (and stops
  claiming the matrix is the only capability statement).
- Appendix A gains D-054 on acceptance.
- **Plan home is a requirement, not a sentence edit.** The sibling
  `kr232-plan.md`, whose C++ decision 2.8 stops at virtual dispatch and whose
  M0–M5 are recorded complete, gains a new §2 decision row **2.9 — C++ exception
  handling** and a new milestone **M6** with its own §15 section and exit gate.
  M6 depends on M3's backend and runtime, not on M5's kernel; the plan places
  §15 after §14 so the existing §11–§14 citations do not move. Q5-A means that
  document's owner approves both in the same round as this ADR; without them the
  ADR has no implementation home.
- The kr232 repository has proposed this as plan revision **0.19** — 2.9, the M6
  row and §15 — in its working tree. It is uncommitted and its Status row keeps
  0.18 approved, so 0.19 remains proposed until the owner approves it.
- The two recorded capability statements that say `has_eh` false are **§7's M2
  `TargetProfile` bullet** — not §2 — and `kr232-impl.md`'s M2 checkbox list.
  Both flip in the same change that enables the code, not in the plan revision.

### Tests

The change is accepted only with executed rows, not link-only rows:

- `krc_link_exceptions_kr232` and `krc_run_exceptions_kr232` — the KR32
  fixture, built and run for KR232, asserting the same observable outcome.
- `krc_link_exception_cleanup_kr232` and `krc_run_exception_cleanup_kr232` —
  a destructor runs while the exception propagates, and the handler observes
  the value.
- Catch by value, by reference and by `const` reference (including the unnamed
  by-value form); nested frames;
  `rethrow`; an exception caught in a different translation unit; and an
  uncaught exception exiting 134.
- A program built with `-fno-exceptions` has no `.cpp_except` section and
  throws no link failure.
- A program that throws but is linked without `eh.s` fails at link with
  `undefined symbol '__cxa_throw'` — the negative case of the weak-stub split.
- **The positive case of that split:** a program linking **both** `fileio_full`
  and `eh.s` and throwing must run the unwinder and reach its handler with a
  distinct status. The weak trap stub exits 1, so the row fails if the linker
  does not prefer the strong `eh.s` definition.
- A handler that calls a function, and a cleanup pad whose destructor calls one,
  must not corrupt the stack: the row asserts the expected status after the
  call, which is what covers the pad-entry SP restore.
- The existing KR232 suite and the Windows/Linux rows stay green, including
  determinism: the same source builds byte-identically on MSVC, GCC and Clang.

## Consequences

Easier: KR232 becomes usable for the same C++ programs as KR32; the existing
IRGen cleanup machinery and the `.cpp_except` linker path are reused; the fixed
frame chain makes the unwinder simpler than KR32's and removes a metadata field.

Harder: a target, ABI and object change is frozen once shipped, so the
descriptor and the R2/R3 pad ABI must be right before the first image is
accepted. The KR232 assembler and its own object writer now carry a fourth
section, and the runtime gains a hand-written unwinder that must be tested
across cleanup, resume and terminate paths.

Compatibility: images and objects without `.cpp_except` are unchanged; the
capability bit affects code generation only for translation units that use
exceptions. A program that never throws still links `libc_full` alone and
resolves the two unwinder references against the weak stub in `fileio_full`, so
it carries no unwinder. A program that throws must link `eh.s`; without it the
link fails with `undefined symbol '__cxa_throw'`, which is the intended loud
failure rather than the current silent run-time stop.

Not in scope: KR216 (already supported, untouched), KR16 (still no exceptions;
it keeps its diagnostic), and any change to KR32's established behaviour.

## Alternatives considered

- **Diagnostic only.** Refuse `throw` for KR232 with a target-specific message
  and keep `has_eh` false. Cheap and satisfies the new-target guide's
  requirement, but it is a refusal, not the feature requested.
- **Reuse the KR32 descriptor unchanged, `frame_size` included.** One record
  format for both targets and one unwinder shape. Rejected: KR232's frame chain
  is fixed, the field would be written and never read, and a target-specific
  format documents the difference honestly.
- **Copy KR216's design wholesale.** KR216 has its own 16-bit record and header
  layout; adopting it would import 16-bit conventions into a 32-bit target and
  diverge from KR32, which is the stated parity goal.
- **Enter landing pads in R0/R1 like KR32.** Impossible: R0 and R1 are the
  constant registers on KR232.
- **Put the runtime in `libc_full.c` instead of a separate `eh.s`.** Rejected:
  an image that never throws should not link an unwinder, which is exactly the
  split KR32 keeps.
- **Remove the `_Unwind_Resume` stub and require `eh.s` from every consumer.**
  Rejected: `libc_full` references `_Unwind_Resume` and
  `__krc_current_exception` unconditionally, so every current consumer (stng,
  the krdbg Startrek build, the compiler's startrekng rows) would need `eh.s` or
  a changed libc. Weak stubs keep the split without touching those callers.
  This was the ADR's earlier position and the review's first blocker.
- **Move all `__cxa_*` helpers into `eh.s` so `libc_full` has no EH references
  at all.** Rejected for now: `__cxa_allocate/begin/end` need `malloc`/`free`
  and are C code; rewriting them in assembly to satisfy layering costs more code
  and more risk than two weak words. This is the fallback if weak data symbols
  prove unreliable in the KR232 linker.
- **Add a `frame_size` or pad-SP field so the unwinder sets SP before the
  jump.** Rejected: the value is a compile-time constant of the function that
  owns the pad, the pad prologue can restore it in two instructions, and a table
  copy is a second source of truth that can disagree with the code. This was the
  alternative the second review offered for its SP finding.

## Approval questions (answered 2026-11-28)

All five were answered interactively, each at its recommendation. **I don't know
yet** remains a legitimate answer for any future revision: it would leave that
question open, block the clause it concerns, and keep the ADR `proposed` while
the rest is discussed. The recommendation is the option I would choose without
further information.

### Q1 — Which descriptor magic should KR232 use?

- [ ] **A. `0x48453233` ("32EH")** — a KR232-specific constant, distinct from
  KR32's `0x4845524B` ("KREH").
- [ ] **B. Reuse KR32's `0x4845524B`** — one magic for the family, even though
  the record shapes differ (`frame_size` is present on KR32 and absent here).
- [ ] **C. Something else** — name the value.
- [ ] **D. I don't know yet — leave the question open.**

**Recommendation: A.** The record shapes differ, and a distinct magic makes a
KR32 table accidentally linked into a KR232 image fail the lookup instead of
being walked with a size field that this target does not have.

### Q2 — Which registers enter a KR232 landing pad?

- [ ] **A. R2 = exception object, R3 = typeinfo** — the first two argument
  registers, since R0/R1 are the constants.
- [ ] **B. R2 = exception object only** — the pad reads the typeinfo from the
  exception header's first word (KR232's header already stores it there).
- [ ] **C. Another register choice** — name the pair or the convention.
- [ ] **D. I don't know yet — leave the question open.**

**Recommendation: A.** It mirrors KR32's two-register entry (there R0/R1) and
saves the pad a memory load; the header form in B is a viable fallback if the
register allocator turns out to want R3 for something at the pad entry.

### Q3 — Should the KR232 descriptor carry `frame_size`?

- [ ] **A. Omit it** — the fixed chain (`[FP]` saved FP, `[FP+4]` return
  address) is enough to step a frame.
- [ ] **B. Include it** — same record shape as KR32/KR216, one unwinder shape
  across targets.
- [ ] **C. Include a reserved word** — keep the field for a future frame
  scheme, permanently zero today.
- [ ] **D. I don't know yet — leave the question open.**

**Recommendation: A.** A field that is written and never read is a contract
that will be misread later; if a future frame scheme needs it, that is a new
record version with an ADR revision, not an unused word now.

### Q4 — What status should an uncaught exception exit with?

- [ ] **A. 134** — KR32's value, so a family test can assert the same number.
- [ ] **B. 1** — a generic "the program failed".
- [ ] **C. A different value** — name it.
- [ ] **D. I don't know yet — leave the question open.**

**Recommendation: A.** Parity with KR32 is the stated goal of this ADR, and it
makes a shared fixture assert one number across both targets.

### Q5 — How should the sibling `kr232-plan.md` C++ scope change?

- [ ] **A. The plan owner revises the C++ scope in the same round** and the ADR
  is accepted alongside it, so the two documents agree before code lands.
- [ ] **B. Accept the ADR now and leave the plan unchanged**, recording that the
  plan's C++ scope is behind the compiler.
- [ ] **C. Defer the plan revision** to the round that ships the implementation.
- [ ] **D. I don't know yet — leave the question open.**

**Recommendation: A.** `kr232-plan.md` is approval-gated and currently scopes
C++ to virtual dispatch only; shipping exceptions while its plan says otherwise
creates the contradiction the repositories' process exists to prevent.

### Responses

| Question | Answer | Notes |
|---|---|---|
| Q1 — descriptor magic | **A — `0x48453233` ("32EH")** | Accepted 2026-11-28 |
| Q2 — landing-pad registers | **A — R2 exception, R3 typeinfo** | Accepted 2026-11-28 |
| Q3 — `frame_size` | **A — omit it** | Accepted 2026-11-28; the fixed chain is the contract, and the pad prologue restores SP from compile-time code, not from the table |
| Q4 — uncaught status | **A — 134** | Accepted 2026-11-28 |
| Q5 — `kr232-plan.md` scope | **A — the plan owner revises the C++ scope in the same round** | Accepted 2026-11-28; revision 0.19 (2.9 and M6/§15) was approved the same day |

All questions are answered, so no clause is blocked by an open design question.
The ADR is **accepted** by the owner on 2026-11-28, and D-054 is recorded in
Appendix A. The sibling `kr232-plan.md` C++ scope revision (Q5-A) is approved as
revision 0.19 (2.9 and M6/§15, accepted 2026-11-28), so the ADR has its plan home
and implementation is unblocked.
If any answer changes later, the body and the table are updated together and the
status reopens.

## Review Report from kr232

Reviewed 2026-11-28 by the `kr232` repository, against the tree as it stands now
(`krcompiler` at `8591396`, `kr232` at `f4a0663`). Documents only: nothing was
implemented, and no test, source or build file was changed. This ADR is an
uncommitted draft, so the line numbers cited below are the ones it had when it was
read and will move with any edit to the body above.

### Findings

| # | Finding | Evidence (file / section / line, quoted) | Label | Action in this revision |
|---|---|---|---|---|
| 1 | Removing the `_Unwind_Resume` stub breaks programs that never throw, because `libc_full` references the symbol unconditionally and every consumer links it as one object -- so the compatibility claim and the `-fno-exceptions` test cannot hold as written | this ADR line 144: "The terminating `_Unwind_Resume` stub in `fileio_full.s` is removed so that a program which links `eh.s` gets the unwinder, and a program that throws without `eh.s` fails at link time on `__cxa_throw`"; `targets/kr232/runtime/libc_full.c:864` "`void _Unwind_Resume(void *exception);`" and `:899` "`_Unwind_Resume(__krc_current_exception + 16);`"; `kr232/examples/stng/build.cmake:52` "`set(runtime_units crt0 syscall fileio_full libc_full cons display display_call)`" -- no `eh.s`; this ADR line 215 rejecting the alternative: "an image that never throws should not link an unwinder" | BLOCKS | Runtime section rewritten: `fileio_full` keeps `_Unwind_Resume` and `__krc_current_exception` as weak stubs, `eh.s` defines them strongly and adds `__cxa_throw`; the compatibility and `-fno-exceptions` claims are corrected. |
| 2 | The ADR has no plan slot: `kr232-plan.md` never uses the word "exception", its decisions stop at 2.8 (virtual dispatch only), and every milestone through M5 is recorded complete, so Q5-A needs a new decision row **and** a milestone or post-M5 scope entry with an exit gate, not a sentence edit | `kr232-plan.md:62` "2.8 \| C++ polymorphism and RTTI \| Virtual dispatch in; `has_rtti` false ..."; `kr232-plan.md:78-83` milestone table ending "M5 \| Kernel and user mode"; `kr232/AGENTS.md` summary "All six milestones, M0-M5, are complete" | BLOCKS | New "Plan home" requirement: `kr232-plan.md` §2 decision **2.9** plus **M6** with a §15 section and exit gate; Q5-A restated as a requirement, not a sentence edit. |
| 3 | Two recorded capability statements say `has_eh` false and must flip in the same change as the code | `kr232-plan.md:139` "`has_threads`/`has_tls`/`has_eh`/`has_rtti` false, `has_cpp` true"; `kr232-impl.md:226` the same list behind a completed checkbox | FIX-BEFORE | Added to the documentation list: both `has_eh` statements are flipped in the same change that enables the code. |
| 4 | The unwinder contract starts the walk "with the throwing function's frame (R8)" without saying where R8 comes from; on KR232 the frame pointer is R13, and KR32's equivalent loads it explicitly | this ADR line 130: "starts the walk with the throwing function's frame (R8)"; `docs/abi-kr232.md:60` "`R13` \| frame pointer (`FP`)"; `targets/kr32/runtime/eh.s:30` "`MOV R8, R7 ; and its frame`" | ERRATA | Walk contract corrected: R8 is loaded from R13; R8/R9 are the unwinder state, not ABI registers. |
| 5 | The link-failure sentence names the wrong symbol, and the consumers that must gain `eh.s` are not listed | this ADR line 146: "fails at link time on `__cxa_throw`" (with `libc_full` linked the unresolved name is `_Unwind_Resume`); `krdbg/scripts/build-startrekng-kr232.ps1:98` compiles `libc_full.c`; `krcompiler/cmake/BuildAndRunStartrekng.cmake:74` does the same | ERRATA | Link-failure text corrected to `__cxa_throw`, with the three `libc_full` consumers named as unchanged because the weak stub satisfies them. |

### Verdict

**Is ADR 0065 implementable as written?** -- Not as written; two blockers, both
decisions rather than discoveries. The design itself is sound and closely follows
KR32: the descriptor, the R2/R3 landing-pad entry forced by the constant registers,
and the fixed `[FP]`/`[FP+4]` chain confirmed by `docs/abi-kr232.md:85`. What does
not hold is the stub removal, which assumes `libc_full` does not already depend on
the unwinder, and the absence of a plan home for the work.

**What does it require of `kr232-plan.md`?** -- A new §2 decision row for C++
exceptions (extending 2.8), a milestone or explicit post-M5 scope entry carrying
the backend, runtime, assembler-section and test work with an exit gate, and the two
`has_eh` statements flipped in the same commit as the code. The ADR's own list of
document updates (`abi-kr232.md`, `krc-user-manual.md:134`, `plan.md` §6.3,
Appendix A D-054) is otherwise accurate: §6.3 exists at `plan.md:461` and its matrix
has only KR32 and KR16 columns, and D-054 is free, the log ending at D-053.

### Checks run

- Cited section numbers all exist: **yes** -- `plan.md` §6.3 at line 461, Appendix A
  at 1485, `kr232-plan.md` §2.8 at 62; the five referenced ADRs 0026, 0027, 0038,
  0055 and 0057 all exist.
- Every stated count matches its own list: **yes** -- "five questions" against the
  Q1-Q5 table with five answered rows.
- Every acceptance criterion has evidence available at its milestone: **no** -- see
  finding 2; the test list at lines 165-178 presupposes a milestone to attach to.
- Claims of conformance to an external standard checked against it: **n/a** -- this
  is an internal ABI decision, not a standard.

### Remaining work

- Owner: approve the ADR and the plan revision together, per Q5-A.
- Decide the stub question: move `__cxa_rethrow` into `eh.s`, keep a permanent trap
  stub for non-throwing programs, or add `eh.s` to `examples/stng`, the krdbg
  Startrek build scripts and the three `krcompiler` link rows.
- Add the §2 decision row and the milestone or scope entry, then flip the two
  `has_eh` statements in the implementing change.
- Correct the R8/R13 sentence (finding 4) and the link-failure symbol (finding 5).
- Outside this ADR, found while checking it: `plan.md` Appendix A **D-052** states
  "A build with no `-O` flag is `-O1`" (`plan.md:1602`), while the compiler's
  default is `-O0`, measured against the installed binary. Reported only; not fixed.

### Scope reviewed

- Reviewed: this ADR in full (all 305 lines); `kr232-plan.md` §2, §5 and §8 and
  every occurrence of "exception" in it; `kr232-impl.md:226` and its other exception
  mentions; `docs/abi-kr232.md` §2 register and frame lines;
  `targets/kr32/runtime/eh.s` header and walk; `targets/kr232/runtime/fileio_full.s`
  and `libc_full.c`; `src/asm/kr232_object.cpp` section handling;
  `kr232/examples/stng/build.cmake`; `docs/krc-user-manual.md:134`; `plan.md` §6.3
  and Appendix A.
- Not reviewed: ADRs 0026, 0027, 0038, 0055 and 0057 in full; `kr232-isa.md` §11
  trap rules; the KR232 backend beyond an opcode-coverage check; the KR232
  assembler's section parsing in depth.

### Response from krcompiler (2026-11-28)

Both blockers were design gaps in the draft, not discoveries against it; the
design is corrected above rather than argued with.

- **Finding 1 (BLOCKS) — the stub.** The design no longer removes
  `_Unwind_Resume`. `fileio_full.s` keeps it and `__krc_current_exception` as
  **weak** definitions, `eh.s` defines both **strongly**, and the linker's
  existing strong-over-weak rule picks the unwinder when it is linked. The
  compatibility paragraph and the `-fno-exceptions` row now say what actually
  happens: a non-throwing program links `libc_full` alone and carries no
  unwinder; a throwing program without `eh.s` fails on `__cxa_throw`.
- **Finding 2 (BLOCKS) — the plan slot.** Q5-A is now a requirement in the
  documentation list: a new `kr232-plan.md` §2 decision **2.9** and **M6** with
  its own §15 section and exit gate, approved in the same round. A sentence edit
  is explicitly not enough.
- **Finding 3 (FIX-BEFORE) — the capability statements.** Both `has_eh` false
  statements (`kr232-plan.md` §7's M2 `TargetProfile` bullet,
  `kr232-impl.md`'s M2 checkbox list) are named as part of the implementing
  change.
- **Finding 4 (ERRATA) — R8/R13.** The walk contract now says R8 is loaded from
  R13 and that R8/R9 are the unwinder's state, not ABI inputs or outputs.
- **Finding 5 (ERRATA) — the link failure and the consumers.** The text now
  names `__cxa_throw` and lists `stng`, the krdbg Startrek build and the
  compiler's startrekng rows as consumers that need no `eh.s` because the weak
  stub satisfies their references.

The line numbers in the review refer to the 305-line draft it read; the body has
grown since, so cite sections rather than lines when re-checking.

**Outside note — D-052.** The current tree's no-`-O` default is `-O1`:
`--dump-stats` with no flag matches `-O1` exactly (25 instructions / 6 blocks /
64 values for the probe, against 26/6/112 for `-O0`), and
`krc_optimization_levels` asserts it. The reviewer is right that the `-O0`
reading did not come from an installed 0.2.0: it came from a local binary copied
from a build whose default had been reverted to 0 earlier in that session, so it
measured that tree, not this one. D-052 therefore holds and no plan change is
made here. Separately, the reviewer notes that the CLI now accepts `-O2` and
`-Os` while D-052 still describes the two-level world; that is outside this ADR
and is recorded as reported only.

The ADR is accepted (2026-11-28). Plan revision 0.19 (2.9 and M6/§15) was approved the same day, so Q5-A is closed and implementation can begin. No code has been written.

## Second Review Report from kr232

Reviewed 2026-11-28 by the `kr232` repository, on the revision that answered the
first five findings. Documents only: nothing was implemented, and no source,
test or build file was changed. The line numbers below are this revision's; the
ADR is an uncommitted draft, so they move with any further edit.

### Findings

| # | Finding | Evidence (file / section / line, quoted) | Label | Action in this revision |
|---|---|---|---|---|
| 1 | The landing-pad entry omits the stack pointer. Dropping `frame_size` is justified for *stepping* a frame, not for *landing* in one: `ENTER` leaves `SP = FP - 4 x popcount(mask) - frame`, nothing in this contract restores it, and no `SETSP` exists on KR232 -- so the first handler that calls anything builds its frame over the frames being unwound | ADR §Runtime line 139: "(`header + 16`) and R3 to the header's typeinfo, and jump to the landing pad" -- no SP step; ADR §Section and descriptor line 97: "The descriptor has **no `frame_size` field**, unlike KR32's and KR216's"; ADR line 342: "Q3 -- `frame_size` \| **A -- omit it** \| Accepted 2026-11-28; the fixed chain is the contract"; `kr232-isa.md` §10.7 line 745: "`SP -= frame`  ; locals and outgoing arguments" and line 748: "`SP = FP - 4 * popcount(mask)`" (only `LEAVE` recomputes it); KR32's unwinder does it explicitly -- `targets/kr32/runtime/eh.s:59` "`; Enter the pad in the frame that owns it: R7 names that frame and SP`", `:61` "`MOV R7, R8`", `:62` "`SETSP R7`", with `:48` "`LEA R4, [__krc_eh_frame_size]`" supplying the offset | BLOCKS | `frame_size` stays out (§Section); §Backend requires the pad prologue to restore `SP = FP − (frame_size + 4 × popcount(mask))` before any call, §Runtime says the pad is entered with SP restored, and §Tests adds the handler-that-calls row. |
| 2 | The weak-stub split is tested only negatively. Nothing in the test list proves the load-bearing half: that a program linking **both** `fileio_full` and `eh.s` gets the strong unwinder rather than the trap stub | ADR §Tests line 208: "A program that throws but is linked without `eh.s` fails at link with `undefined symbol '__cxa_throw'` -- the negative case of the weak-stub split"; the positive half appears only as design text, ADR line 160: "a program that links `eh.s` gets the real unwinder, which overrides the weak definition" | FIX-BEFORE | §Tests adds the positive weak-override row: both `fileio_full` and `eh.s` linked, throw caught with a distinct status; the weak trap stub would exit 1. |
| 3 | The D-052 note misattributes the measurement it rebuts. Its conclusion is right -- the tree carries `-O1` and no plan change is needed -- but the `-O0` reading did not come from an older 0.2.0 install: it was taken against `~/.local/bin/krc.exe` freshly copied from a build whose default had been reverted to `0` earlier in that session | ADR §Response line 459: "the `-O0` measurement is consistent with an older installed 0.2.0 binary"; against `include/krc/toolchain.h` "`// 0 = -O0, 1 = -O1 (the default), 2 = -O2, 3 = -Os.`" and "`int optimize = 1;`", with `src/tools/krc/main.cpp:554` "`optimization = 0;`" reached only by an explicit `-O0` | ERRATA | §Response corrected: the `-O0` reading came from a local binary copied from a build whose default had been reverted to 0, not an installed 0.2.0; the no-flag == `-O1` evidence stands. |

### Verdict

**Are the responses to the first five findings correct?** -- Yes, all five, and
the mechanisms were checked rather than accepted: `.weak` is a real directive
that implies global (`kr232_assembler.cpp:189-193`), the object writer carries
`KroSymbolBinding::Weak` (`kr232_object.cpp:48-52`), and the linker prefers a
strong definition over a weak one (`linker.cpp:523-535`). The rewritten
§Runtime, §Packaging and §Tests say what actually happens, and the plan-home and
`has_eh` requirements are stated as requirements rather than wishes.

**Is the revision approvable as it stands?** -- Not yet: one new blocker, found
by reading the pad-entry contract against what `ENTER` actually does. The remedy
is a sentence, not a redesign -- either the backend emits the SP reload at pad
entry (it knows `frame` and the mask popcount, so `ld rX,#-(4*popcount+frame)`
then `add r15, r13, rX`), or Q3 regains a `frame_size` or pad-SP field and the
unwinder restores SP before the jump, as KR32's `SETSP R7` does. As written, the
first handler to call `__cxa_begin_catch`, a destructor or user code corrupts
memory silently rather than failing visibly.

### Checks run

- Cited section numbers all exist: **yes** -- `kr232-isa.md` §10.7 and §8.7;
  `docs/abi-kr232.md` Calling convention; the ADR's own §Runtime, §Tests and
  §Response, all re-read at the cited lines.
- Every stated count matches its own list: **yes** -- five findings keep five
  labels, and the Responses table still has five rows.
- Every acceptance criterion has evidence available at its milestone:
  **partially** -- see finding 2.
- Claims of conformance to an external standard checked against it: **n/a** --
  internal ABI decision.
- Weak-symbol mechanism verified in code rather than assumed: **yes** --
  assembler directive, object binding and linker resolution, as quoted above.
- The first review's text preserved: **yes** -- the table gained an "Action in
  this revision" column and the findings' wording and header note are intact.

### Remaining work

- Owner: choose finding 1's remedy -- backend-emitted SP restore, or a
  descriptor field -- then approve this ADR and the `kr232-plan.md` 2.9 and
  post-M5 entry together.
- Add the positive weak-override row to §Tests.
- Correct or drop the D-052 explanation so the ADR does not carry a wrong
  account of the measurement.
- Report only, outside this ADR: the CLI now accepts `-O2` and `-Os` and
  `src/toolchain/toolchain.cpp:158-165` maps them to `OptimizationLevel::O2`
  and `Os`, while D-052 still describes a two-level world. Whether the KR232
  backend handles those levels is unverified here.

### Scope reviewed

- Reviewed: the full revised ADR (464 lines, read in three passes and diffed
  against the 305-line draft the first review read); `src/asm/kr232_assembler.cpp`
  `.weak` handling; `src/asm/kr232_object.cpp` symbol binding;
  `src/linker/linker.cpp` weak and strong resolution;
  `targets/kr32/runtime/eh.s` walk and pad entry; `kr232-isa.md` §10.7 and §8.7;
  `docs/abi-kr232.md` calling convention and frame layout;
  `include/krc/toolchain.h`, `src/tools/krc/main.cpp` and
  `src/toolchain/toolchain.cpp` for the D-052 claim.
- Not reviewed: the KR232 backend's landing-pad lowering (not written); the
  exceptions section of `docs/abi-kr232.md` (not written); ADRs 0026, 0027, 0038
  and 0055 in full; the Linux and ARM64 rows.

### Response to the second review (2026-11-28)

- **Finding 1 (BLOCKS) — SP at pad entry.** Accepted, and fixed in the contract
  without giving the descriptor a field. `frame_size` stays out, but only
  because the pad's own prologue now restores
  `SP = FP − (frame_size + 4 × popcount(mask))` before any instruction that can
  call; §Backend requires it, §Runtime says the pad is entered with SP already
  restored, §Section records why the value is emitted code rather than a table
  word, and §Tests gains a handler-that-calls row. The descriptor alternative is
  recorded as rejected. If the backend turned out not to know the frame or the
  mask at pad-emission time the fallback is the table field, but its layout
  already computes both.
- **Finding 2 (FIX-BEFORE) — the positive weak-override test.** Added: a
  program links both `fileio_full` and `eh.s`, throws, and must reach its
  handler with a distinct status. The weak trap stub exits 1, so the row fails
  if strong-over-weak does not happen.
- **Finding 3 (ERRATA) — the D-052 account.** Corrected. The `-O0` reading came
  from a local binary copied from a build whose default had been reverted to 0
  earlier in that session, not from an installed 0.2.0. The current tree's
  no-flag `--dump-stats` equals `-O1`, so D-052 stands and no plan change is
  made here.
- **Outside note — `-O2`/`-Os`.** Recorded as reported only. D-052's two-level
  description and the CLI's four levels are outside this ADR; nothing here
  depends on which levels the KR232 backend supports.

The ADR is accepted (2026-11-28). Plan revision 0.19 (2.9 and M6/§15) was approved the same day, so Q5-A is closed and implementation can begin. No code has been written.

### Response to the kr232 plan proposal (2026-11-29)

The kr232 repository's revision 0.19 adopts the plan home this ADR required, and
its shape is now the ADR's wording:

- **M6, not "post-M5".** Accepted. The plan's only schema for scope-with-a-gate
  is a milestone row plus a section, and M6 depends on M3's backend and runtime,
  not on M5's kernel. The ADR's "post-M5 scope entry" language is replaced with
  **M6 (§15)**, and it notes that §15 sits after §14 so the §11–§14 citations do
  not move.
- **The `has_eh` location was wrong in this ADR.** Accepted: the statement is
  §7's M2 `TargetProfile` bullet, with `kr232-impl.md`'s M2 checkbox list as its
  counterpart, not §2. The documentation requirement is corrected.
- **The frame_size double-take is removed.** The descriptor omits the field; the
  backend still computes the frame size and `ENTER`'s mask to emit the pad
  prologue. One is table data, the other is emitted code; the §Section text now
  says that explicitly.
- **2.9 and §15 are approved.** Plan revision 0.19 was accepted on 2026-11-28
  and the plan's Status row now says Approved 0.19. Q5-A is closed; the next step
  is implementation, not another review.

No source, test or build file changed for any of this.

## Implementation errata and follow-ups (2026-11-29)

Findings from implementing, testing and then extending the decision. None changes
the design; the first corrects an early claim, the others are defects the work
exposed and fixed, except where noted.

1. **Catch by value was excluded, then implemented.** The first round found that
   every target rejected `catch (T e)` with `catch requires a reference to a
   class type`, KR32 included, so ADR 0026's copy-into-parameter rule had never
   been implemented. The owner first approved a reference-only correction (kr232
   plan 0.20), then directed the feature itself; the capability paragraph and
   tests above were restored, the kr232 plan records 0.21, and the lowering now
   copies with a declared copy constructor or the implicit field-wise copy,
   installs the handler's static vtable for slicing, destroys the parameter on
   normal exit and during propagation, and accepts the unnamed `catch (T)` form.
   A follow-up batch closed both conformance edges. A shared
   `CIRGen::emit_copy_construct` now recurses through the handler type and
   ordinary implicit copies (`T b = a;`), so a nested member's or base's
   user-declared copy constructor runs; trivial records still copy field/word
   wise. A copy constructor that throws while the handler parameter is being
   initialised now enters a `catch.copy.pad` that ends the old catch
   (`__cxa_begin_catch`/`__cxa_end_catch`) and calls `__krc_eh_terminate`, which
   exits 134 on KR32, KR216 and KR232, instead of letting the new exception
   reach an outer handler. Remaining limits: by-value aggregate *argument*
   copies still use the raw ABI copy at the call site, so nested user copy
   constructors do not run for `f(x)` when `f` takes the record by value (changing
   both ends would run a constructor twice or change the calling contract);
   `noexcept` is not modelled generally — [ADR 0068](0068-implicit-noexcept.md)
   now models the implicit destructor and copy/move-constructor rule and its
   terminate, and nothing else — and a destructor that throws during unwinding
   no longer unwinds: ADR 0068 terminates it.

2. **Cross-TU catch needed a linker fix.** The gate's cross-translation-unit row
   first exited 134: each TU emitted its own weak `_ZTICrossError`, and the
   linker's resolver bound a relocation to the referencing object's own copy
   instead of the canonical weak definition, so `__krc_eh_matches` compared two
   pointers that should have been one. The resolver now sends Global/Weak
   symbols through the canonical definition table and keeps object-local
   resolution for Local symbols; duplicate strong symbols still fail. The row
   passes, and a linker unit test pins the weak rule. This was a pre-existing
   defect (KR32 had it too), not a KR232 exception-design problem.

3. **The no-function hang was a pass-chain out-of-bounds, now fixed.**
   `krc -c --target kr232` on a translation unit with no function (even an empty
   file) never exited. The front end, IRGen and the assembler were fine: the
   KR232 post-emission text passes assumed a non-empty control-flow graph, and
   `reuse_frame_addresses_across_blocks` (and the next pass) indexed
   `entries[0]` on zero blocks. In the debug build that raised an MSVC debug-STL
   assertion dialog owned by `krc.exe`, so the process blocked on the modal; a
   release build would have written out of bounds. Both passes now return the
   text unchanged when the flow has no blocks, and 16 rows (empty and global-only
   sources, asm and object, all four targets) pin it.

4. **The exception object's destructor was never called, now fixed.**
   `__cxa_end_catch` freed the exception header without invoking the destructor
   the unwinder stores at `header + 4`, so a caught exception object leaked its
   destructor. It now calls the destructor with `header + 16` before releasing
   the header. The same defect existed in KR32's `libc.c` and was fixed there
   too; KR216 already did it. `exceptions.cpp` now asserts exactly two destructor
   calls (the unwound local and the exception object) with distinct addresses,
   and the KR232 `throwtest` reproduction prints the final `D:Boom` at a heap
   address. Every handler-exit path now reaches the call: a new `catch.exit`
   landing pad compares the exception currently unwinding with the one the
   handler caught. A `throw;` rethrow is the same object, so the pad resumes
   without ending the catch; a handler that throws a *different* exception runs
   its locals' cleanups and then `__cxa_begin_catch(saved)`,
   `__cxa_end_catch()` (destroying the old object), `__cxa_begin_catch(new)`
   before resuming — the begin/end/begin sequence is required because
   `__cxa_throw` has already published the new exception. A `return` from a
   handler interleaves its cleanups with `__cxa_end_catch` at each active
   handler mark, innermost first. `exception_cleanup.cpp` and
   `kr232_catch_forms.cpp` pin all four paths (normal, new throw, rethrow,
   return) with destructor-order digits. A `goto` out of a handler now runs the
   handler's cleanups and ends its catch through the same exit machinery a
   `return` uses (ADR 0027 errata), and a throwing copy constructor at handler
   entry still leaves the old catch to its `catch.copy.pad`.

5. **A cleanup-chain liveness defect was exposed and fixed.** When a handler
   body owned a destructible object and left by throw or rethrow, the enclosing
   cleanup pad had no direct invoke edge and was emitted as `unreachable`, so its
   destructors were skipped and the resume branched into a trap. `emit_cleanup_pads`
   now closes the live set over `pad.enclosing` before deciding which pads are
   dead; `exception_cleanup.cpp` pins the chain.

6. **The KR232 text passes emitted phantom trailing lines, now fixed.** Six
   split loops used `start <= text.size()`, so each pass re-added an empty final
   line and `-O1` assembly ended with seven newlines instead of one. They now use
   `start < text.size()`; `.text` and `.data` payloads are byte-identical before
   and after, while the assembly-text hash that names internal `.L<hex>_` debug
   labels shifts, so `.debug_info`, the build ID and the CRC change at `-O1` and
   above (`-O0` is unchanged). A row asserts exactly one trailing newline and
   that all four levels agree.

7. **A cleanup-pad base defect outside handlers was reported, then fixed.** The
   handler-exit work found a pre-existing ADR 0027 defect: `note_scope_cleanup`
   started a pad's snapshot at zero when its enclosing pad was a catch pad, and a
   try body's pad was not itself in `cleanup_pads_`. An object declared outside a
   `try` could therefore be destroyed before the handler ran and again at scope
   exit, and a by-value catch parameter could be destroyed by a nested try body's
   pad while the handler was still using it. It reproduced on the pre-M6
   compiler. The fix belongs to the ADR 0027 cleanup chain and is recorded in
   that ADR's errata: the try body's cleanup mark is recorded as coverage for its
   catch pad, so a body pad starts where the enclosing chain ends. Executed
   fixture `exception_cleanup_base.cpp` covers both reproducers.

8. **The by-value aggregate argument limit is closed by ADR 0066.** Item 1's
   remaining edge — a by-value aggregate *argument* copying with the raw ABI copy
   so a nested user copy constructor never ran for `f(x)` — is superseded:
   [ADR 0066](0066-by-value-aggregate-argument-ownership.md) makes the caller
   copy-construct the parameter object exactly once, gives that object to the
   callee, and has the callee destroy it on every exit. The handler-parameter
   copy described above is unchanged and keeps its `catch.copy.pad`.
