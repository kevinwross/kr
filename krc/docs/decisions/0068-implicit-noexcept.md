# 0068 — Minimal implicit `noexcept` for destructors and copy/move constructors

- Status: accepted (owner answered 2026-11-29)
- Date: 2026-11-29
- Decision: models the implicit non-throwing exception specification of a
  destructor and of a copy or move constructor, and terminates an exception that
  escapes a call to one
- Supersedes: ADR 0027's "a destructor that itself throws is not terminated"
  consequence, and ADR 0065 errata item 1's `noexcept` limit

## Context

C++17 makes a destructor and a copy or move constructor implicitly
`noexcept(true)` unless they are declared otherwise, and an exception that
escapes a non-throwing function calls `std::terminate`
([except.ctor], [except.spec], [except.terminate]). The compiler modelled neither
half. The front end accepted `noexcept` and dropped it; IRGen protected a
destructor call with the enclosing cleanup pad (ADR 0027's consequence: "a
destructor that itself throws is not terminated as the standard requires"), and
a copy constructor that throws while a by-value parameter is initialised
propagated the new exception. ADR 0065 errata item 1 recorded this as
outstanding, and the by-value handler parameter had already gained a terminating
`catch.copy.pad`.

The owner approved modelling this much of the rule — the implicit specification
and the terminate it implies — and no more: this is not a `noexcept` expression,
operator, or general exception-specification feature.

## Decision

### The model

- A destructor is implicitly non-throwing. A copy constructor and a move
  constructor are implicitly non-throwing. "Copy" is a constructor whose single
  parameter is an lvalue reference to its own class; "move" is the same with an
  rvalue reference. No other function is affected.
- A declaration that says otherwise — `noexcept(false)` — opts out. Bare
  `noexcept` and `noexcept(true)` record the same non-throwing status, so a
  destructor declared `noexcept` behaves as it already did.
- An exception escaping a *direct* call to an implicitly non-throwing function
  terminates: the call becomes an `invoke` whose landing pad calls the existing
  runtime entry `__krc_eh_terminate`, which exits with status 134 on KR32, KR216
  and KR232. There is one such pad per function (`noexcept.pad`), created on
  first use.
- A destructor that throws while the stack is already unwinding terminates
  regardless of its declared specification, which [except.terminate] requires:
  while a cleanup pad's destructors are emitted (`unwinding_cleanup_`), a
  destructor call targets `noexcept.pad` even when the destructor is declared
  `noexcept(false)`.
- The by-value handler parameter keeps its `catch.copy.pad`: that pad must end
  the catch the handler had begun before terminating, which `noexcept.pad` does
  not do. It is the same mechanism, extended rather than duplicated — both pads
  terminate through `__krc_eh_terminate`, and neither resumes.

The rule applies wherever the language's copy constructor actually runs: a
by-value handler parameter, a by-value aggregate argument whose record is
non-trivial for calls (ADR 0066), and an ordinary copy-initialisation. A record
that is trivial for a call is passed by value and no copy constructor runs at
the call site, so the parameter-copy context does not arise there.

### Where the specification comes from

The parser records a non-throwing specification as the AST label `noexcept` on
the function declarator, and an explicit `noexcept(false)` as `noexcept-false`;
the parenthesised content of any other `noexcept(expr)` is accepted and recorded
as `noexcept` without evaluating the expression. IRGen classifies a member
function when it is collected, using its declared name and type (a member whose
name starts with `~` is a destructor) and skips a function whose declarator
carries `noexcept-false`. Synthesized destructor helpers — the member
destructor, the global and function-local-static destructor wrappers, and an
inherited destructor clone — are non-throwing by construction.

### What is not modelled

- **Indirect calls.** A destructor or copy constructor reached through a
  function pointer or a vtable slot is not routed to `noexcept.pad`. The
  observable case is `delete p` through a virtual destructor: it dispatches
  through the deleting-destructor slot and an exception from it propagates. An
  automatic object's cleanup never dispatches virtually — the cleanup pad calls
  the record's static destructor — so unwinding cleanup is covered.
- **`noexcept` on ordinary functions.** A free function or an ordinary member
  declared `noexcept` is accepted, but its exception specification does not make
  its escapes terminate. Only destructors and copy/move constructors get the
  implicit rule and the terminating call.
- **The conditional rule.** The standard derives a destructor's implicit
  specification from its subobjects' destructors. Here every destructor is
  non-throwing unless it says `noexcept(false)`, whatever it owns.
- **`noexcept(expr)` as an operand.** The expression is neither evaluated nor
  usable in a `noexcept` operator; there is no `noexcept` operator at all.
- **Calls inside a function generated inline into another function's body.**
  A lambda body, a synthesized constructor/destructor, and the global
  constructor and destructor wrappers are built while another function's scope
  state is live and do not emit their own pads, so their calls stay plain calls.
  An exception from one of them propagates; if nothing catches it, the unwinder
  still exits 134. Moving that work onto the generated function's own pad would
  need the whole scope state to be per function, which is a separate change.

## Consequences

- A function whose only exception-relevant calls are destructor or copy
  constructor calls now carries a `noexcept.pad`, so it gains a protected region:
  on KR32 a `.cpp_except` descriptor region, and on the invoke-only targets
  (KR216, KR232) a descriptor. That is the cost of the contract, not an
  accident: a terminate needs a landing pad to land in.
- `noexcept_destructor_terminate.cpp` (destructor throws while unwinding, an
  enclosing `catch (...)` must not see it) and `noexcept_copy_terminate.cpp`
  (by-value parameter copy constructor throws, an enclosing `catch (...)` must
  not see it) both require exit 134 on KR32 and KR232; `test_irgen.cpp` pins the
  `noexcept.pad` target, the terminate call, the `noexcept(false)` opt-out, and
  that a copy constructor called to initialise a by-value parameter is an invoke
  into the pad.
- The terminate entry has to resolve for a program that carries a destructor or
  copy constructor call but links no exception library. KR32's `eh.s` and
  KR232's `fileio_full.s` define `__krc_eh_terminate` weakly with the
  uncaught-exception status, and `libc.c`/`libc_full.c` define it strongly, so
  the linker gives a throwing program the real entry and a program that never
  throws still links.
- ADR 0027's consequence "a destructor that itself throws is not terminated as
  the standard requires" no longer holds; that ADR's cleanup chain now routes
  the call to this pad.
- `docs/abi.md` and the user manual describe the terminate contract as part of
  the exception runtime, and each target's exception ABI keeps exit status 134.

## Alternatives considered

- A personality routine that inspects an exception specification: rejected for
  this step. It would need a call-site or function table the targets do not
  carry, and the per-function pad already answers the only question — did the
  exception escape a context the language calls non-throwing.
- Inline the terminate check in the callee (an entry test of the current
  exception): rejected. The callee does not know whether it was entered by a
  normal call or from unwinding, and the throw may be deeper than one frame;
  the landing pad is entered only when unwinding actually reaches the call site.
- Emit a terminating pad per call site: rejected. Every pad is a block and a
  region; one pad per function is enough because the action is identical, which
  is what the catch-copy case already does with one pad per handler.

## Amendment: indirect calls and generated bodies (2026-11-30)

The original decision left two gaps unrouted. Both are now closed where the
compiler can prove the contract, and the remaining limit is named exactly.

### A virtual destructor slot carries the static type's contract

`delete p` on a polymorphic type loads the deleting-destructor function pointer from
the vtable and calls it indirectly. The compiler knows the slot's declared target:
the static type's destructor. If that destructor is implicitly non-throwing (or
declared `noexcept`), the indirect call is routed to the enclosing function's
`noexcept.pad` exactly as a direct destructor call is. The rule is sound for a valid
program because a virtual function with a non-throwing exception specification
requires every override to be non-throwing too ([except.spec]); a program that
declares a `noexcept(false)` override of a non-throwing virtual destructor is
ill-formed and is not diagnosed here, so in that invalid program the call terminates
where the source says it may throw.

`delete[]` through a virtual element destructor takes the same decision, using the
same static-type destructor.

### A body generated inside another function owns its noexcept state

A lambda body is emitted as its own IR function while the enclosing function's
lowering state is still live, so it used to inherit the enclosing function's
"current function" for the noexcept bookkeeping and emitted no pad of its own: a
destructor or copy constructor call inside the lambda stayed a plain call and its
exception unwound through the function-pointer invocation into the caller's handler.
The lambda's generation now saves the enclosing function's noexcept state, makes the
lambda function the current noexcept owner, and emits the lambda's `noexcept.pad`
before returning. The same applies to a lambda with captures.

`noexcept_function_pointer_terminate.cpp` reaches a throwing copy construction
through a lambda invoked by its function pointer and requires exit 134.

### What is still not enforced

- **A call through a function pointer whose target is not statically known.** The
  contract belongs to the target function, and the compiler does not track a
  pointer value to a destructor or constructor. Adding a terminate pad to every
  indirect call would terminate ordinary function-pointer calls that may legally
  throw, so none is added and the exception propagates as before. This is the
  documented limit, not a routing gap the compiler can close without whole-program
  pointer analysis.
- **Synthesized bodies built during another function's lowering.** The synthesized
  member destructor, the global constructor/destructor wrappers, and the
  `__krc_init_globals`/`__krc_destroy_globals`/`main` wrappers still emit their
  destructor calls as plain calls, because their generation does not take over the
  noexcept owner the way a lambda body now does. A throw from one of them therefore
  leaves the wrapper as an ordinary exception; it reaches the C runtime entry (or
  the enclosing direct call) and exits 134 through the uncaught-exception path
  rather than through a `noexcept.pad`. No user `catch` can observe the difference,
  because those wrappers run before `main`'s body or after it returns, so the
  observable status is 134 either way. Moving their generation onto a per-function
  noexcept owner is the same follow-up the original decision named.
- **A destructor declared `noexcept(false)`.** It keeps its declared specification:
  only the unwinding-cleanup case forces terminate.

### Evidence

`noexcept_virtual_destructor_terminate.cpp` throws from `Derived::~Derived` reached
through `Base`'s virtual destructor slot and requires 134 on KR32;
`noexcept_function_pointer_terminate.cpp` throws from a copy constructor inside a
lambda body reached through its function pointer and requires 134 on KR32.
`test_irgen.cpp` pins the `noexcept.pad` on a virtual `delete` and on the lambda
function, and that the `noexcept(false)` opt-out still propagates. At the time,
the two executed fixtures had no KR232 row: KR232's indirect paths were broken
independently of this routing — a `delete` through a virtual destructor slot did
not reach the derived destructor, and a lambda invoked through its function
pointer trapped at a null instruction — so a KR232 exit-134 assertion would have
tested those defects, not this contract. Those KR232 defects were fixed in a
later batch, and both fixtures now also run on KR232. The IRGen decision is
target-independent and the IR check covers both targets.

## Amendment: statically known indirect callees and synthesized bodies (2026-11-30)

The first amendment closed the virtual-delete and lambda gaps and named two
remaining limits. This one narrows them to what the compiler can prove.

### An explicit `noexcept` is a contract

The model up to here treated only destructors and copy or move constructors as
non-throwing. A function declared `noexcept` (bare or `noexcept(true)`) is
non-throwing too, and the standard requires an exception that escapes it to call
`std::terminate` ([except.spec], [except.terminate]). IRGen now classifies such a
function wherever its declarator is collected and routes a direct call to it into
the enclosing function's `noexcept.pad`, exactly as it already did for the
implicit rule. `noexcept(false)` remains the opt-out, and a parenthesised
`noexcept(expr)` is still not evaluated.

### An indirect call enforces the contract when the target is statically known

`create_call_instruction` resolves an indirect callee whose IR value provably
names one function and applies that function's own exception specification:

- a bitcast of a function, which is the IR shape of a cast call like
  `((Hook)target)()`;
- a load from a constant global whose initializer is a single function address,
  which is a constant pointer table naming one function.

When the resolved function is classified non-throwing, the indirect call becomes
an invoke into `noexcept.pad`; when it is not classified, the call stays plain.
The rule is applied by the shared call builder, so every indirect call site
(including the virtual-delete slot and the lambda body) sees it uniformly.

### The dynamic-target rule: no terminate at the call site

A call through a function pointer whose value is not proved is left as it was:
the exception propagates. Terminating at every indirect call site was considered
and rejected. An ordinary call through a function pointer to a `noexcept(false)`
target may legally throw, so a blanket terminate pad would turn correct programs
into exit 134. The safe rule is "enforce only what the compiler can prove;
propagate otherwise". Not enforced, in addition to genuinely dynamic targets:

- a target reached through a pointer the compiler does not track. A file-scope
  function pointer initialised with a constant function address — `Hook handler
  = f;`, `&f`, or a cast of either — is emitted as static address data, so a
  load from it names one function and its specification is applied (see the
  amendment below). A pointer whose initialiser is not a constant address (a
  call, or another expression only known at run time) is a run-time store in
  `__krc_init_globals` and stays dynamic.
- a call to a classified function whose specification is not in this
  translation unit. The classifier reads an explicit `noexcept` from a
  declarator; a function known only as an external symbol has no declarator
  here and is not classified.
- an explicit `noexcept` on an ordinary virtual function, reached through a
  dynamically dispatched call: the callee value is dynamic there. The
  virtual-delete rule is the exception, and it rests on the static type's
  destructor as before.

### Synthesized bodies own their pads

The first amendment listed the synthesized member destructor, the global
constructor and destructor wrappers, and `__krc_init_globals` /
`__krc_destroy_globals` as emitting their destructor calls as plain calls because
their generation did not take over the noexcept owner. Their bodies now go
through a scoped hand-over: the synthesized function becomes the noexcept owner
for the duration of its body, its `noexcept.pad` is emitted after its `ret`, and
the enclosing function's state is restored. A throwing destructor or copy
constructor inside one of those bodies therefore terminates in that body's pad
instead of relying on the enclosing function's pad, which did not exist when the
body was built during another function's lowering. The hand-over is per
function and does not change the enclosing body's routing.

### Evidence

`function_pointer_noexcept_terminate.cpp` casts a `noexcept` function to a
function-pointer type, calls the pointer, and requires 134 on KR32 and KR232;
`function_pointer_not_enforced.cpp` requires 42 by catching the exception from
four calls that must not terminate — a dynamic target, a statically known target
that is not declared `noexcept`, and a file-scope pointer whose initialiser is a
run-time call — all of which would be over-terminated by a blanket pad.
`test_irgen.cpp` pins the terminate pad on a statically known indirect call, its
absence for the not-enforced shapes, the pad on a direct call to an explicitly
`noexcept` function, and the member destructor's own pad.

## Amendment: file-scope function-pointer initialisers (2026-11-30)

A file-scope function pointer initialised with a constant function address was
lowered to a run-time store in `__krc_init_globals`, so a load from it was not a
constant and this ADR's rule did not see the target. Such an initialiser is now
static data: the address is emitted as the one-element `ConstantAddressArray`
that a scalar pointer with one constant address already uses, the global is
recorded as constant, and no run-time store is emitted. A load from that global
therefore names the function its initialiser names, and a call through the
pointer enforces that function's exception specification exactly as a cast call
does. That covers `Hook handler = f;`, `Hook handler = &f;`, and a cast of
either to the pointer type.

The representation also fixes a static-initialisation defect of the same shape
as the string-literal case: a translation unit that does not define `main` never
runs its own `__krc_init_globals`, so a function pointer initialised there was
left null.

A pointer whose initialiser is not a constant address — a call, or a value only
known at run time — stays a run-time store and remains a dynamic target. The
rule reads the initialiser, not a later assignment: a pointer the program writes
after initialisation keeps the initialiser's specification at the call site.

### Evidence

`function_pointer_global_terminate.cpp` declares `Hook handler = refuse;` where
`refuse` is `noexcept`, calls `handler()`, and requires exit 134 on KR32 and
KR232. `function_pointer_not_enforced.cpp` keeps its documented propagating
shapes and adds a file-scope pointer whose initialiser is a call; it requires 42
on both targets. `test_irgen.cpp` pins the constant `ConstantAddressArray`
initialiser for `f`, `&f` and `(Hook)f`, the resulting terminate pad, and the
absence of a pad for a file-scope pointer with a dynamic initialiser.

## Amendment: a declared-noexcept pointer type is the contract (2026-12-01)

The previous amendment's dynamic-target rule left the callee value's declared
type unread: a call through a `noexcept` function-pointer variable was treated
as a dynamic target and its exception propagated, even though the program had
declared that call non-throwing. A function pointer's type is itself a contract,
and the call site can read it without knowing the value.

### The model

- The front end records a function type's exception specification as a flag on
  the function type (`frontend::Type::is_noexcept`, set from the parser's
  `noexcept` label; `noexcept(false)` and an unannotated declarator are
  potentially throwing). A pointer type whose element is such a function type
  declares a non-throwing contract wherever the pointer is read: a variable, a
  record member, an array element, a parameter, or a cast.
- IRGen maps the flag onto the IR function type (`ir::Type::is_noexcept`). The
  flag is part of IR type identity, so a conversion between a non-throwing and a
  potentially throwing function-pointer type is an explicit `bitcast` rather
  than an identity conversion. The shared call builder treats a call whose
  callee value has a pointer-to-`noexcept`-function type as non-throwing and
  routes it into the function's `noexcept.pad`, exactly as it routes a
  classified direct call. The test is applied in addition to the
  statically-known-target rule, so the declared type is enforced even when the
  value cannot be proved; when the value is also provable those rules agree.
- The contract belongs to the **type**, not to the stored value. A `noexcept`
  function's address assigned to a `noexcept` pointer keeps the contract when
  the pointer is later reassigned, because every call reads the pointer's
  declared type. A pointer whose declared type is `noexcept(false)` or
  unannotated keeps propagating even when its initialiser named a `noexcept`
  function, because that type says the call may throw.
- C++ makes a conversion from a potentially throwing function type to a
  `noexcept` pointer type ill-formed. That conversion is not diagnosed here; in
  such a program the pointer's declared contract governs, so the call terminates
  where the target may throw. This is the same stance the earlier amendment
  takes on an ill-formed `noexcept(false)` override of a non-throwing virtual
  destructor.
- A virtual call whose statically selected declaration is an explicit `noexcept`
  virtual function is now enforced too: the dispatch bitcast names the declared
  method's function type, so the same rule applies. [except.spec] requires every
  override of a non-throwing virtual function to be non-throwing, so the rule is
  sound for a valid program. This closes one of the shapes the previous
  amendment listed as not enforced.

### What is still not enforced

- **A pointer whose declared type carries no contract and whose target is not
  statically known.** The value is dynamic and the type says the call may throw,
  so the exception propagates. This is the previous amendment's dynamic rule,
  unchanged: a blanket terminate at every indirect call was rejected because a
  `noexcept(false)` target may legally throw.
- **A function known only as an external symbol with no declarator in this
  translation unit.** Its own specification is not available, so a cast call
  through an unannotated pointer type is enforced only when the pointer type
  says `noexcept`.
- **A pointer whose initialiser is not a constant address**, which stays a
  run-time store: the type rule applies to a call through it, the
  statically-known-target rule does not.
- The earlier amendment's initialiser rule is unchanged for an unannotated
  pointer type: a file-scope constant initialiser naming one function still
  supplies the target's specification at the call site even after a later store.

### ABI and IR

No object, symbol, calling-convention or layout change. The flag is internal to
the compiler's function type and appears only in `--dump-ir`, as
`fn(...) noexcept -> ...`; the IR type cache keys on it and `same_type`
distinguishes the two specifications, so a conversion between them is an
explicit `bitcast`. No backend reads the flag, no instruction byte, symbol or
format depends on it, and a unit that never converts between the two
specifications emits identical bytes. A unit that does convert gains that
bitcast's source-line label, so its assembly (and therefore the object's debug
label numbering) differs from the previous revision by the label's number alone
— a debug-data difference, not an ABI or format one.

### Evidence

`function_pointer_type_noexcept_terminate.cpp` repoints a `noexcept`-typed
pointer at a `noexcept` function that throws and requires exit 134 on KR32 and
KR232; at the previous revision the same program let the exception propagate to
its catch-all handler and the row read exit 1. `function_pointer_type_not_enforced.cpp`
catches the exceptions from a `noexcept(false)`-typed pointer and an unannotated
one and requires 42 on both targets, before and after. `test_irgen.cpp` pins the
terminate pad for the reassigned pointer variable, the function-pointer
parameter, the record member and the array element, the absence of a pad for the
`noexcept(false)` and unannotated shapes, the mapped record field type, and the
terminate pad on a dynamically dispatched call to a declared `noexcept` virtual
function; `test_sema.cpp` pins the front-end flag for a `noexcept` pointer, a
`noexcept(false)` pointer, an unannotated pointer, a return type and a member
function; `test_ir.cpp` pins the IR type identity and its printed form.
