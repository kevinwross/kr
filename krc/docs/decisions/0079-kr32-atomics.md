# 0079 — KR32 LL/SC/FENCE compiler and C11/C++ atomics

| | |
|---|---|
| Status | Accepted (amended 2026-12-14 for G-221..G-224 and the P8 limits reassessment) |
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
   same hash lock. Load, store and exchange copy the complete image (the object's
   Sema size, padding included). Compare-exchange compares value bits only:
   IRGen derives a compare mask from Sema's member layout (whole-byte padding,
   bit-field padding and a union's trailing alignment padding are cleared) and
   passes it to
   `__krc_atomic_compare_exchange_bytes(object, expected, desired, compare, size)`.
   On a match the whole desired image is copied; on a mismatch the whole observed
   image is written through `expected`. A union has no active-member tag, so its
   mask covers the bytes up to its widest member and ignores only trailing
   alignment padding; union interior bytes are compared conservatively.
   A union's IR type is one array field spanning the union's size with its strictest
   alignment (`map_record`), because member access addresses each member through
   Sema's byte offset and a union member may be the whole object. That keeps an
   enclosing struct's IR layout in step with Sema without changing the backend.
4. **Language surface.** `_Atomic` qualification and `_Atomic(type)` are accepted
   on KR32 only; KR216/KR232 keep a named rejection. Supported value types are
   1/2/4/8-byte integers, 4/8-byte floating types, pointers, and trivially copyable
   structs and unions. The trivial-copyability test follows the standard's shape:
   every base and member must be trivially copyable; the destructor must not be
   user-provided (a defaulted destructor is allowed, a deleted one is rejected
   conservatively); and a same-record copy or move constructor or assignment that
   is user-provided makes the record non-trivial. Converting members -- a
   constructor taking another record or a scalar, `operator=(int)` or
   `operator=(const Other&)` -- leave the implicit copy operations trivial and
   are allowed; defaulted and deleted same-record copy/move members are allowed
   (the defaulted one is trivial with trivial bases and members; the deleted one
   is not eligible). A constructor whose first parameter is this record, with
   every remaining parameter defaulted, is treated as the copy/move form; a
   second required parameter makes it converting. Parameter identity is the
   resolved record, so a class-template instance's rewritten constructor name
   still matches that instance.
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
   or store. Sema also caches every call expression's result type while analysing
   it, and IRGen asks that cache first: a call through a local functor's
   `operator()` (or another analysed callee shape the shape-based resolver cannot
   name) therefore resolves to its real return type. The shape-based resolution
   remains for call nodes Sema did not analyse, and an expression whose type is
   still unknown keeps the plain fallback.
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
- An aggregate compare-exchange compares value bits only and ignores whole-byte
  padding, bit-field padding and a union's trailing alignment padding (the
  C++20/P0528 rule, implemented for the C++17 target too). Limits of the mask:
  a union has no active-member tag, so bytes up to its widest member are compared
  conservatively; padding bits inside a scalar member's storage (for example a
  `bool`'s high bits or an enum's unused bits) are compared as part of that
  scalar. Load, store and exchange copy the full image without normalising
  padding, and a failed compare-exchange writes the full observed image through
  `expected`.
- Atomicity detection covers declared bindings, members, pointer returns,
  reference returns, function-pointer calls, call-result member bases, overloaded
  members, reference-to-pointer returns and calls through a local functor's
  `operator()` (resolved from Sema's cached call result type). The shape-based
  resolver remains for call nodes Sema did not analyse, and an expression whose
  type cannot be determined still falls back to a plain access; that is a
  conservative resolver limit, not a lowering change. Two cases remain on that
  fallback: pointer casts are resolved from the operand's declared type, so
  casting atomic qualification away keeps the access atomic and casting it on
  (`*(_Atomic int *)plain`) leaves the access plain; and a pointer expression
  that is neither an lvalue, a call nor a cached type (for example an assignment
  expression used directly as a dereference operand) stays plain.
- Trivial-copyability acceptance for aggregates: converting constructors and
  assignments (`C(const Other&)`, `operator=(int)`) and defaulted or deleted
  same-record copy/move members are allowed; user-provided same-record copy/move
  constructors and assignments are rejected, as are user-provided or deleted
  destructors. A constructor with a same-record first parameter is treated as a
  copy/move form when every other parameter is defaulted (so a second required
  parameter makes it converting); a by-value same-record first parameter is
  treated as a copy form conservatively, and a deleted destructor is rejected
  conservatively. Template-instance members are checked against the resolved
  instance record.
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
  points in `libkrcrt`; `__krc_atomic_compare_exchange_bytes` takes the compare
  mask as a fourth pointer argument before the size. That is an internal pairing
  between generated code and the staged runtime, not an object-format change; the
  union IR layout is hidden behind Sema's byte offsets.

## Evidence

- `krc/src/asm/kr32_{encoder.h,assembler.cpp}`, `krc/src/ir/ir.{h,cpp}`,
  `krc/src/backend/kr32_backend.cpp`, `krc/src/frontend/{parser,sema}.cpp`,
  `krc/src/irgen/c_irgen*.cpp`, `krc/sysroot/include/{stdatomic.h,atomic}`,
  `krc/targets/kr32/runtime/libc.c`, `krc/sysroot/kr32/include/kr32/thread.hpp`.
- Executed rows: `krc_asm_kr32_atomics`, `krc_run_kr32_atomics`, the `atomic_*`
  C/C++ link/run pairs including `atomic_aggregate`, `atomic_padding`,
  `cxx_atomic_aggregate` and `cxx_atomic_long_double`, the compile-negative atomic
  rows (`krc_cxx_atomic_copy_ctor_deleted`, `krc_cxx_atomic_copy_assign_deleted`,
  `krc_cxx_atomic_aggregate_copy_*_deleted`,
  `krc_c_atomic_aggregate_fetch_rejected`,
  `krc_cxx_atomic_nontrivial_aggregate_rejected`,
  `krc_cxx_atomic_user_copy_rejected`), and the `krc` unit suites; rows and
  counts are in `migration.md` §7.2. The atomics gaps are G-220..G-224.
- Aggregate atomic lowering, compare-mask, trivial-copyability and detection cases
  are pinned in `krc/tests/unit/test_irgen.cpp` ("KR32 supports aggregate atomic
  value types and rejects non-trivial ones", "Aggregate compare-exchange compares
  value bits and ignores padding bits", "Atomic access follows function pointers,
  call-result bases and overloaded returns" including the `Functor` read/write)
  and `krc/tests/unit/test_sema.cpp` (the converting/defaulted/deleted/recursive
  trivial-copyability cases). The runtime compare policy is exercised by
  `atomic_padding.c` and the padded `cxx_atomic_aggregate.cpp` cases.
- Current verification: `krc_tests` 668/668 (8132 assertions); all 41 atomic CTest
  rows; broad record/member/aggregate/call/conversion/template set 380/380; full
  Windows Debug suite 1388/1388; sanitize (`linux-sanitize`) unit 668/668 and
  atomic + `record_return_member` rows 45/45 with no leak report.
- G-224 leak evidence: at the G-224 revision the sanitize (`linux-sanitize`) unit
  run was 660/660 with no leak report. Reverting the teardown to clear only record
  members and to walk live scopes reproduces
  `AddressSanitizer: 139244 byte(s) leaked in 810 allocation(s)` through
  `instantiate_class_template` for `std::atomic<Owned>`; the teardown in decision
  8 removes it, and the current sanitize unit run passes with the mask and
  trivial-copyability additions included.
