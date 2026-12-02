# 0066 — By-value aggregate arguments: one copy construction, callee-owned parameter

- Status: accepted, owner decision 2026-11-29
- Date: 2026-11-29
- Decision: a by-value record parameter is copy-constructed exactly once, by the
  caller, into the parameter object the hidden pointer names; the callee owns that
  object for its whole body and destroys it on every exit. A record that is
  non-trivial for the purposes of a call is memory class on every target whatever
  its size.
- Scope: `src/irgen/`, `docs/abi.md`, the three target ABI appendices, tests.
  Changes the ownership and construction half of the calling convention; the wire
  shape is still one hidden pointer. No IR format, object, symbol, target
  descriptor or linker change.
- Supersedes: the "Not fixed here" paragraph of
  [ADR 0046](0046-object-layout-and-aggregate-rules.md), which recorded that a
  memory-class argument's copy was one whole-record load and store.

## Context

`docs/abi.md` describes a memory-class aggregate argument as a hidden pointer to a
caller-owned copy that the callee copies into its own frame slot. Measured on the
compiler before this decision, in the IR dumped for

```cpp
struct Inner { Inner(); Inner(const Inner&); ~Inner(); int v; };
struct Big { Inner inner; int a, b, c; };
int take(Big o);
int main() { Big x; return take(x); }
```

the caller built `%argument.copy` with `copy_record_fields` — a field-by-field raw
copy that runs no constructor — and the callee's entry block ran `emit_copy` — a
second raw copy into `%o.addr`. The result was three defects visible to any C++
program:

- `Inner`'s copy constructor never ran for the call, so nested member copy
  construction and any side effect it has were missing.
- Two objects existed (`argument.copy` and `%o.addr`) and neither was destroyed, so
  the destructor count for a by-value parameter was zero instead of one.
- A record small enough for the register class on KR32 bypassed the question
  entirely: `struct S { int v; S(const S&); ~S(); }` travelled as one word, so
  neither its copy constructor nor its destructor could run.

[ADR 0065](0065-kr232-exceptions.md)'s errata item 1 records this as the remaining
gap after catch copies and `T b = a;` were taught to copy-construct. Its note that
"changing both ends would run a constructor twice or change the calling contract"
is the decision this ADR makes: the calling contract changes at the ownership
boundary, not in the argument's wire representation.

## Decision

### Which records are passed by hidden pointer

A record is **non-trivial for the purposes of a call** when a user-declared copy or
move constructor has to run, or a destructor has to run, for the parameter object.
The question is asked recursively: a base subobject or a member subobject with its
own user copy constructor makes the implicit copy non-trivial, because
`CIRGen::emit_copy_construct` recurses there; a record whose destructor, its base's,
or a direct member record's is one the compiler emits makes destruction non-trivial.
The answer comes from the front end's `RecordInfo` metadata, which every caller and
callee of a type shares, so a declaration and its definition cannot disagree about
whether the parameter is hidden.

Such a record is memory class **whatever its size**, on every target. Every other
record keeps the class its target documents: `AggregateRules::RegistersOrMemory`
on KR32 (an integer register aggregate of eight bytes or less, an FP-only
nine-to-sixteen in two FPRs, everything else memory) and
`AggregateRules::MemoryOnly` on KR16, KR216 and KR232. This is the "trivial
aggregate of 8 bytes or less stays in integer registers" already written in
`docs/abi.md`; the adjective is now load-bearing.

### The caller constructs the parameter object

The hidden pointer names the parameter object itself, not a copy of the argument.
The caller allocates it in its own frame and builds it there:

- **An lvalue argument** is copy-constructed once, field by field or through a
  user-declared copy constructor, with nested member and base copy constructors
  running exactly as `T b = a;` does. The source object is only read.
- **A prvalue argument** is materialized directly into the parameter object, so no
  copy constructor runs: C++17 requires a parameter initialized from a prvalue to
  be elided (`[class.copy.elision]`), and the guarantee is now the implementation.
  The temporary the expression built and the parameter object are one C++ object,
  so its construction and its destruction are counted once.

The caller registers no cleanup for the object. Ownership transfers to the callee
when the call is made.

### The callee owns it and destroys it

The callee uses the incoming pointer as the parameter local's address. It does not
copy the record into its frame: a second copy would be a second object, and running
a constructor for it would count two copy constructions for one argument. Because
the address is stable for the whole body, writes through the parameter, `&param`,
and a recursive call that passes the parameter on all behave as C++ defines.

The parameter object's destructor is the function's outermost cleanup. Parameters
are the first entries of the cleanup list, so they are destroyed after every local,
in reverse parameter order, on the normal path and on `return`. A function whose
parameters need destruction also gets a **parameter cleanup pad**: the outermost
landing pad, entered by every body pad's resume, which destroys the parameters and
then resumes out of the frame. A throw anywhere in the body therefore runs the
destructor before the caller regains control. The destructor calls in that pad and
on the return path unwind to the caller, not back into a pad of this frame, so a
destructor that throws cannot destroy the same parameters twice.

A target without exception handling, or a translation unit compiled with
`-fno-exceptions`, gets no pad; the destructors still run on every normal exit.

### What does not change

- The argument still consumes one integer argument word (one hidden pointer) on
  every target, and aggregate **returns** keep their documented conventions
  (ADR 0015, ADR 0048, ADR 0053, ADR 0057). The register class for trivial
  small records on KR32 is unchanged.
- The IR signature, object format, symbol format and linker are unchanged, so
  `ABI_VERSION` does not move. A hidden-pointer parameter is an ordinary pointer
  parameter to the back ends; the change is which object it names and who
  destroys it.
- A reference parameter is still the caller's object and is never copied or
  destroyed by the callee.

## Consequences

- `Inner`'s copy constructor runs once for `take(x)`, its destructor runs once when
  `take` returns, and `x` is untouched. `tests/fixtures/c/aggregate_argument_ownership.cpp`
  asserts the copy count, the destructor count, the mutation isolation and the
  elided prvalue on KR32, KR216 and KR232; `tests/unit/test_irgen.cpp` pins the
  exactly-once copy, the absence of a second copy in the callee and the callee's
  destructor call at the IR level.
- A by-value argument that was silent before becomes observable: a copy constructor
  that allocates, prints or throws now runs at the call site. A copy constructor
  that throws while the parameter object is built leaves no object for the callee,
  so no ownership transfer happens; a throw in the callee runs the parameter's
  destructor during unwinding.
- **KR32's aggregate classification widens for non-trivial small records.** A
  four-byte record with a copy constructor or destructor moves from the integer
  register class to the memory class, which is what the documented "trivial
  aggregate of 8 bytes or less stays in integer registers" already implied. This
  is an ABI change for those types: the object format is unchanged, but a caller
  and callee compiled from different rules would disagree about the parameter.
  The runtime is rebuilt with the compiler, as the ABI contract already requires.
- Emitted code changes wherever a by-value aggregate is passed or received, which
  includes the target runtime sources that take the pair64 helper records by value;
  the four-row matrix and the executed rows are the evidence.
- The calls whose lowering does not carry the argument's source address (an
  operator call reached through `create_call_instruction`, an argument produced by
  a call that returns a record) materialize the value into the parameter object and
  let the callee own it: still one object and one destruction, but an lvalue passed
  through such a path is copied without its user copy constructor. That last-resort
  path is named in `create_call_instruction`; every AST-driven call site builds the
  parameter object before it.
- The ADR 0027 cleanup-pad base defect recorded in ADR 0065 errata item 7 is not
  touched by this decision. A parameter pad is the outermost pad, so an object
  declared outside a `try` can still be destroyed by a body pad before the handler
  runs, exactly as before.
- **Debugger location.** The record parameter has no callee frame copy, so KDBG's
  frame-offset variable form cannot describe it directly. IRGen spills the hidden
  pointer to a compiler-private `<parameter>.indirect` slot and KDBG v1.2's
  indirect variable record tells a debugger to dereference that slot and show the
  live object ([ADR 0067](0067-kdbg-indirect-variable.md)). This ADR's ownership
  and construction rules are unchanged by it; only the debug payload gains a
  record.

## Alternatives considered

- **Keep the caller-owned copy and have the callee copy-construct into its frame.**
  Rejected: the caller's copy and the callee's object are two objects, so either the
  copy constructor runs twice or the caller's raw copy still runs no constructor;
  and the caller would then have to destroy its copy, which is a second destructor
  per call unless it is elided. The 1:1 pairing only holds when one object exists.
- **Caller owns the parameter object and destroys it after the call returns.**
  Rejected: C++17 allows destruction "within the context of the calling function",
  so the counts would match, but every call site would carry a cleanup for the
  argument, the exceptional path would destroy it in the caller's pad after the
  callee unwound, and a callee that never returns normally would leave the
  ownership rule split across two frames. The Itanium convention — caller builds,
  callee destroys — puts the destructor in the frame that owns the object's
  lifetime and keeps one cleanup rule.
- **Keep KR32's size threshold for every record, including non-trivial ones.**
  Rejected: a register-class small record cannot run a copy constructor or a
  destructor at all, so the defect would remain for exactly the types this ADR is
  about; and docs/abi.md already scopes the register class to trivial aggregates.
- **Bump `ABI_VERSION`.** Rejected: no wire representation changes. The ABI phrase
  in `docs/abi.md` requires a version bump for a changed encoding; this decision
  changes ownership and construction, which are properties of the compiler's
  output rather than of the object's bytes, and the runtime is rebuilt with the
  compiler on every release.
