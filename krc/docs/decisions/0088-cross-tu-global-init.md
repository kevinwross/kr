# 0088 — Cross-translation-unit static initialization registry

**Status:** Accepted (2026-12-23)

## Context

ADR 0018 gave each translation unit an internal `__krc_init_globals` and
`__krc_destroy_globals`, but only the translation unit defining `main` got the
wrapper that called them. A namespace-scope record with a user constructor in
any other translation unit therefore stayed zero: its constructor was emitted
but never reached. Source-level dynamic initializers in the same TU had the same
problem.

The linker already roots every `.init_array` and `.fini_array` section and
defines `__init_array_start/end` and `__fini_array_start/end`; KR216's startup
already walked the arrays. KR32 and KR232 startup did not, and the compiler's
backend/object pipeline could not place a global in either section.

## Decision

- Every translation unit that defines a constructor-driven global (a global
  record with a declared or synthesized constructor, or an array of class
  records constructed at run time) and does **not** define `main` registers its
  existing per-TU `__krc_init_globals` in `.init_array`.
- When that TU has destructors, its `__krc_destroy_globals` is registered in
  `.fini_array`. Destructor-only TUs, and TUs whose globals are only ordinary
  non-constant scalar/pointer initializers, keep the previous behavior: they do
  not register. This keeps library translation units such as `libc_full.c`,
  whose data is otherwise expected to be section-GC-pruned, unchanged.
- The main translation unit is not registered. It keeps ADR 0018's wrapper:
  `main` becomes `__krc_user_main`; the external `main` wrapper calls the main
  TU's `__krc_init_globals`, then `__krc_user_main`, then the main TU's
  `__krc_destroy_globals`, and returns the user status.
- Startup on every target walks `.init_array` forward before calling `main` and
  `.fini_array` backward after `main` returns. KR216's existing walk keeps its
  forward init pass and reverses its fini pass; KR32's and KR232's `crt0.s`, and
  KR232's user-mode `crt0_user.s`, gain both walks.
- The resulting order is deterministic: non-main units initialize in object
  link order, then the main unit's constructors in declaration order;
  destruction runs in the exact reverse order (main unit first, then non-main
  units in reverse link order, each unit reversing its own declarations).
- A translation unit's init and destroy functions stay internal functions. The
  registry entry is an internal one-word address-array global naming the
  function, placed in the array section by a new `GlobalSection` field on
  `ir::GlobalVariable`; the section is already a KRO section type, so the object
  format and symbol format do not change. Both array sections remain section-GC
  roots, and their local relocations keep the target function text alive.

## Consequences

- `Ctor g;` in a non-main translation unit runs its constructor before `main`,
  and its destructor runs after `main` returns.
- Single-translation-unit programs keep their existing main-wrapper structure,
  ordering, and debug identity (`__krc_user_main`).
- A program with global destructors in non-main units exits only after the
  `.fini_array` walk; a destructor may still terminate the process early through
  `exit`.
- Non-constructor dynamic initializers in a TU that also has constructor globals
  run with that TU's initializer, so the whole `__krc_init_globals` is reached.
  A TU with only non-constructor dynamic initializers still does not get a
  caller; that is a separate residual, not widened by this decision.
