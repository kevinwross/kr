# 0036 — How a reference is represented

- Status: accepted (amended 2026-12-14 for by-value call results; G-227)
- Date: 2026-11-14
- Decision: what a record value is in IR, what a reference slot holds, and what a
  reference-returning call answers with
- Scope: IR generation only; no ABI, object, symbol, or IR-format change

## Context

Four attempts at one rule — `Item& named = pick(item);` should name the object
`pick` returned — each failed differently, and the reason is that three
representations are used interchangeably for the same thing.

- A **record value** is its address. `alloca %Item` produces an address, and a
  member access goes through it. So `Struct`-typed IR values are pointers in
  substance, and `store %Item %value, %slot` copies through an address.
- A **reference** is also an address, stored in a slot of pointer type. The
  declaration path allocates `alloca ptr<%Item>` and stores the address there.
- A **reference-returning call** answers with an address, but `reference_result`
  *loads* the record from it, producing a value that no longer identifies the
  object. That load is correct for a scalar (`int& next()` copied into an `int`)
  and wrong for a record, where the address *is* the value.

The binding then has a value where it expected an address and cannot tell the
difference, because a `Struct`-typed IR value looks the same either way. Two
further hazards make patches unreliable: `TypePtr` equality is pointer equality,
so two structurally identical types compare unequal (`ir::same_type` exists for
this), and asking Sema for an expression's type from IR generation re-analyses
the expression outside its scopes.

## Decision

1. A record-valued expression **is** its address, always. No load is emitted to
   "read" a record, and no temporary is allocated to hold one.
2. A reference slot holds an address. Binding a reference stores an address;
   reading through a reference loads the pointer from the slot and then reads
   the object through it.
3. A reference-returning call answers with its address. `reference_result`
   returns that address for a record element and loads only for a scalar or
   floating element, where a value context genuinely wants the value.
4. Type comparisons in IR generation that decide whether a cast is needed use
   `ir::same_type`, never `TypePtr` equality.

## Implementation note

The missing piece was one level of indirection: a reference slot's type is
`ptr<ptr<T>>`, so the value stored into it is compared with `address->type->element`.
Four attempts compared or cast at `address->type` and produced no store at all.
With the comparison at the element, `Item& named = pick(item)` aliases its object,
`pick(item).value = 9` writes it, and the recorded gap in `handoff.md` --
assignment through a reference-returning call -- is closed. Both member paths that
read or address a member of such a call had to stop allocating a temporary for a
record the call already answered with.

## Consequences

- `Item& named = pick(item)` aliases the object, so a later write through the
  object is visible through the binding, and `values.front() = 11` — the recorded
  gap in `handoff.md` — becomes expressible.
- A value-returning record call still binds to its return slot, which lives in
  the caller's frame for as long as the reference does.
- A scalar reference from a call keeps its temporary, because there the load is
  what the value context wants.
- The four failed attempts and the instrumented traces that led here are in
  `implementation.md` under 2026-11-14; the trace that decided it prints
  `REFBIND addr=1 addr_kind=3 slot_is_ptr=1 value_kind=3 value_is_slot=0`, which
  says the slot is a pointer, the value is a pointer, and only the pointer
  comparison against the slot type failed.

## Amendment 2026-12-14 (G-227)

Decision 1 describes the addressable case: a declared object, member, subscript,
dereference and a reference-returning call all name an object, so the record is
its address. IR generation now also returns a by-value record as an SSA
`Struct`-typed value, which names no object until it is stored somewhere. The
rule is therefore:

- An expression that has an address (an lvalue, or a reference-returning call)
  answers with it as before.
- An expression that produces a record **value** (a call or overloaded operator
  returning a record by value) is materialised into a frame slot when an address
  is needed: `emit_lvalue` stores the value into `call.temp` (or
  `operator.temp`) and returns that slot's address.
- Member access addresses the member inside that slot. A reference-returning
  call still answers with the referent's address (decision 3), so a member read
  or write through it reaches the named object without a copy.

The record member path had kept the assumption that every record-valued
expression is already an address: it cast the returned struct value to a pointer
and read the member through its first word. That miscompiled `make().b`,
`slot.load().first` and the C11 `atomic_load(...).member` shape -- reading the
wrong word or faulting -- while member calls on call-result bases, which used a
separate receiver path, worked. `emit_member_lvalue` now obtains its base address
through `emit_lvalue`, which covers all the shapes above (G-227). A
reference-returning call through a function pointer has no AST binding for
`reference_result` to inspect, so `emit_lvalue` also unwraps it from the
frontend result type; a value-returning function-pointer call is materialised
like a direct call.
