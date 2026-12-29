# KR232 ABI

**Status:** Draft, accepted with ADR 0057 on 2026-11-22 and frozen at the M3 close.
The data model, register roles, calling convention, frame layout and aggregate
rules are fixed by `kr232-plan.md` 0.18 (§2, §5) and `kr232-isa.md` 0.4, and
recorded in [ADR 0057](decisions/0057-kr232-target-profile.md). The container is
[ADR 0058](decisions/0058-kr232-image-container.md). C++ exception handling is
fixed by [ADR 0065](decisions/0065-kr232-exceptions.md)
([D-054](../plan.md#appendix-a--decision-log)), which lands with the kr232 plan's
M6. Where this appendix and the plan disagree, the plan is the authority until
the freeze.

## Data model

| Type | Size | Alignment | Notes |
|---|---:|---:|---|
| `char`, `signed char`, `unsigned char` | 1 | 1 | plain `char` is signed; `char_unsigned` false |
| `short` | 2 | 2 | |
| `int` | 4 | 4 | `INT_MAX` is 2147483647 |
| `long` | 4 | 4 | 32-bit, same as `int` |
| `long long` | — | — | **does not exist**; `long_long_bits` is 0 and the front end rejects the type |
| pointer, reference, member pointer | 4 | 4 | 4 GiB address space |
| `float` | 8 | 8 | IEEE binary64; kr232 has one floating-point format |
| `double` | 8 | 8 | IEEE binary64 |
| `long double` | 8 | 8 | alias for `double` |
| `size_t`, `ptrdiff_t` | 4 | 4 | 32-bit |
| `intmax_t`, `uintmax_t` | 4 | 4 | follows from the absent 64-bit type |
| `wchar_t` | 4 | 4 | |
| `char16_t` / `char32_t` | 2 / 4 | 2 / 4 | |
| record | sum of fields, rounded to 4 | 4 | no packing beyond the declared storage units |
| array | element size × count | element alignment | |

The model is `DataModel::Ilp32` with four target values overridden:
`long_long_bits` 0, `intmax_bits` 32, `long_double_bits` 64, and `float_bits` 64. The
descriptor is the normative source; the compiler derives `sizeof`, `_Alignof`,
`INT_MAX` and `PTRDIFF_MAX` from it.

There is one floating-point format. `float` and `double` are both binary64, so a
`float` value is stored and computed as eight bytes and no widening or rounding
step exists; `FLT_MANT_DIG` is 53 for both. The ISA's `FLDS`/`FSTS` conversion
forms are unused by the 1.x compiler.

There is no 64-bit integer type on this target. `long long`, `__int64` and
anything that needs one are a diagnostic, not a pair of registers.

## Registers

| Register | Role |
|---|---|
| `R0` | constant 0; reads as 0, writes are discarded |
| `R1` | constant 1; reads as 1, writes are discarded |
| `R2` | argument 0; result |
| `R3` | argument 1 |
| `R4` | argument 2 |
| `R5` | argument 3 |
| `R6` | scratch; aggregate-return destination, loaded just before `CALL` |
| `R7` | scratch; address/relaxation register, indirect-call target, and the `SYS` call number |
| `R8` | callee-saved general register |
| `R9` | callee-saved general register |
| `R10` | callee-saved general register; `this` travels as argument 0 |
| `R11` | flags: Z, N, C, V, I, T, K; `K` and `I` are hardware-owned |
| `R12` | callee-saved general register |
| `R13` | frame pointer (`FP`) |
| `R14` | program counter (`PC`) |
| `R15` | stack pointer (`SP`), full-descending, 4-byte aligned, 8 recommended |

The allocator uses R8, R9, R10 and R12 as long-range callee-saved homes, charged
by a weighted profitability model (save/restore plus the frame slot), and R2/R4/R5
as caller-saved homes. A caller home may span ordinary blocks when CFG liveness
proves no fixed write reaches a live value, and is spilled to its existing frame
slot around a call when that pair is cheaper than a callee colour. R3 is the
second-operand scratch and R6/R7 are the value and address scratches. A member
function's `this` is its first integer argument, in R2, so no register is reserved
for it. Callee-saved registers are R8, R9, R10 and R12.

K and I are not ordinary flag bits. Only trap entry sets K, only `IRET` clears
it, and only `EI`/`DI` change I; no ordinary instruction or register write
touches either (ISA §2.2, §15.29). Code generation must therefore never treat R11
as a value it can restore: saving and restoring R11 preserves K by construction,
and writing it cannot escalate privilege.

The hardware trap-frame pointer lives in a fixed kernel-RAM word at `0x140`, not
in a register. A trap pushes a 24-byte frame `{previous cell, user R12, faulting
PC, flags, saved SP, padding}`; `IRET` reads the cell and restores R12 as well as
the control state. This has nothing to do with C++ exceptions. The frame does not
save F0–F3, so a handler that uses floating point saves them itself.

At the user-mode `SYSCALL` boundary the C ABI's callee-saved set is preserved: the
kernel handler saves and restores R8–R10 itself, the hardware trap frame saves
R12, and the sample kernel does not touch FP, SP or F0–F3. R2–R7 are caller-saved.
The C-callable stubs in `targets/kr232/runtime/syscall.s` and `syscall6.s` also
save R8–R10 as a boundary defense. A future kernel that uses more registers must
preserve the same set.

## Calling convention

1. The caller passes `this` as argument 0, in R2. No register is set aside for it.
2. Integer and pointer arguments go in R2, R3, R4, R5 in order. A further
   argument is pushed, ordered so that argument 5 sits at `FP + 8`: the return
   address occupies `FP + 4` and the saved FP `FP`, and each later argument sits
   at the next higher address.
3. Floating-point arguments go in F0, F1, F2, F3 in order. A further one is
   pushed in an eight-byte slot at the next stack argument position. The two
   argument files are independent, so a function may take four integers and four
   doubles without conflict.
4. A direct call is `call rel16`, widened to `ld r7,#symbol; call r7` when the
   target is out of range. An indirect call materialises the target in R7 and uses
   `call r7`; the ISA's register call pushes the return address.
5. The prologue is `ENTER #frame, #mask`; the epilogue is `LEAVE #mask; RET`, and
   a tail call is `LEAVE #mask; JMP target`. A leaf with no locals and no saved
   registers may use `push fp; mov fp, sp` and `pop fp; ret`.
6. The result is in R2 for a scalar or pointer, in F0 for floating point, and for
   a memory-class aggregate through the destination the caller loaded into R6.
7. Caller-saved: R2–R7 and F0–F3. Callee-saved: R8, R9, R10, R12, FP and SP.
   Flags are not preserved.
8. SP is 4-byte aligned and SHOULD be 8-byte aligned at a call, so an 8-byte
   `double` pushed for a variadic call stays aligned (ISA §15.38).

FP is mandatory in every function: there is no omit-frame-pointer mode, because
the unwinder and the debugger both read `[FP]`.

## Frame layout

```text
        higher addresses
   +----------------------+
   | caller's frame       |
   +----------------------+
   | arg 5                |  <- FP + 8      first stack argument
   | arg 6                |  <- FP + 12
   +----------------------+
   | return address       |  <- FP + 4      pushed by CALL
   +----------------------+
   | saved caller FP      |  <- FP
   +----------------------+
   | saved R9             |  (push order follows the mask)
   | locals, spills       |
   | outgoing arguments   |
   +----------------------+  <- SP
        lower addresses
```

`ENTER` saves FP, points FP at the saved slot, pushes the mask and subtracts the
frame size; `LEAVE` restores SP from FP, pops the mask and the saved FP, and
leaves the return address on top of the stack for `RET` or a tail-call `JMP`. The
mask is the same immediate in both, bits 13–15 are illegal in it, and the frame
size is a multiple of 4. Locals are at negative offsets from FP, which is why the
debugger's frame record is `frame = 0` with the return PC at `FP + 4`.

## Aggregate parameters and returns

`aggregate_rules` is `MemoryOnly`: every aggregate is memory class whatever its
size, and no size threshold classifies one.

A by-value aggregate argument travels as a hidden pointer that names the
parameter object and consumes one integer argument word — R2–R5 in order, or a
stack slot past the fourth. The caller builds that object once: an lvalue
argument is copy-constructed into it (nested copy constructors included) and a
prvalue is materialised into it directly, as C++17 elision requires
([ADR 0066](decisions/0066-by-value-aggregate-argument-ownership.md)). The callee
owns the object for its whole body, works on it in place, and calls its
destructor at exit, normal or during unwinding; the caller's source object is
untouched. The object itself is built **size-exactly**: whole 4-byte words, then
a 2-byte halfword and a byte for the tail. A three-`char` record must move three
bytes, not four — the defect ADR 0046 records for the existing backends is the
reason this sentence exists.

An aggregate return destination is loaded into R6 by the caller **after**
argument evaluation, so an argument that itself returns an aggregate cannot
overwrite it, and R2–R5 stay argument registers. The callee copies the result to
that address, again size-exactly. R6 is ordinary caller-saved scratch at all
other times.

## Variadic calls

A variadic or unprototyped call passes every argument in an **eight-byte**
stack slot, whatever its type, the first at `FP + 8` and the argument at index
*i* at `FP + 8 + 8i`. The caller keeps SP 8-byte aligned, and the hidden
aggregate pointer occupies a slot like any other argument.

`va_list` is a plain `char *` at the current slot (ADR 0059), `va_start` yields
`FP + 8 + 8 x named`, and `va_arg(ap, T)` reads `T` from the low bytes of the
slot and advances the pointer by eight. An `int` therefore occupies the low four
bytes of its slot and a `double` all eight, which is why a mixed call needs no
type tag: the callee reads each argument at the width its own code names. The
definitions live in `sysroot/kr232/include/stdarg.h`.

## Function pointers and virtual calls

A function value is its 32-bit address. A virtual call is `ld r7,[r10]`;
`ld r7,[r7+4k]`; `call r7` — eight bytes for slot 0, twelve when the displacement
needs its own word.

## Vtables, typeinfo and RTTI

The layout is ADR 0025's, scaled to four-byte words:

| Object | Layout |
|---|---|
| vptr | first word of a polymorphic object; 4 bytes |
| `_ZTV<C>` | weak global: `[typeinfo address, virtual slot 0, virtual slot 1, …]` |
| vptr value | `_ZTV<C> + 4`, so slot *k* is `vptr + 4k` and the typeinfo is at `vptr - 4` |
| `_ZTI<C>` | weak global: `[0, name address, flags, base typeinfo address]`, four words |
| `_ZTS<C>` | NUL-terminated class name |

The slot at `vptr - 4` is **reserved from the start**. A vtable keeps that word
in place whether or not the class's `_ZTI` is emitted, because moving every
virtual slot later would invalidate existing images and their goldens (plan
§2.8, §13).

`typeid` on a polymorphic operand is a load from `vptr - 4`. A unit compiled with
`-fno-rtti` clears that word to zero and omits `_ZTI`/`_ZTS` for a class that no
`throw`/`catch` names; `throw`/`catch` matching still emits the typeinfo it names.
The full runtime, `targets/kr232/runtime/libc_full.c`, provides
`__krc_dynamic_cast` together with `malloc`, `free` and `atexit`, so a program
that uses `dynamic_cast` links and runs against it. The minimal `libc.c` runtime
does not provide the helper; a program linked against that one fails with the
symbol named.

## Exception handling

C++ exceptions use the `.cpp_except` table-driven design of
[ADR 0026](decisions/0026-exception-descriptors.md). The record shape, the
landing-pad entry registers and the terminate status below are fixed for KR232
by [ADR 0065](decisions/0065-kr232-exceptions.md)
([D-054](../plan.md#appendix-a--decision-log)). The unwinder walks the `[FP]`
frame chain; the `R12` exception frame pointer is the hardware trap chain and
takes no part in C++ exception handling.

**Descriptor.** `.cpp_except` is an allocated, read-only section of the object
and of the run image. The linker merges every object's section by name, defines
`__krc_eh_start` and `__krc_eh_end` around the merged bytes, and keeps the
section when section GC runs.

Fields are 32-bit little-endian words, 4-byte aligned; every address is
absolute and the linker patches it. A descriptor is four header words followed
by three words per region:

| Offset | Field |
|---|---|
| 0 | magic `0x48453233` ("32EH") |
| 4 | `func_start` — first byte of the function |
| 8 | `func_end` — first byte after the function |
| 12 | `region_count` |
| 16 | `region_count` × { `start_pc`, `end_pc`, `landing_pad` } |

A record is therefore `16 + 12 × region_count` bytes.

A descriptor is emitted for every function that contains an `invoke`, and for no
other function: the record names protected call sites, and a function with no
`invoke` has none. `start_pc` is the first instruction of the `invoke`, `end_pc`
is inclusive and is the return address the call leaves, and `landing_pad` is the
address the unwinder enters for that site; a lookup matches when
`start_pc ≤ pc ≤ end_pc`.

The record has no `frame_size` field, unlike KR32's and KR216's. The fixed
`[FP]`/`[FP+4]` chain steps a frame without one, and the pad restores SP from
emitted code (below), so the table stores neither a frame size nor a pad stack
pointer.

**Landing-pad entry.** The unwinder sets FP to the frame that owns the pad and
enters it with the exception object in **R2** — the object pointer,
`header + 16` — and its typeinfo in **R3**. KR32's R0/R1 entry is not available
here: R0 and R1 read as constants on this target.

The pad's first instructions restore the stack pointer, before any instruction
that can call, to the value `ENTER` left when it allocated the frame:

```text
SP = FP − (frame_size + 4 × popcount(ENTER mask))
```

The backend computes the frame size and the `ENTER` mask for its own frame
layout, so the restore is emitted code, not a descriptor field; one encoding is
`ld rX, #-(delta)` then `add r15, r13, rX`. The pad then copies R2 and R3 into
the 8-byte EH scratch slot that its prologue reserves. Only a function with a
landing pad carries the slot; every other function keeps its existing frame.

**Exception object header.** The exception object is preceded by a 16-byte
header, so the object pointer — including the entry register R2 — is
`header + 16`:

| Offset from header | Word |
|---|---|
| 0 | `typeinfo` |
| 4 | `destructor` |
| 8 | previous exception |
| 12 | spare |

`targets/kr232/runtime/libc_full.c` provides the allocation and bookkeeping
helpers for the header: `__cxa_allocate_exception`, `__cxa_free_exception`,
`__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow` and `__krc_eh_matches`.
A catch clause matches through `__krc_eh_matches(thrown_typeinfo, &_ZTI<T>)`,
which walks the single-inheritance typeinfo chain. When the handler exits,
`__cxa_end_catch` calls the header's destructor with `header + 16` before
releasing the object, so the exception object is destroyed exactly once at the
end of its catch body (C++ [except.ctor]); a throw or rethrow out of a handler
leaves the destructor to the handler that finally exits. A by-value handler
whose parameter copy constructor throws before the handler body runs enters a
compiler-generated pad that ends the old catch and calls
`__krc_eh_terminate`, which exits with status 134.

Minimal implicit `noexcept` ([ADR 0068](decisions/0068-implicit-noexcept.md)): a
destructor and a copy or move constructor are non-throwing unless declared
`noexcept(false)`, so a call to one unwinds into a per-function pad that calls
`__krc_eh_terminate` and exits 134. That pad is an ordinary landing-pad region, so
a function whose only exception-relevant call is such a destructor carries the
descriptor and the EH scratch slot described above. A function declared `noexcept`
carries the same contract. A destructor that throws while the stack is unwinding
terminates whatever it declared. The route follows the contract through an
indirect call when the compiler can prove the target: a `delete` that dispatches
through a virtual destructor slot uses the static type's destructor, a lambda
body emitted while another function is being lowered carries its own pad, and an
indirect call whose callee value is a function or a constant global initializer
naming one function uses that function's specification. A synthesized member
destructor or global wrapper body owns the pad its destructor calls need. A call
through a function pointer whose target is not statically known is not routed,
because a `noexcept(false)` target may legally throw.

**Unwinder and runtime split.** `targets/kr232/runtime/eh.s` provides
`__cxa_throw`, `_Unwind_Resume`, `__krc_eh_lookup(pc)` and the walk:

- `__cxa_throw(object, typeinfo, destructor)` writes the header at
  `object - 16`, stores its address in `__krc_current_exception`, and starts the
  walk with the unwinder's frame register R8 loaded from R13, the throwing
  function's frame pointer, and its PC register R9 loaded from the return
  address at `[SP]`.
- `_Unwind_Resume(exception)` continues the walk from the resume call site
  without stepping a frame: R9 is the return address at `[SP]` and R8 is the
  resuming function's frame, R13.
- The walk looks up the descriptor covering R9. When a region matches it loads
  the current exception from `__krc_current_exception`, sets R2 to
  `header + 16` and R3 to the header's typeinfo, and jumps to the landing pad,
  whose prologue has restored SP. Otherwise it steps with `R9 = [R8 + 4]` and
  `R8 = [R8]`. When R8 reaches 0 no frame handles the exception and the program
  exits with status **134**.
- `__krc_eh_lookup(pc)` scans the merged table and returns the landing pad, or
  0. It publishes no frame size.

R8 and R9 are the unwinder's own state, not ABI inputs or outputs. A cleanup
landing pad destroys the automatic objects of the scope it protects in reverse
construction order and continues the walk with `_Unwind_Resume`
([ADR 0027](decisions/0027-exception-cleanup.md)); there is no personality
routine.

`libc_full.c` references `_Unwind_Resume` and `__krc_current_exception`
unconditionally. `fileio_full.s` therefore defines both as weak symbols — a trap
stub for `_Unwind_Resume` and a zero word for `__krc_current_exception` — and
`eh.s` defines both strongly. The linker prefers a strong definition over a weak
one, so a program that never throws links `libc_full` alone and carries no
unwinder, while a program that links `eh.s` gets the real unwinder.
`__cxa_throw` exists only in `eh.s`, so a throwing program that omits it fails at
link with `undefined symbol '__cxa_throw'`.

A destructor or copy constructor call is an invoke into a terminate pad even in
a program that never throws (ADR 0068), so `__krc_eh_terminate` can be named
without the exception runtime. `fileio_full.s` defines it weakly, exiting with
the uncaught-exception status 134, and `libc_full.c`'s strong definition replaces
it in a program that links the exception library.

## Floating point

F0–F3 are binary64 registers, 64 bits each, all caller-saved. `FLD`/`FST` move
eight bytes, and `FPUSH`/`FPOP` move eight bytes through the stack.
`FLDS`/`FSTS` exist for a binary32 format that the 1.x compiler does not use.
Arithmetic follows IEEE-754
binary64 with round-to-nearest-even and never traps — overflow gives infinity, an
invalid operation a quiet NaN, division by zero infinity. `FSQRT` is correctly
rounded. The one trap is a NaN or out-of-range float↔integer conversion, which C
leaves undefined and the machine makes visible as vector 3.

The F registers are not part of the hardware trap frame. A handler that uses
floating point saves F0–F3 itself, and a call does not preserve them: they are
caller-saved like R2–R7.

## Globals, startup and the runtime

- `crt0` is linked at `0x0200`, the linker's default (ISA §12). It establishes a
  frame, walks `.init_array` forward, calls `main`, walks `.fini_array` backward
  after `main` returns, and passes the status to `SYS exit`. It does **not** set
  SP: the reset SP is already `0x08000000`, the top of kernel RAM (ISA §15.22).
  A non-main translation unit with constructor-driven globals registers its
  per-TU initializer and destructor in those arrays; the main unit's wrapper
  keeps its own sequence ([ADR 0088](decisions/0088-cross-tu-global-init.md)).
- The full runtime (`libc_full.c`) provides `malloc`, `free`, `atexit` and the C++
  ABI helpers, so a program that allocates, registers an `atexit` function, or
  calls `dynamic_cast` links against it. The minimal `libc.c` provides none of
  these; a program that needs them links the full runtime.
- `libc_full.c`'s `malloc`/`calloc`/`realloc`/`free` are the shared family heap
  (`targets/common/runtime/heap.inc`) over `__heap_start`..`__heap_end`: for a
  kernel image, the loaded image end (aligned to 4 bytes by the linker; the
  allocator aligns its first block to 8) up to `0x07FF0000`, with the 64 KiB
  above reserved for the kernel stack; for a user image, the image end up to
  `0x0FFF0000`, with its 64 KiB stack reservation above. Blocks carry an
  eight-byte `{size, next}` header with 8-byte-aligned requests; the free list is
  an unordered doubly-linked list with a physical-predecessor pointer in each
  allocated block, `malloc` is lowest-address first-fit with splitting (O(n)
  over free blocks), `free` is O(1) with both-side coalescing and top absorption,
  and `realloc` grows or shrinks in place when adjacent space allows. The heap is
  not compacted. `libc_user.c` includes the same allocator; the minimal `libc.c`
  has none. `<stdlib.h>` declares `struct heap_info` and
  `int _heapwalk(struct heap_info *)`, whose free-list fields count list blocks
  only and whose `top_bytes` is the unallocated top region; `_heapwalk` does not
  validate the list.
- `SYS` is a one-byte hypercall, not an architectural trap: the call number is in
  R7, arguments in R2–R5, the result in R2, and R7 is not preserved. The calls
  are `exit`, `write`, `read`, `time` and `debug_write` (SYS 0–4, ISA §13), the
  family memory hypercall (SYS 6), the host filesystem calls (SYS 35–39 and
  52–57, `../kr232/kr232-devices.md` §15.3) and `sleep` (SYS 64: R2 = milliseconds,
  R2 = 0 after the host releases the CPU). User code reaches the same services
  through `SYSCALL` once a kernel exists; the guest kernel forwards these host
  numbers unchanged.
- `void sleep(unsigned long milliseconds)` is declared in `<stdlib.h>` as a krc
  extension (ADR 0081): milliseconds, not the POSIX seconds of `<unistd.h>`'s
  `sleep`, which is not provided. The full and minimal kernel runtimes
  (`libc_full.c`, `libc.c`) and the user runtime (`libc_user.c`, over
  `syscall.s`) provide it; it reaches SYS 64 directly in kernel mode and through
  the kernel's forwarding in user mode. The host blocks, so the guest retires
  no instructions while it waits.

Default layout for a kernel program (the linker may place sections elsewhere
inside kernel RAM):

| Range | Use |
|---|---|
| `0x00000000`–`0x000000FF` | null page; any access traps (vector 4) |
| `0x00000100`–`0x0000013F` | reset word and the fifteen further vectors |
| `0x00000140`–`0x000001FF` | boot information |
| `0x00000200`–… | program image, then unallocated kernel RAM |
| …–`0x08000000` | stack, growing down from the top of kernel RAM |
| `0x08000000`–`0x0FFFFFFF` | user RAM; a user image is linked at `0x08000000` |

## Object, relocation and image rules

- KRO target id **5**, little-endian, 32-bit target addresses, with the frozen
  64-bit canonical header and relocation fields (ADR 0005).
- Sections: `.text`, `.rodata`, `.data`, `.bss`, `.init_array`, `.fini_array`,
  `.cpp_except` and `.kdbg`, plus a 4-byte `.reset` at `0x0100` for a kernel image.
- Relocations are the common absolute and PC-relative families.
- The image is a `.kr232` container per [ADR 0058](decisions/0058-kr232-image-container.md):
  magic, container and ABI version, target id 5, sections, entry, image base and
  the embedded KDBG payload. `image_base` is 0 for a kernel image and
  `0x08000000` for a user image. The current ABI version is **3**: version 1 used
  R12 as the hardware trap-frame pointer; version 2 used R8 as address scratch.
- KDBG carries target id 5 and its payload's `image_base` matches the container;
  krdbg rejects a mismatch rather than pairing a stale payload with a new image.
- The debugger's frame record is `frame = 0`, the return PC at `FP + 4`, and
  locals below FP; the adapter negates `Location::FrameOffset` because the
  record's offsets are non-negative.

## Deferred

- 64-bit integers, and every library function that would need one.
- Multiple inheritance and virtual bases.
- Threads, atomics and TLS.
- User mode: the calling convention is identical with K = 0, but the kernel's
  syscall table does not exist until M5.

## Diagnostics

The backend exists and the kr232 suite exercises it. `long long` is rejected
because the profile has no 64-bit type, and `dynamic_cast` has a runtime
implementation: `targets/kr232/runtime/libc_full.c` provides
`__krc_dynamic_cast`.

## Heap redesign update (2026-12-17; ADR 0083)

The shared heap (`krc/targets/common/runtime/heap.inc`) now keeps an unordered
doubly-linked free list plus a physical-predecessor pointer in each allocated
block: `free` is **O(1)** with immediate coalescing and top absorption, `malloc`
remains lowest-address first-fit **O(n)** over free blocks, and `realloc` grows
into the top/free successor or shrinks in place (otherwise allocate-copy-free).
Moving compaction is not performed: live block addresses may be held anywhere in
C, so immediate coalescing, top reclamation and in-place realloc are the safe
design; external fragmentation can still refuse a request. The block layout,
alignment, first-fit outcomes, `_heapwalk` fields and `_heapwalk`'s
non-validating walk are unchanged. KR232 kernel images reserve a 64 KiB stack
guard band (`__heap_end = __stack_limit = 0x07FF0000`, `__stack_top =
0x08000000`); KR232 user images now include an allocator over
`__heap_start..__heap_end = 0x0FFF0000` with `__stack_top = 0x10000000`.
