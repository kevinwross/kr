# 0079 — KR32 LL/SC/FENCE compiler and C11/C++ atomics

| | |
|---|---|
| Status | Accepted |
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
4. **Language surface.** `_Atomic` qualification and `_Atomic(type)` are accepted
   for supported scalar/pointer types on KR32 only; KR216/KR232 keep a named
   rejection. `__builtin_ll/sc/fence`, the GCC `__atomic_*` builtins and
   `__builtin_kr32_syscall` are wired in both Sema and IRGen. `stdatomic.h` defines
   the C11 typedefs/macros for the supported types; C++ `<atomic>` provides
   `std::atomic`, `std::atomic_flag`, memory orders, load/store/exchange/CAS/fetch
   operations, aliases, C++ non-member free functions and `atomic_flag` helpers.
   `ATOMIC_*_LOCK_FREE` macros are defined in both headers. A translation unit
   includes either `<atomic>` or `<stdatomic.h>`: the flattened names are
   structurally different types, so each header emits a clear error if the other
   was included first.
5. **thread.hpp.** The shipped `krc/sysroot/kr32/include/kr32/thread.hpp` and
   `vm/kr32/include/kr32/thread.hpp` are byte-identical krc-compatible copies with
   the `kr32` surface, the duplicate `std` block and duplicate `this_thread::sleep`
   wrappers removed. Qualified `std::thread`, `std::mutex`, `std::this_thread` and
   `std::atomic_int` resolve through flattening; `std::thread::id` and
   `std::thread::hardware_concurrency` do not.

## Consequences and limits

- Supported `_Atomic`/`__atomic_*`/`std::atomic` types: 1-, 2-, 4- and 8-byte
  integers, 4- and 8-byte floating types, and 4-byte pointers. Aggregate atomic
  objects (`_Atomic struct`) remain rejected with a clear diagnostic; they would
  need byte-copy/compare lowering and aggregate ABI work.
- `atomic_is_lock_free` is true for 1/2/4-byte integers, pointers and 4-byte float;
  false for 8-byte integers and `double`/`long double`. `long double` is 8 bytes on
  KR32 and has no separate C++ `std::atomic<long double>` specialization.
- Atomicity is recovered from declared bindings, members, pointer returns and
  reference returns; calls through function pointers and call-result member bases
  are not resolved and can lower non-atomically. This is a conservative detection
  limit, not a lowering change.
- C++ `std::atomic<T>` copy construction is not deleted (krc's overload resolution
  selects a deleted copy constructor); copying an atomic object is therefore not
  the standard non-copyable contract. `std::atomic<long double>` is absent because
  krc cannot match a multi-word full specialization; `long double` is 8 bytes on
  KR32, so `atomic<double>` is the available 8-byte floating type. `atomic_flag`
  members and the free helpers share a mangled symbol because of the class-member
  mangling; the member is emitted first, so both spellings work, but emission order
  is load-bearing. These C++ deviations are recorded as G-222.
- The headers' single-line macros are a preprocessor limitation (no backslash-newline
  splicing), not an atomic restriction.
- No ISA, VM, object-format or ABI change: the opcodes already existed and LL/SC
  remains word-granular and RAM-only.

## Evidence

- `krc/src/asm/kr32_{encoder.h,assembler.cpp}`, `krc/src/ir/ir.{h,cpp}`,
  `krc/src/backend/kr32_backend.cpp`, `krc/src/frontend/{parser,sema}.cpp`,
  `krc/src/irgen/c_irgen*.cpp`, `krc/sysroot/include/{stdatomic.h,atomic}`,
  `krc/sysroot/kr32/include/kr32/thread.hpp`.
- Executed rows: `krc_asm_kr32_atomics`, `krc_run_kr32_atomics`, the `atomic_*`
  C/C++ link/run pairs, and the `krc` unit suites; rows and counts are in
  `migration.md` §7.2. The atomics gap is tracked as G-220; aggregate atomics are
  G-221.
