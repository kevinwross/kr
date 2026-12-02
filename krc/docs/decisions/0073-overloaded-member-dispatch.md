# ADR 0073 — Overloaded member dispatch and assignment-operator selection

Status: accepted (2026-11-30)

## Context

Member calls, member operator expressions and assignment were resolved by name
alone. Three consequences were observable:

- A class-template instance with two same-arity overloads could collapse to the
  first declaration, because IRGen re-derived an instantiated member's type after
  the template bindings were gone and matched the set by arity and reference
  category only.
- Two virtual overloads of one name shared one vtable slot; the second was null
  and a derived same-name non-override could steal the base slot, producing a
  null dispatch.
- `a + b`, `-a` and `a == b` for class operands used the first declared
  `operator<op>`, and plain assignment chose copy versus move by operand value
  category without ranking declared `operator=`. Four `<string>` declarations
  were consequently unreachable, including `operator=(const char*)`.

## Decision

1. Sema records each class member declaration's type, including instantiated
   template bindings, and IRGen matches a member by structural signature
   (`overload_type_key`) rather than by arity and reference category. A ranked
   call that finds no generated definition is a named diagnostic rather than a
   silent miss.
2. Virtual slots are keyed by `{name, is_const, parameter signature}`; one
   canonical destructor slot is retained. Slot lookup and override resolution use
   the same signature key through the base chain, and inherited clones carry the
   base declaration type. Classes with one virtual per name keep their existing
   vtable layout; classes with overloaded virtuals gain the slots they already
   required.
3. Overloaded member binary/unary operators and compound assignment rank the
   class-chain candidate set by conversion sequence, and plain assignment ranks
   declared `operator=` by conversion with value-category preference (rvalue:
   rvalue-ref, const lvalue-ref, by-value; lvalue: lvalue-ref, by-value;
   rvalue-ref not viable). Deleted assignments still report through the existing
   lowering diagnostic. `<string>::operator=(const char*)` is reachable again.

`docs/abi.md` records the vtable key and the assignment selection rule.

## Consequences

- Vtable layout changes only for classes that previously had a broken virtual
  overload set; objects compiled by earlier compilers must be rebuilt, which the
  family's gate policy already requires across a compiler revision.
- The arity/reference-category heuristic is gone; template-instance overloads
  resolve by type, and member calls that cannot find a generated definition fail
  loudly.
- The standard-library "declared but unreachable" list in `docs/stdlib.md` is
  empty for the shipped headers.

## Limits

- Member function templates remain unsupported.
- A virtual overload set whose override is declared only in a derived class
  still needs the declaration visible at the call site; a hidden base overload is
  diagnosed, not inherited.
- Dynamic function-pointer `noexcept` remains governed by ADR 0068.
