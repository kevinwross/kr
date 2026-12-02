# 0071 — An overloaded member's symbol carries its parameter signature

- Status: accepted (this batch)
- Date: 2026-11-30
- Decision: when a class declares one member name at more than one parameter
  signature, each member is emitted as `<Class>_<method>__<signature>` (with
  `__const` before the signature for a const member), and the class-body
  declaration, in-class definition and out-of-line definition share that key and
  symbol. A lone method, a constructor, an assignment operator, an `operator++`/
  `operator--`, and a const-only overload pair keep the spelling they had.
- Supersedes: nothing; it extends `docs/abi.md`'s `<Class>_<method>` rule for the
  overloaded case.

## Context

A class may declare several members of one name that differ in their parameter
list (`int f(int)` and `int f(const char*)`). IRGen keyed a method by its name
(plus constness for a const-overload pair), so the second same-name declaration
was dropped and the first one was emitted under `<Class>_<method>`; a call to the
second either failed arity checking or, for a same-arity pair, silently called the
first. That also made several `<string>` members unreachable, because the header
declares `append` and `operator+=` overloads.

## Decision

A member name declared at more than one parameter signature makes the parameter
signature part of the method's identity:

- IRGen keys such a member by `<name>#<signature>` (and `#const` before the
  signature for a const member) and emits it as
  `<Class>_<method>__<signature>`; a const overload pair's symbol keeps its
  `__const` suffix and gains the signature after it.
- `<signature>` is a flattened key of the declared parameter types: one letter
  per scalar kind (`i`, `ui`, `c`, `uc`, `s`, `us`, `l`, `ul`, `x`, `ux`, `f`,
  `d`, `b`, `v`), `p`/`r`/`rr` for pointer/lvalue-reference/rvalue-reference,
  `R<tag>`/`E<tag>` for record and enum with non-alphanumerics replaced by `_`,
  `a<count>_<element>` for an array and `F<return>(<parameters>)` for a function
  type; parts are joined with `_` and a variadic tail adds `...`.
- The key is derived from the record's own method list on every path — a
  class-body declaration without a body, an in-class definition, and an
  out-of-line definition — so a declaration and a separately compiled definition
  agree.
- The front end records which overload a call resolved to and IRGen looks that
  function up by the same key; the historical name lookup remains for every
  method the overload rule does not cover.

## Consequences

- A program that declares one name at several signatures now links each one as
  its own symbol and a call reaches the declared one. The spelling changes only
  for those overload sets; a class with one method per name is byte-identical.
- No ABI version bump: the calling convention, object layout, vtable layout and
  exception descriptors are unchanged. This decision names functions, not what a
  call passes.
- A signature key is self-describing, so a declaration and a definition that
  disagree about a parameter cannot silently link as one symbol; they fail to
  link, which is the intended failure.
- The rule is a symbol-name contract, not a general Itanium mangling: a member
  function template, an overloaded virtual function and a binary/unary operator
  overload outside compound assignment remain unsupported and are recorded as
  such rather than covered by this decision.

## Alternatives considered

- **Itanium `_Z` mangling.** Not implemented anywhere in the toolchain and far
  larger than this defect; `docs/abi.md` already says the grammar is an intended
  contract rather than the current emission.
- **A declaration-order suffix (`__0`, `__1`).** Source order is stable for one
  header, but the index says nothing about the signature, so a declaration and a
  definition compiled from different declarations link to the wrong function
  silently. The flattened signature either matches or fails to link.
- **Encoding the signature into the existing `<Class>_<method>` name without a
  separator.** The symbol and the table key could not be split back into a name,
  and an ordinary method whose name ends in the encoding could collide with an
  overload set.
