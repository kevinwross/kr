# LL / SC / FENCE (KR32 §5.6 "System, Atomic") — Status & History Report

> Read-only investigation of the merged `kr` tree, reported 2026-12-13 (America/Los_Angeles).
> Scope: ISA `vm/kr32/docs/isa-v1.md` §5.6; VM, disassembler, tests, docs, and the `krc`
> compiler/assembler. No files were modified during the investigation; this report is the
> only change made.
>
> **Resolution (2026-12-14):** the compiler/assembler gap described below is closed for
> KR32 under D-061 / ADR 0079. `krc` now assembles `LL`/`SC`/`FENCE`, lowers
> `__builtin_ll`/`__builtin_sc`/`__builtin_fence` and the GCC `__atomic_*` surface,
> supports `_Atomic`/`<stdatomic.h>` and C++ `<atomic>` for 1/2/4/8-byte integers,
> 4/8-byte floating types, 4-byte pointers and trivially copyable structs and unions,
> and ships a krc-compatible `kr32/thread.hpp` copied byte-identically into the sysroot.
> The amendment also closes G-222..G-224: `std::atomic<long double>`, deleted atomic
> copy operations, class-qualified `atomic_flag` members, call-result access detection,
> and the failed-template-instantiation `Type`/`RecordInfo` leak. The original
> investigation text below is retained as history.

## 1. Verdict

| Layer | Status |
|---|---|
| ISA spec (`isa-v1.md` §5.6) | Frozen, complete |
| VM execution (`machine.cpp`) | **Fully implemented, spec-conformant** |
| Disassembler / debugger adapter | **Implemented** |
| Unit + golden tests | **Covered** |
| Assembler (`krc`) | **Implemented 2026-12-14** — LL/SC/FENCE mnemonics and opcodes (D-061) |
| Compiler builtins (`krc`) | **Implemented 2026-12-14** — LL/SC/FENCE, `__atomic_*`, `_Atomic`, `<stdatomic.h>`, `<atomic>` (D-061) |

The VM is done; the compiler-side surface is a genuine, documented gap in the merged tree —
but it is *not* a regression from lost work. See §5.

## 2. VM implementation (complete)

- **LL `0x46`** — `vm/kr32/src/core/machine.cpp:1795-1820`: effective-address check →
  `#ALIGN` if `(address&3)!=0`, RAM-range check → `#GP`, then loads the word and sets the
  per-core reservation (`reservation_valid_=true`, `reservation_address_=physical&~3U`).
- **SC `0x47`** — `vm/kr32/src/core/machine.cpp:1822-1847`: same checks; succeeds iff the
  reservation holds for the same word; writes `regs_[rd]`; always clears the reservation;
  sets only `Z=success`, leaving `N/C/V` untouched — exactly per
  `vm/kr32/docs/isa-v1.md:379-390`.
- **FENCE `0x48`** — `vm/kr32/src/core/machine.cpp:1849-1850`: deliberate no-op
  (`finish_next()`), correct for a sequentially consistent emulator.
- **Reservation invalidation** matches the spec's "cleared by any store to the reserved
  word, by SC, and by exception/interrupt delivery", plus host-side writes:
  - store to reserved word — `machine.cpp:301-302`
  - exception delivery — `machine.cpp:1125`
  - host write / bulk copy / bulk fill (debugger & host bridges) —
    `machine.cpp:727` (`note_host_write`), `:749` (`copy_memory`), `:797` (`fill_memory`)
  - core init/reset clears it — `machine.cpp:110-111, 142-143`

## 3. Disassembler, debugger, tests, docs (all consistent)

- Disassembler emits rev 1.0b destination-first text: `LL Rd,[addr]`, `SC [addr],Rs`,
  `FENCE` — `vm/kr32/src/dis/disassembler.cpp:311-317`.
- Debugger adapter maps `0x46`/`0x47` — `vm/kr32/src/adapter/kr32_adapter.cpp:494-495`.
- Tests: LL/SC success + reservation clear and fault cases —
  `vm/kr32/tests/unit/test_privilege.cpp:346, 402`; golden words `0x8C244800` /
  `0x8E244800` — `vm/kr32/tests/unit/test_golden_vectors.cpp:126-127`; disassembly text —
  `vm/kr32/tests/unit/test_disassembler.cpp:96-105`.
- Docs agree throughout: opcode map `vm/kr32/docs/isa-v1.md:190-192`; reservation semantics
  `vm/kr32/docs/KR32ProgrammersReference.md:829-835, 1101-1111`; cross-core invalidation and
  retry loops `vm/kr32/docs/devices.md:189-190`. Rev 1.0b (2026-12-13, `isa-v1.md:682`)
  changed only assembly text (stores written destination-first), not encodings or behaviour;
  merged-tree commit `5864fc5` "Make kr32 stores destination-first…" is the landing of that
  change.

## 4. History highlights (from `vm/kr32/implementation.md`, all `[x]`)

- Design: LL/SC/FENCE chosen over CAS (plan decision A11, §12.2 — "enough for spinlocks and
  refcounts; no special decoder case"); cooperative scheduler/LL-SC/IPIs in the first machine
  (D4, 2026-11-01); 4-byte alignment policy (D51).
- VM: instruction + per-core reservation state implemented (line 320); multicore
  scheduler/IPIs + LL/SC stress test (538); deterministic LL/SC spinlock runs (1196);
  cluster reservation invalidation (1503); object-assembler LL/SC/FENCE (1494-1496).
- Rev 1.0b text re-record with new `test_disassembler.cpp` (5231, 2026-12-13).

## 5. The compiler/assembler discrepancy — resolved

`implementation.md` marks compiler-side atomics done (lines 624/671, 1494-1496,
2742-2746, 2771: `__atomic_*` builtins, `<stdatomic.h>`, `_Atomic`, LL/SC read-modify-write,
`<atomic>`). **Those entries describe the old KR32 repo's built-in front end, not `krc`.**
Evidence:

1. **Merged `krc` has no atomics at all**: the `Opcode` enum in
   `krc/src/asm/kr32_encoder.h:19-75` skips 0x46/0x47/0x48; no atomic handling in frontend,
   irgen, backend, or assembler; no `__atomic_*`/`__builtin_ll` anywhere in `krc/src`.
2. **Atomics are explicitly rejected**: `krc/src/frontend/sema.cpp:617-618` errors
   `"_Atomic is not supported"` (pinned by `krc/tests/unit/test_sema.cpp:184`);
   `krc/sysroot/include/stdatomic.h` is a 4-line stub that `#error`s "not supported in
   v1.0"; `krc/tests/unit/test_target.cpp:40` pins `has_atomics=false` despite the flag
   existing in `krc/include/krc/target/target.h:70`.
3. **The old frozen `krcompiler` repo also never had atomics** (identical sema rejection),
   so nothing was lost in the merge.
4. **Adoption records the gap explicitly**: `vm/kr32/docs/adopt-krc-log.md:81-90` — krc
   rejected KR32's runtime assembly with `unsupported instruction 'LL'` and failed to compile
   `__atomic_compare_exchange_n`/`__atomic_store_n`; the adopted path therefore uses krc's
   own non-atomic runtime, a deviation recorded for the programme owner.
5. **Guest header is legacy**: `vm/kr32/include/kr32/thread.hpp:52-56` uses `__atomic_*`, but
   `vm/kr32/docs/cxx-gap-signoff.md:85-103` states it "compiles under the built-in front end
   but not under krc" and proposes it "should not be offered as a krc header until this is
   implemented." The merged VM has no built-in compiler (no `cc::` sources remain), so this
   header is currently dead weight for krc-compiled guest code.
6. **Still planned, not tracked as a gap**: `krc/plan.md:488` lists `__builtin_ll`,
   `__builtin_sc`, `__builtin_fence`, `__atomic_*` as target extensions "for the runtime" —
   unimplemented; `gaps.md` contains **no** LL/SC/FENCE/atomic row, so the register doesn't
   track it.

## 6. Summary

- **ISA + VM: done and correct.** Encodings, semantics, reservation lifecycle (word-granular,
  per-core, cleared by stores/SC/exceptions/host writes), flags, faults, disassembly, golden
  vectors, and rev 1.0b text are all implemented and mutually consistent.
- **Compiler/assembler: not done.** `krc` cannot assemble or compile LL/SC/FENCE or any
  atomic surface; the historical completion entries belong to the superseded KR32 built-in
  front end, which adoption replaced with krc's non-atomic runtime.
- **Notable observation (no action taken):** the LL/SC compiler gap is documented in prose
  (adopt log, gap sign-off, plan §6.4) but absent from `gaps.md`, and the legacy
  `thread.hpp` header still ships in the merged VM tree despite being uncompilable under krc.