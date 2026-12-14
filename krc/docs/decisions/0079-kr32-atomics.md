# 0079 — KR32 LL/SC/FENCE compiler and C11/C++ atomics

| | |
|---|---|
| Status | Accepted (amended 2026-12-14 for G-221..G-224) |
| Date | 2026-12-14 |
| Scope | KR32 assembler, IR, KR32 backend, C/C++ front ends, `krc/sysroot`, `vm/kr32/include/kr32/thread.hpp`, KR32 runtime |
| Supersedes | D-023's blanket `_Atomic` exclusion for KR32; plan §6.4's unimplemented atomics item |

## Context

The KR32 ISA and VM implemented `LL` (0x46), `SC` (0x47) and `FENCE` (0x48), and
the disassembler and VM tests covered their semantics. The compiler side did not
exist: `krc` could not assemble the three opcodes, had no `__builtin_ll` /
`__builtin_sc` / `__builtin_fence` or `__atomic_*` builtins, rejected `_Atomic`,
and `<stdatomic.h>` was an `#error` stub. `vm/kr32/include/kr32/thread.hpp`
therefore could not compile under `krc`, and the compiler-side completion claims in
the old KR32 implementation log belonged to the superseded built-in front end. The
gap was also absent from `gaps.md`.

`krc` flattens namespaces. The legacy `thread.hpp` defined both `kr32::thread` and
`std::thread` plus duplicate `this_thread::sleep_for/until` wrappers, so it could
not compile even with atomics present; a krc-compatible copy keeps the `kr32`
surface and relies on flattening for qualified `std::` spellings.

## Decision

1. **Assembly.** `krc` assembles `LL Rd,[addr]` (0x46), `SC [addr],Rs` (0x47; the
   value source is encoded in `Rd`) and `FENCE` (0x48, word `0x9000_0000`), reusing
   the load/store memory-operand, extension-word and relocation paths.
2. **IR.** New target intrinsics spell the raw operations (`LoadLinked`,
   `StoreConditional`, `Fence`), the seq_cst atomic operations (`AtomicLoad`,
   `AtomicStore`, `AtomicExchange`, `AtomicCompareExchange`, `AtomicFetch*`), the
   runtime lock (`AtomicLock`, `AtomicUnlock`) and the KR32 syscall builtin
   (`Syscall`). All memory orders are accepted and implemented as sequentially
   consistent; the VM is sequentially consistent and `FENCE` is a no-op there.
   Weak compare-exchange is implemented with the strong retrying loop; expected is
   written through on value mismatch.
3. **Lowering.** 1-, 2- and 4-byte integers and 4-byte pointers use the KR32 word
   LL/SC loop directly, with subword masks for 1/2-byte read-modify-write. 4-byte
   `float` uses a bitcast + LL/SC path. 8-byte integers and `double`/`long double`
   use the runtime hash-lock table (`__krc_atomic_lock`/`__krc_atomic_unlock`) around
   ordinary loads, stores, i64 arithmetic and compare/expected writeback; they are
   reported not lock-free. The lock table is shared from `libkrcrt` and hashed by
   object address. Lock/unlock are treated as calls by the KR32 register allocator
   so values live across them are protected.
   A trivially copyable struct or union is an atomic byte image: load, store,
   exchange and compare-exchange lower to the runtime byte helpers
   (`__krc_atomic_load_bytes`, `__krc_atomic_store_bytes`,
   `__krc_atomic_exchange_bytes`, `__krc_atomic_compare_exchange_bytes`) under the
   same hash lock. The helpers copy or compare the object's true size, which is the
   Sema size including trailing padding; compare-exchange compares the whole
   representation and writes the observed image through `expected` on mismatch.
   A union's IR type is one array field spanning the union's size with its strictest
   alignment (`map_record`), because member access addresses each member through
   Sema's byte offset and a union member may be the whole object. That keeps an
   enclosing struct's IR layout in step with Sema without changing the backend.
4. **Language surface.** `_Atomic` qualification and `_Atomic(type)` are accepted
   on KR32 only; KR216/KR232 keep a named rejection. Supported value types are
   1/2/4/8-byte integers, 4/8-byte floating types, pointers, and trivially copyable
   structs and unions; a record with a user-declared destructor, copy/move
   constructor or assignment operator is not trivially copyable and is rejected.
   `__builtin_ll/sc/fence`, the GCC `__atomic_*` builtins and
   `__builtin_kr32_syscall` are wired in both Sema and IRGen. `stdatomic.h` defines
   the C11 typedefs/macros for the supported types; C++ `<atomic>` provides
   `std::atomic`, `std::atomic_flag`, memory orders, load/store/exchange/CAS/fetch
   operations, aliases, C++ non-member free functions and `atomic_flag` helpers.
   `ATOMIC_*_LOCK_FREE` macros are defined in both headers. A translation unit
   includes either `<atomic>` or `<stdatomic.h>`: the flattened names are
   structurally different types, so each header emits a clear error if the other
   was included first.
   The `<atomic>` primary template is the aggregate/enum instance (load, store,
   exchange, compare-exchange, value assignment and conversion to `T`, no fetch
   family); explicit specializations cover `bool`, every integral type, `float`,
   `double` and `long double`; a partial specialization `atomic<T*>` covers every
   pointer type and adds the pointer fetch operations. `atomic_is_lock_free` is
   true only for the 1/2/4-byte integer, pointer and `float` instances and false
   for 8-byte integers, `double`, `long double` and every aggregate. Copy
   construction and copy assignment are deleted; a value constructor and value
   assignment are selected over them by overload ranking. `atomic_flag` members
   carry class-qualified symbols (`atomic_flag__test`, `atomic_flag__test_and_set`,
   `atomic_flag__clear`) while the free helpers keep their own names, so the two
   sets cannot collide and emission order does not matter.
5. **thread.hpp.** The shipped `krc/sysroot/kr32/include/kr32/thread.hpp` and
   `vm/kr32/include/kr32/thread.hpp` are byte-identical krc-compatible copies with
   the `kr32` surface, the duplicate `std` block and duplicate `this_thread::sleep`
   wrappers removed. Qualified `std::thread`, `std::mutex`, `std::this_thread` and
   `std::atomic_int` resolve through flattening; `std::thread::id` and
   `std::thread::hardware_concurrency` do not.
6. **Atomic access detection.** The pointee type of a call result, not the callee's
   spelling, decides atomicity. IRGen resolves the return type of a call through a
   function pointer, a member call on a call-result base, an overloaded member
   selected by constness, and a reference-to-pointer (`T*&`) return before choosing
   an atomic or a plain load/store. A plain pointer result stays an ordinary load
   or store.
7. **Template matching for atomics.** Full class-template specializations match by
   the type their argument resolves to (so `size_t` selects `atomic<unsigned long>`)
   and partial specializations whose arguments spell a pattern match structurally
   (`atomic<T*>` binds the pointee). Conversion operators derive their return type
   from the name after `operator`, including a template parameter resolved in the
   instance. Deleted copy constructors and assignments are diagnosed through the
   same constructor/assignment selection that ranks the value forms.
8. **Failed-instantiation teardown.** A record can be created in a function or block
   scope (a local template instantiation); when that scope is popped, the tag symbol
   no longer exists for a scope walk to find. Code generation's cycle break walks
   every live record from `record_infos_`, and `Sema::~Sema` clears every record's
   members, methods and base so a failed instantiation's `Type`/`RecordInfo` graph
   is released whether or not code generation ran.

## Consequences and limits

- Supported `_Atomic`/`__atomic_*`/`std::atomic` types: 1-, 2-, 4- and 8-byte
  integers, 4- and 8-byte floating types, pointers, and trivially copyable structs
  and unions. An aggregate atomic has load, store, exchange and compare-exchange
  only; the fetch operations are rejected because the representation has no
  arithmetic operation.
- `atomic_is_lock_free` is true for 1/2/4-byte integers, pointers and 4-byte float;
  false for 8-byte integers, `double`, `long double` and every aggregate. An
  aggregate atomic holds the runtime hash lock whatever its width, so a four-byte
  `_Atomic struct` is not lock-free.
- An aggregate compare-exchange compares the full object representation, padding
  included, as GCC's libatomic does; a struct with padding is therefore not
  guaranteed to compare equal to a bytewise-different image of the same member
  values. The aggregate path copies bytes through a temporary, so padding bytes are
  not normalised.
- Atomicity detection covers declared bindings, members, pointer returns,
  reference returns, function-pointer calls, call-result member bases, overloaded
  members and reference-to-pointer returns. A call that cannot be resolved to a
  return type still falls back to a plain access; that is a conservative limit of
  the resolver, not a lowering change.
- C++ `<atomic>` deviations that remain: `char8_t`, `char16_t` and `char32_t`
  instances are not provided (their lock-free macros are 0); weak compare-exchange
  behaves strongly (a stronger guarantee than the standard requires); the free
  `atomic_*` templates require an explicit or deduced `T` and are not constrained
  with `enable_if`; aggregate `std::atomic` instances do not provide the pointer
  fetch family (nor does the standard).
- The headers' single-line macros are a preprocessor limitation (no backslash-newline
  splicing), not an atomic restriction.
- No ISA, VM, object-format or ABI change: the opcodes already existed and LL/SC
  remains word-granular and RAM-only. The aggregate helpers are new runtime entry
  points in `libkrcrt`; the union IR layout is hidden behind Sema's byte offsets.

## Evidence

- `krc/src/asm/kr32_{encoder.h,assembler.cpp}`, `krc/src/ir/ir.{h,cpp}`,
  `krc/src/backend/kr32_backend.cpp`, `krc/src/frontend/{parser,sema}.cpp`,
  `krc/src/irgen/c_irgen*.cpp`, `krc/sysroot/include/{stdatomic.h,atomic}`,
  `krc/targets/kr32/runtime/libc.c`, `krc/sysroot/kr32/include/kr32/thread.hpp`.
- Executed rows: `krc_asm_kr32_atomics`, `krc_run_kr32_atomics`, the `atomic_*`
  C/C++ link/run pairs including `atomic_aggregate`, `cxx_atomic_aggregate` and
  `cxx_atomic_long_double`, the compile-negative atomic rows
  (`krc_cxx_atomic_copy_ctor_deleted`, `krc_cxx_atomic_copy_assign_deleted`,
  `krc_cxx_atomic_aggregate_copy_*_deleted`,
  `krc_c_atomic_aggregate_fetch_rejected`,
  `krc_cxx_atomic_nontrivial_aggregate_rejected`), and the `krc` unit suites;
  rows and counts are in `migration.md` §7.2. The atomics gaps are G-220..G-224.
- Aggregate atomic lowering and detection cases are pinned in
  `krc/tests/unit/test_irgen.cpp` ("KR32 supports aggregate atomic value types
  and rejects non-trivial ones", "Atomic access follows function pointers,
  call-result bases and overloaded returns") and the header/specification
  surface in `krc/tests/unit/test_sema.cpp`.
- G-224 leak evidence: the sanitize (`linux-sanitize`) unit run is 660/660 with
  no leak report. Reverting the teardown to clear only record members and to walk
  live scopes reproduces `AddressSanitizer: 139244 byte(s) leaked in 810
  allocation(s)` through `instantiate_class_template` for
  `std::atomic<Owned>`; the teardown in decision 8 removes it.
