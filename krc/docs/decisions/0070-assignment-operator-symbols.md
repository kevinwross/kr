# 0070 — An assignment operator's symbol carries its operand's value category

- Status: accepted (this batch)
- Date: 2026-11-30
- Decision: an assignment operator is emitted as
  `<Class>_op_eq_<kind>`, where `<kind>` is `lvalue`, `rvalue`, or `value` for
  the operand's value category, and the same key and symbol are used for a
  class-body declaration, an in-class definition, and an out-of-line definition
- Supersedes: the `<Class>_<method>` spelling for assignment operators in
  `docs/abi.md`'s name-mangling section

## Context

A class may declare both a copy assignment operator (`operator=(const S&)`) and
a move assignment operator (`operator=(S&&)`). They are overloads of one source
name, but the C++ front end receives the same `operator=` for both. IRGen
already separated an in-class *definition* by its parameter's value category
(`S_op_eq_lvalue`, `S_op_eq_rvalue`), but an out-of-line definition and a
class-body declaration both used the plain `S_op_eq`. An out-of-line copy and
move assignment therefore collided twice: IRGen's out-of-line collector keyed
one method and Sema's global function table rejected the second definition as a
redefinition of `S::operator=`. An assignment selected through a class-body
declaration also named a different symbol than the definition in another
translation unit, so a cross-unit definition could not fill the declaration's
slot.

## Decision

An assignment operator's identity is its parameter's value category:

- a parameter that is an lvalue reference selects `lvalue`;
- an rvalue reference selects `rvalue`;
- a by-value parameter selects `value`.

IRGen builds the method key (`operator=#<kind>`) and the mangled symbol
(`<Class>_op_eq_<kind>`) from it on all three paths — a class-body declaration
without a body, an in-class definition, and an out-of-line definition — so a
declaration and its definition agree, and the copy and move overloads are two
functions. Sema accepts the second out-of-line definition only when it is an
assignment operator with a different declared parameter type; every other
duplicate definition keeps its redefinition diagnostic.

## Consequences

- The spelling of an assignment operator's symbol changes; every translation
  unit is compiled by the same compiler, so the link is consistent. `_op_eq` is
  no longer an assignment's symbol.
- No ABI version bump: the calling convention, object layout, exception
  descriptor and vtable layouts are unchanged. This decision renames symbols,
  not what a call passes.
- A class-body declaration of a copy assignment now names a symbol a separately
  compiled definition provides, which was the observable failure this fixes.
- `docs/abi.md`'s name-mangling section records the form. An assignment
  operator whose declaration is deleted (`= delete`) or defaulted (`= default`)
  is not collected as a callable function, so it has no symbol.
