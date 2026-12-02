# 0027 — Destructor cleanup on propagation

- Status: accepted
- Date: 2026-11-13
- Decision: adds cleanup landing pads and chained resumption, removing the
  diagnostic ADR 0026 used to reject the unsupported case
- Supersedes: ADR 0026's "destructor cleanup is not implemented" consequence

## Context

ADR 0026 implements exceptions but deliberately refuses a `try` or `throw`
while an automatic object whose destructor must run is live: the descriptor had
one landing pad per call site and no way to run the destructors between the
throw and the handler, so skipping them silently would have miscompiled valid
C++. This change supplies that mechanism.

The constraints from ADR 0026 still hold. A landing pad is entered by the
unwinder with the exception object in `R0` and its typeinfo in `R1`; the pad's
block starts with `landingpad`; and `_Unwind_Resume` re-enters the walk using
the return address at the resume call site.

## Decision

- Every lexical scope that owns a destructible automatic object gets a
  **cleanup landing pad**, created on the scope's first such declaration. Calls
  emitted after that point in the scope are invokes to it; calls before it stay
  protected by the enclosing pad, which is correct because no object of the
  scope is live yet.
- The pad runs the scope's destructors in reverse construction order, then
  continues unwinding into the enclosing pad. When the enclosing pad is a catch
  pad (the `try` body's pad chains to its handler), resuming lands in the
  handler. When there is no enclosing pad, the chain ends at a `resume`, which
  leaves the frame.
- Chaining uses the same descriptor mechanism as everything else: the resume
  call site inside a cleanup pad is itself an invoke whose region names the
  enclosing pad, so the unwinder's next lookup lands there. No new opcode, no
  personality routine, and no change to the descriptor format.
- The `try` body is an ordinary scope: its pad chains to the handler pad, so
  objects declared directly in the try block are destroyed before the handler
  runs, and nested scopes chain through their own pads.
- Destructor calls on the normal exit path are protected by the *enclosing*
  pad, never by the scope's own pad: an exception thrown by a destructor during
  normal exit must not re-enter that scope's cleanup.
- IRGen tracks the scope pads in `scope_pads_`, a stack parallel to lexical
  scopes with the scope's cleanup mark and its enclosing pad. `emit_resume`
  chooses between chaining (an `_Unwind_Resume` invoke) and the IR `resume` op
  at the end of the chain.
- A pad belongs to one function. Synthetic constructors, destructors, and
  global init functions are generated while another function's scope state is
  live, so a pad whose parent block is a different function is ignored; without
  that check a generated constructor branched to a block of the caller's
  function and failed the verifier.

## Pads are per construction point

A pad protects exactly the objects built before the point that can unwind, not
the whole scope: it is created when a construction needs protection and its
snapshot is the cleanups active at that moment. A single pad per scope cannot
work, because it would be filled with locals declared after the invoke that
targets it — the IR verifier rejects the use of an alloca from a block the pad
does not dominate, and destroying them would be wrong anyway. Pads are emitted
once the function's blocks exist, and one that no terminator unwinds into is
terminated as unreachable: it has no predecessors, so nothing dominates it and
its destructors would reference the entry block.

`destructor_scopes.cpp` holds three objects in one scope, nested scopes, an
early return, and a loop whose body is left by `continue`. A `return`, `break`,
or `continue` emits the cleanups of the scopes it exits **without consuming
them**; the fall-through path still reaches the scope's exit and runs its own.

## Consequences

- `try`/`throw` runs live destructors during unwinding: reverse order, nested
  scopes, guards constructed after the throw are not destroyed, and the same
  holds when the throw crosses a function boundary. `krc_run_exception_cleanup`
  requires exit 42 and records the order by folding the guard's index into a
  counter, so a wrong order fails rather than passing.
- The `exception cleanup of automatic objects is not implemented yet` diagnostic
  and its test are gone.
- A throw that leaves a function now runs that function's destructors, but only
  through pads that exist: a function with no destructible locals and no `try`
  still has no regions, and skipping it is correct because it has nothing to
  clean.
- A destructor that itself throws is not terminated as the standard requires;
  the call is protected by the enclosing pad and unwinds there. This is a
  documented deviation rather than a silent one. Superseded by
  [ADR 0068](0068-implicit-noexcept.md): the call now unwinds into a
  `noexcept.pad` that terminates with exit 134.
- The descriptor format is unchanged, so ADR 0026's encoding stays frozen.

## Alternatives considered

- A personality routine that decides between cleanup and catch: deferred. The
  pad-side chain needs no selector and keeps the runtime smaller; a personality
  becomes worthwhile when call-site tables and filters grow.
- Run *all* of a function's cleanups at its single pad and mark them done with
  completion flags: rejected because objects alive at one call site are not
  alive at another, and flags add state for every object.
- Emit the destructor calls inline before every `throw` statement: rejected
  because it misses exceptions raised by calls, which is the common case.

## Errata (2026-11-29)

The handler-exit work for ADR 0065 found a pre-existing base defect in this
chain: `note_scope_cleanup` started a pad's snapshot at zero whenever its
enclosing pad was in neither `cleanup_pads_` nor `catch_exit_pads_`. A `try`
body's pad chains to its catch pad, and the catch pad is in neither list, so a
body pad repeated the destructors of the enclosing chain. An object declared
outside a `try` was destroyed before the handler ran and again at scope exit,
and a by-value catch parameter was destroyed by a nested try body's pad while
the handler was still using it. It reproduces on the pre-fix compiler.

Fixed by recording, for each catch pad, the cleanup mark at which its `try` was
entered (`catch_pad_coverages_`), the same coverage mechanism
`CatchExitPad::covered` uses for a handler's exit pad. A body pad now starts its
snapshot at that mark and destroys only what the body constructed, and a call
that unwinds with no body object of its own targets the catch pad directly
instead of an empty pad in between. Executed fixture `exception_cleanup_base.cpp`
returns 42 on KR32 and KR232 only when the handler observes its enclosing object
alive and a by-value handler parameter survives a nested try; `test_irgen.cpp`
pins that neither the enclosing object nor the handler's copy appears in a body
pad's cleanups.

The same exit machinery now serves `goto`, which previously rejected any jump
across a live cleanup scope ("goto across an active object scope is not
supported"). A `goto` that leaves a scope destroys the objects it leaves and
ends the catch handlers it leaves, in the same reverse order and interleaving a
`return` uses (`emit_exit_cleanups`): a jump to a backward label knows the
label's cleanup mark, and a forward jump branches through a block filled in when
the label is emitted, because the target's state is only known then. An object
still in scope at the backward target is not destroyed, and jumping to a label
before a declaration destroys that object before re-entry — the behaviour
GCC and Clang emit. `goto_cleanup.cpp` returns 42 on KR32 and KR232 only when a
block's destructor, a handler's destructor plus `__cxa_end_catch`, the live
object across a backward jump, and the destroyed-and-reconstructed object all
behave; `test_irgen.cpp` pins the destructor and end-catch on the label's
incoming path and that a backward jump destroys nothing.

Lowering a forward jump filled in at the label exposed a verifier limitation: a
pre-created block that no path reaches (a `catch.end` whose try body always
throws) still branches forward, and treating that block as a real predecessor
made the label lose the entry block's dominance and reject a use it dominates.
Dominance now ignores predecessors that are not reachable from the entry
(`src/ir/ir.cpp`); an unreachable path cannot execute, so it cannot constrain a
reachable block.
