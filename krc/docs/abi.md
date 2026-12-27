# C/C++ ABI

**Status:** Draft for C++/EH; the KR32 **C ABI is frozen** by [ADR 0001](decisions/0001-kr32-c-abi-freeze.md). C++/EH ABI freeze before M5. Until the remaining sections are frozen, `plan.md` §10 is normative.
**Targets:** KR32 (ILP32), KR16 (IP16 embedded profile; scalar subset in [abi-kr16.md](abi-kr16.md)), KR216 (IP16 with a 32-bit `long`, in [abi-kr216.md](abi-kr216.md)), KR64 (placeholder, LP64).

## Purpose

This document owns the binary contract between generated code, the runtime, the linker, and the debugger: data layout, calling conventions, mangling, vtables/RTTI, exceptions, varargs, TLS, guards, and attributes.

## Data models

### KR32 — ILP32

| Type | Size | Align | Notes |
|---|---:|---:|---|
| `char` | 1 | 1 | plain `char` signed |
| `short` | 2 | 2 | |
| `int` | 4 | 4 | |
| `long` | 4 | 4 | |
| `long long` | 8 | 8 | 64-bit division is a runtime libcall |
| pointer | 4 | 4 | |
| `float` / `double` | 4 / 8 | 4 / 8 | IEEE binary32 / binary64 |
| `long double` | 8 | 8 | alias for `double` |
| `size_t` / `ptrdiff_t` | 4 | 4 | |
| `intmax_t` | 8 | 8 | |
| `wchar_t` | 4 | 4 | |

### KR16 — IP16 embedded profile

| Type | Size | Align | Notes |
|---|---:|---:|---|
| `char` | 1 | 1 | unsigned; `__CHAR_UNSIGNED__` |
| `short` / `int` / `long` | 2 / 2 / 2 | 2 | **non-conforming**; documented profile |
| `long long` | — | — | unsupported |
| pointer | 2 | 2 | |
| `float` / `double` | — | — | unsupported |
| `size_t` / `ptrdiff_t` | 2 | 2 | |
| `intmax_t` | 2 | 2 | profile-limited |
| `wchar_t` | 2 | 2 | |

The KR16 profile is intentionally non-conforming. Diagnostics that depend on it must say so.

### KR64 — placeholder

LP64: `int` 32, `long` 64, `long long` 64, pointer 64, `short` 16, `char` 8, `float` 32, `double` 64. To be confirmed with the 64-bit VM specification.

## Calling conventions

- **KR32:** inherits `../../kr32/docs/abi.md` revision 1. Integer args R0–R3, FP args F0–F7, integer return R0, FP return F0, R7 frame pointer, R11 thread pointer, 16-byte public call alignment, `sret` above 8 bytes, stack-passed varargs in 8-byte slots, `this` per the KR32 C++ ABI. A 64-bit integer such as `long long` occupies two consecutive integer argument words, low word first, and returns in R0/R1; see [ADR 0023](decisions/0023-kr32-64-bit-integers.md).
  - The memory-class return destination travels in `R4`, as revision 1 specifies, and does not consume an argument word. The caller loads it immediately before `CALL`; an indirect call keeps its target in `R5` so that the two do not collide ([ADR 0024](decisions/0024-kr32-tile-intrinsics.md)).
  - **Known, deferred limitation (Q6, Option C).** The KR32 return classification is currently size-only: a small (8 bytes or less) non-trivial record — one with a user-declared copy or move constructor, or a destructor to run — is returned in integer registers rather than through the memory-class `R4` destination. The IR carries no triviality marker for returns, so the backend cannot distinguish these records without an ABI/IR change. This is a known deviation from the ABI's non-triviality rule, recorded as deferred; do not rely on a small non-trivial record being memory class on return. (The by-value aggregate *argument* rule above already applies non-triviality.)
  - A memory-class aggregate *argument* travels as an invisible pointer that names the parameter object itself, so it consumes one integer argument word. The caller builds that object once: an lvalue argument is copy-constructed through the record's copy constructor (nested member and base copy constructors included) and a prvalue is materialised into it directly, as C++17 elision requires. The callee owns the object for its whole body and destroys it on exit, normal or exceptional (ADR 0066), so a callee that modifies a parameter leaves the caller's object untouched. A record that is non-trivial for the purposes of a call — a user-declared copy or move constructor, or a destructor to run — is memory class whatever its size; a trivial aggregate of 8 bytes or less stays in integer registers and every larger aggregate is memory class ([ADR 0001](decisions/0001-kr32-c-abi-freeze.md), [ADR 0066](decisions/0066-by-value-aggregate-argument-ownership.md)).
  - The transform stack pointer is per-thread, 64-byte aligned, and grows down in 64-byte entries. `crt0.s` sets it to the linker's `__stack_limit`, so tile saves occupy the 64 KiB between the program stack and the heap.
- **KR16:** scalar subset frozen by [ADR 0016](decisions/0016-kr16-scalar-abi.md) and documented in [abi-kr16.md](abi-kr16.md): integer/pointer args `R1`–`R3`, return `R0`, `R4` frame pointer, two-byte stack alignment, all other registers caller-saved. Arguments past the third are pushed and released by the caller; a variadic call pushes every argument ([ADR 0029](decisions/0029-kr16-variadic-calls.md)). A by-value **aggregate parameter** travels as an invisible pointer that names the parameter object: the caller builds it, copy-constructing an lvalue or materialising a prvalue, and the callee owns and destroys it ([ADR 0066](decisions/0066-by-value-aggregate-argument-ownership.md)); the descriptor's `aggregate_rules` makes a KR16 aggregate memory class rather than a size threshold guessing it. Aggregate **returns** pass their destination as a hidden stack argument ([ADR 0048](decisions/0048-kr16-aggregate-return-destination.md)); floating point remains deferred.
- **KR64:** LP64 placeholder; first six integer args R0–R5, first eight FP args F0–F7.

## Name mangling

Itanium `_Z` mangling is not implemented. A member symbol is emitted as `<Class>_<method>`, with `_dtor` for a destructor and `_op_` for an operator (`src/irgen/c_irgen_internal.h`); `extern "C"` is unmangled; `_ZTV`/`_ZTI`/`_ZTS` keep the Itanium spelling for the vtable, typeinfo, and name globals. An assignment operator carries its operand's value category in the symbol, `<Class>_op_eq_<kind>`, where `<kind>` is `lvalue`, `rvalue`, or `value` for the by-value operand, so a copy and a move assignment are distinct symbols and an out-of-line definition resolves to the declaration with the same kind ([ADR 0070](decisions/0070-assignment-operator-symbols.md)). When one class declares a member name at more than one parameter signature, each overload is emitted as `<Class>_<method>__<signature>` (`__const` precedes the signature for a const member), where the signature is the flattened parameter-type key ADR 0071 defines; a lone method and a const-only overload pair keep the plain spelling ([ADR 0071](decisions/0071-member-overload-symbols.md)). The grammar, substitutions, builtin codes, and operator names below are the intended contract, not the current emission.

A function or class template instance is named `<name>__<tag>` for each template parameter in declaration order, where the tag is the type's source spelling: `add__double`, `doubled__char`, `first_of__int`. Pointers use `ptr_<tag>` and arrays `array_<tag>`; a class instance uses its tag, and a non-type parameter contributes its number: `Buffer__int__4` ([ADR 0033](decisions/0033-non-type-template-parameters.md)). Instances are weak definitions, so two translation units that instantiate the same type agree ([ADR 0031](decisions/0031-function-template-instantiation.md)). The all-int instance keeps the template's own symbol. A class instance is a record whose tag is that name and whose constructors and destructor are renamed to it, so Box<int> and Box<double> are two records ([ADR 0032](decisions/0032-class-template-instantiation.md)).

## Vtables, RTTI, exceptions

- Vtable pointer at object offset 0; RTTI pointer at slot -1; virtual slots in declaration order; complete/deleting destructor slots. A slot belongs to one virtual function, identified by its name and parameter signature, so two virtual overloads of one name are two slots and a derived function with a different signature does not take the base virtual's slot. A base class's slots come first in its own declaration order, and a derived class's new virtuals follow.
- `type_info`: vtable pointer, name pointer, flags.
- Vtables and typeinfo objects are weak globals, one per class per program, so type identity holds across translation units ([ADR 0025](decisions/0025-rtti-vtable-typeinfo.md)):
  - `_ZTV<Class>` is `[typeinfo, slot 0, slot 1, ...]`. An object's vptr is `_ZTV<Class> + 4`, so slot `k` is `vptr + 4*k` and the RTTI pointer is `vptr - 4` — "slot -1".
  - `_ZTI<Class>` is `[0, _ZTS<Class>, flags, base typeinfo]`. The first word is the `type_info` vtable pointer and is zero in this subset, which has no virtual `type_info`. The fourth word is the base class's typeinfo or zero; it is the single-inheritance form `dynamic_cast` walks.
  - `_ZTS<Class>` is the source-level class name as a NUL-terminated byte array.
  - The first word of every vtable is reserved for the class's typeinfo and keeps its position even when the metadata is not emitted: a unit compiled with `-fno-rtti` clears that word to zero and omits `_ZTI`/`_ZTS` for a class that no `throw`/`catch` names. Virtual slot reads, and the vptr offset, are unchanged.
- `dynamic_cast<T*>(object)` lowers to `__krc_dynamic_cast(object, &_ZTI<T>)` unless the cast is an upcast, which needs no check; the helper returns the object pointer or null. `dynamic_cast<T&>(object)` lowers to the same call and throws `std::bad_cast` when the helper returns null, so the reference form needs the exception runtime. The operand may be a pointer, a reference, or an lvalue of a class type.
- Exception objects and landing pads ([ADR 0026](decisions/0026-exception-descriptors.md)):
  - The `.cpp_except` section is allocated read-only memory in the run image, not debug data. The linker merges the objects' sections and defines `__krc_eh_start` and `__krc_eh_end`.
  - Every function contributes a descriptor: `magic "KREH"`, function start and end, frame size, and a table of protected call sites `{start_pc, end_pc, landing_pad}`. The call's return address is the inclusive upper bound of its region.
  - `__cxa_throw(object, typeinfo, destructor)` is a naked assembly routine; the unwinder walks the saved `R7` chain using each descriptor's frame size, restores `R7`/`SP` to the frame that owns a landing pad, and enters it with the exception object pointer in `R0` and its typeinfo in `R1`.
  - The exception object carries a sixteen-byte header below it: typeinfo, destructor, the previously handled exception, and a spare word. `__cxa_allocate_exception`, `__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow`, and `__cxa_free_exception` maintain it; `__cxa_end_catch` calls the header's destructor on the exception object before releasing it, so the object is destroyed once when its handler exits. An exception that escapes a by-value handler's parameter copy constructor enters a pad that ends the old catch and calls `__krc_eh_terminate` (exit 134) rather than propagating the new exception.
  - Minimal implicit `noexcept` ([ADR 0068](decisions/0068-implicit-noexcept.md)): a destructor and a copy or move constructor are non-throwing unless declared `noexcept(false)`, so a call to one unwinds into a per-function `noexcept.pad` that calls `__krc_eh_terminate` (exit 134). A function declared `noexcept` carries the same contract, and the routing follows the specification through an indirect call when the compiler can prove the target: a `delete` that dispatches through a virtual destructor slot uses the static type's destructor, a lambda body emitted while another function is being lowered gets its own pad, and an indirect call whose callee value is a function (a cast call) or a constant global initializer naming one function uses that function's specification — a file-scope function pointer initialised with a function address is emitted as such a constant initializer. A function pointer whose declared type is `noexcept` carries the contract itself, so a call through it terminates without proving the target, and the type's contract survives assignment; a pointer whose declared type carries no contract and whose target is not statically known is not routed, because a `noexcept(false)` target may legally throw. A synthesized member destructor or global wrapper body owns the pad its own destructor calls need. A destructor that throws while the stack is unwinding terminates whatever it declared, and the by-value handler copy keeps its own terminating pad.
  - A catch clause tests `__krc_eh_matches(thrown_typeinfo, &_ZTI<T>)`, which walks the typeinfo base chain; an unmatched exception resumes at the next frame and aborts with exit status 134 when no frame handles it.
- Destructor cleanup on propagation runs through cleanup landing pads: each lexical scope that owns a destructible object gets a pad that destroys it and continues into the enclosing pad ([ADR 0027](decisions/0027-exception-cleanup.md)). There is still no personality routine.
- `-fno-exceptions` is implemented: it rejects `throw`, `try`, and `catch` with `exception handling is disabled by -fno-exceptions` and suppresses cleanup landing pads. A target whose descriptor table is invoke-only (KR216, KR232) then carries no `.cpp_except` section; KR32 still emits its per-function frame-size descriptors ([ADR 0026](decisions/0026-exception-descriptors.md)). Exception handling is enabled when the flag is absent. `-fno-rtti` is implemented: it rejects `typeid` and `dynamic_cast` with `RTTI is disabled by -fno-rtti`, and code generation clears each vtable's reserved RTTI word and omits the class typeinfo that only those constructs would name, while `throw`/`catch` matching still emits the typeinfo it names. Both flags apply per translation unit; the library subset must degrade to abort/terminate.

## Varargs, TLS, guards, static init

- Varargs are stack-passed; `float` promotes to `double`; `va_list` points at the first variadic slot.
- Static TLS in v1.0; dynamic TLS in v1.1. KR32 TP is R11; TCB layout is frozen here before codegen depends on it. KR16 has no TLS in v1.0.
- Function-local statics use `__cxa_guard_acquire`/`release`/`abort` plus a completion flag.
- Constructors use `.init_array`, walked forward by startup before `main`;
  destructors use `.fini_array` (walked backward after `main` returns) and/or
  `__cxa_atexit`; the linker provides the array bounds. A non-main translation
  unit with constructor-driven globals registers its per-TU initializer and
  destructor there; the main unit keeps the `__krc_user_main` wrapper, whose
  initializer runs after the init arrays and whose destructors run before the
  fini walk ([ADR 0088](decisions/0088-cross-tu-global-init.md)).

## Attributes and versioning

- Attribute ABI effects are defined in [attributes.md](attributes.md).
- `ABI_VERSION` is embedded in objects and the runtime; the linker rejects mismatches. ABI changes require an ADR, a version bump, and a runtime rebuild. No cross-version binary compatibility is promised.

## Freeze checklist

- [x] KR16 scalar calling convention, frame layout, and return register ([abi-kr16.md](abi-kr16.md)).
- [ ] KR16 aggregate passing, varargs, floating point, `this`, and more than three arguments.
- [ ] Itanium-like mangling grammar and examples.
- [ ] Vtable/RTTI layout, including virtual destructors.
- [x] EH descriptor encoding and landing-pad convention ([ADR 0026](decisions/0026-exception-descriptors.md)).
- [x] Cleanup landing pads for automatic objects ([ADR 0027](decisions/0027-exception-cleanup.md)).
- [ ] EH personality routine and general exception specifications; [ADR 0068](decisions/0068-implicit-noexcept.md) models only the implicit destructor and copy/move-constructor rule, an explicit `noexcept`, the declared-noexcept function-pointer type, and the terminate they imply.
- [ ] TCB/TLS layout and guard variables.
- [ ] Static initialization/destruction order.
- [ ] Attribute ABI effects per target.
- [ ] ABI version and mismatch diagnostics.

## Open items

- KR16 ABI appendix (`plan.md` §17.2 item 4).
- EH record encoding (`plan.md` §17.2 item 5).
- `printf` compatibility policy (runtime, not ABI, but affects varargs).
