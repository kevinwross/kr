# KR32 ILP32 ABI (C and C++)

This document is the binary contract between krc-emitted code, the runtime, the
linker, and the debugger. It is a design contract, not a description of any host
ABI: KR32 code is not binary-compatible with MSVC, GCC, Clang, or the host
standard library.

**Owner.** This file is the KR32 ABI. KRCompiler `docs/abi.md` records that it
inherits `../../kr32/docs/abi.md` revision 1 for KR32, so a change here is an ABI
change there.

**C++ ABI revision:** 1. Approved 2026-11-02; the text was corrected on
2026-11-27 to the ABI krc actually emits (data-model alignment, argument
assignment beyond four, symbol names, vtable/RTTI layout, exception landing-pad
arguments). The revision number does not change because no emitted ABI changed;
only this description of it was wrong. The sections that were not re-verified in
that correction are listed at the end.

## Data model

- `char`, `_Bool`: 1 byte.
- `short`: 2 bytes, 2-byte alignment.
- `int`, `long`, pointers: 4 bytes; `long` is 32-bit (ILP32).
- `long long`: 8 bytes, 8-byte alignment. Its arithmetic, shifts, conversion, and
  division use runtime helpers where the ISA has no 64-bit form.
- `float`: 4 bytes, 4-byte alignment.
- `double` and `long double`: 8 bytes, 8-byte alignment; `long double` is an alias
  for `double`.
- `wchar_t`: 4 bytes; `size_t` and `ptrdiff_t`: 4; `intmax_t`: 8.
- Little-endian.
- Aggregates are laid out with members aligned to their natural alignment
  (`min(size, 8)` for integer members, 4 for `float`, 8 for `double`); structs
  are padded to their maximum member alignment; unions place every member at
  offset zero and take the largest member size.
- Arrays are contiguous; a pointer is 4 bytes.

### Scalar sizes and alignment

| Type | Size | Alignment | Notes |
| --- | --- | --- | --- |
| `bool` | 1 | 1 | C `_Bool` and C++ `bool` |
| `char` | 1 | 1 | Plain, signed, and unsigned char |
| `short` | 2 | 2 | |
| `int` | 4 | 4 | |
| `long` | 4 | 4 | ILP32 |
| `long long` | 8 | 8 | 64-bit; two argument words, low first |
| pointer / reference | 4 | 4 | 32-bit address |
| `float` | 4 | 4 | IEEE-754 binary32 |
| `double` | 8 | 8 | IEEE-754 binary64 |
| `long double` | 8 | 8 | Alias for `double` in ABI revision 1 |
| `wchar_t` | 4 | 4 | 32-bit |
| `size_t`, `ptrdiff_t` | 4 | 4 | |
| `intmax_t` | 8 | 8 | |

`sizeof(T)` is always a multiple of `alignof(T)`. `float` values in an FPR use
bits 31..0 with the upper 32 bits zero; `double` uses all 64 bits.

**Static data.** An object declares an alignment for each section and the linker
honours it: `.text` and the exception, TLS, and init/fini arrays are 4-byte
aligned, while `.rodata`, `.data`, and `.bss` are **8-byte aligned** because they
can hold a `double`. A `double` at the start of one of those sections is
therefore 8-byte aligned, and the compiler emits `.align 8` before every
subsequent one. Data directives themselves are packed — `.double` writes eight
bytes at the current offset without padding — so hand-written assembly must
place `.align 8` before a `double` that follows smaller data.

### Aggregate layout

The C rules above are the base. C++ extends them as follows:

- Members are assigned in declaration order to the next offset that satisfies
  the member's natural alignment.
- Natural alignment is the scalar alignment from the table above, the
  aggregate's own alignment, the element alignment for arrays, or a stronger
  `alignas(N)` alignment. `alignas` must be a power of two; revision 1 supports
  up to 16.
- The aggregate alignment is the maximum of its members' alignments (1 for an
  empty class), and its size is rounded up to that alignment. Tail padding is
  part of the object.
- Unions place every member at offset zero, with size and alignment equal to the
  largest member, rounded up to the alignment.
- An empty class or struct has size 1 and alignment 1.
- Single inheritance places the base subobject at offset 0. The derived members
  follow the base object's full size (including its tail padding). Multiple and
  virtual inheritance are outside revision 1.
- Bit-fields are rejected with a diagnostic in the first gate.
- A `double` member raises the containing aggregate's alignment to at least 8;
  `alignas(16)` raises it to 16. `kr32::vec4` is 16 bytes with alignment 16 and
  `kr32::mat4` is 64 bytes with alignment 16, both stored row-major.

The C and C++ layouts agree for every type the C compiler can currently express
(it has no `float`/`double`). Any future C extension that adds `double` must use
the same alignment rule rather than changing `.kr32` silently.

### Public call alignment

- The C++ caller aligns `SP` to 16 bytes immediately before every `CALL`.
  `CALL` pushes a 4-byte return address, so a callee normally enters with
  `SP % 16 == 12`.
- A C++ callee realigns `SP` to 16 bytes in its prologue before making any
  nested call. This also supports a C caller that only guarantees 4-byte
  alignment; a C++ function called from C must not assume 16-byte alignment at
  entry.
- Stack slots are 4 bytes. A `double` or a stack-passed `float` occupies an
  8-byte, 8-byte-aligned slot.
- The outgoing argument area is padded so that the caller restores its own
  16-byte alignment after the call.
- The 4-byte `PUSH`/`POP`/`ADJSP` requirement is unchanged; 16-byte
  alignment is a public-boundary rule, not a requirement on every temporary.

## Registers

| Register(s) | Role |
| --- | --- |
| `R0..R3` | First four integer-class arguments; `R0` is the integer return value |
| `R4..R6` | Caller-saved scratch; runtime helpers may clobber them |
| `R7` | Frame pointer (callee-saved) |
| `R8..R10` | Callee-saved general registers |
| `R11` | C++ thread pointer (`TP`); reserved and preserved across calls |
| `R12..R15` | Caller-saved scratch |
| `SP` | Stack pointer, separate from the GPR file |
| `F0..F7` | Scalar FP arguments and caller-saved scratch; `F0`/`F1` return values |
| `F8..F15` | Callee-saved FP registers |
| `T0..T15` | 4x4 `f32` tiles; caller-saved |

Long-lived integer and pointer homes come from `R8-R10` (callee-saved, used with
save/restore for values that cross calls) and `R12-R15` (caller-saved, only
where the value's live range crosses no call). `R0-R6` remain argument, return and
lowering scratch, `R7` is the frame pointer, and `R11` is the thread pointer; none
of those is a general allocator home. Runtime helpers such as `__kr32_ulldiv`
also use `R12-R15` as caller-saved scratch, so a caller may not keep a value
there across a call. In C++ translation units `R11` is the thread pointer and is
not available to the general register allocator. C code never sets or depends on
`R11`.

### Integer argument assignment

Integer-class arguments are assigned to `R0`, `R1`, `R2`, `R3` in declaration
order. The following consume an integer argument register:

- scalar `bool`, `char`, `int`, and pointers/references;
- the implicit `this` pointer of a non-static member function;
- a hidden destination pointer for a memory-class aggregate return travels in
  `R4` and does not consume an integer argument register.

The fifth and later integer-class arguments are passed in the outgoing stack
argument area at increasing addresses. An argument that does not fit in the
remaining registers of its class is stack-passed; later arguments may still use
remaining registers of the other class (integer and FP assignment are
independent).

`R0` holds the integer-class return value. Memory-class aggregate returns copy
to the destination supplied in `R4`; `R0` is not an aggregate return pointer.

### Floating-point argument, return, and callee-saved rules

- Scalar `float` and `double` arguments use `F0..F7` in declaration order,
  independently of the integer register assignment.
- `float` occupies the low 32 bits of its FPR; the upper 32 bits are zero.
- `double` (and `long double`, which is an alias) uses all 64 bits of one FPR.
- A scalar `float`/`double` return value is in `F0`.
- An FP-only aggregate of up to 16 bytes may be returned in `F0`/`F1` (two
  eightbytes); a scalar return uses only `F0`.
- `F0..F7` are caller-saved. `F8..F15` are callee-saved: a function that uses
  one must save and restore it.
- There is no implicit promotion for named arguments: `float` stays `float` and
  is passed in an FPR. Promotion applies only to variadic arguments.
- FP arguments that find `F0..F7` exhausted are passed on the stack in 8-byte,
  8-byte-aligned slots.

## Stack frames

krc emits:

```text
PUSH R7
ADJSP #-frame
LEA R7, [SP]
```

Locals and parameters live at positive offsets from `R7`. Temporary expression
values use `PUSH`/`POP` below `R7`. The epilogue is:

```text
ADJSP #frame
POP R7
RET
```

C code uses 4-byte stack alignment for integer objects; `double` locals
and variables are aligned to 8 bytes within the frame. C++ keeps the same frame
shape and adds:

- `frame` is chosen so that `SP` is 16-byte aligned before every nested public
  call; the saved `R7` chain and return addresses stay where `docs/debug.md`
  expects them.
- Outgoing stack arguments occupy the low end of the frame, at increasing
  addresses, and are released after the call.
- `SP` and `TSP` are independent. A function entry does not change `TSP`.
- Exception cleanup may need extra frame state (landing-pad state, current
  exception); that state lives in the frame or TCB, not in registers reserved for
  values.

## Calls and aggregates

- Four integer-class arguments travel in `R0..R3`; the fifth and later are
  stack-passed, as described under integer argument assignment above.
  `float`/`double` arguments travel in `F0..F7` in declaration order.
- Integer return values are in `R0`; `float`/`double` returns are in `F0`.
  (`F1` is reserved for C++ two-register FP returns.)
- C++ struct/union values follow the aggregate convention below; C aggregate
  passing is part of krc's C ABI, recorded in KRCompiler `docs/abi.md`.
- The caller stages evaluated arguments in frame slots and loads the integer and
  FP register banks separately before `CALL`. This preserves left-to-right
  evaluation and mixed integer/FP argument lists.

### C varargs

- The fixed parameters use the normal register convention. Variadic arguments
  are passed on the stack in **uniform 8-byte, 8-byte-aligned slots**, pushed in
  reverse order so the first variable argument is at `[SP]` at the call.
- `float` promotes to `double`; `char`, `_Bool`, and integer types promote to
  `int`. Pointers occupy one 8-byte slot with the low 4 bytes significant.
- A call to an undeclared function is diagnosed as an implicit declaration. It
  still compiles, using the fixed-parameter convention, so it cannot know that
  an undeclared callee is variadic: a `printf` called without a prototype passes
  a `double` in `F0` and `va_arg` reads an empty stack slot. Declare the
  prototype, or include the header that provides it.
- `va_list` is a 4-byte `char *` pointing at the next stack slot. `va_start`
  computes `R7 + frame_size + 8` (the first argument above the return address
  and saved frame pointer); `va_arg` loads the slot and advances by 8 bytes.
- The caller removes all variadic stack slots after the call. There is no
  register save area and no hidden argument count.

### C++ aggregate parameter and return convention

The implemented convention is the adopted KR32 C++ ABI for this compiler:

- A trivial aggregate of 8 bytes or less with no FP members is passed in one or
  two integer registers and returned in `R0`/`R1`.
- A trivial FP-only aggregate of 8 bytes or less is passed and returned in one
  FPR (`F0` for returns).
- A trivial FP-only aggregate of more than 8 and up to 16 bytes is passed in two
  FPRs and returned in `F0`/`F1`.
- Every other aggregate, including mixed FP/integer aggregates, aggregates
  larger than 8 bytes with integer members, and aggregates larger than 16 bytes
  with only FP members, is memory class:
  - passed as an invisible pointer to a caller-owned copy (the callee may modify
    its copy);
  - returned through a hidden destination pointer supplied in `R4`; the callee
    copies the object there. The caller owns the destination object.
- A type with a non-trivial constructor, destructor, polymorphic class, base
  class, or `initializer_list` layout is memory class even if small.
- An empty class has size 1 and is passed as a one-byte integer-class value.

The classification above is what the current compiler implements; there is no
separate target revision for register-class aggregates.

## C++ ABI revision 1

### Name mangling

Symbol names are assembled from the declaration and the class tag; parameter
types are not encoded. `extern "C"` functions and objects keep their C name.

- A free function or a global object keeps its source name.
- A non-static member function is `<class tag>_<name>`.
- A `const` member function appends `__const`.
- An `operator` member replaces the operator spelling with words:
  `<class tag>_op_<suffix>`, where `+ - * /` become `add sub mul div`, `=` `eq`,
  `<` `lt`, `>` `gt`, `()` `call`, `[]` `index`, and other alphanumeric characters
  are kept.
- A constructor is `<class tag>_ctor_<parameter count>`; the by-value form
  appends `_value`.
- A destructor is `<class tag>_dtor`.
- A template instantiation is `<name>__<tag>`.

Because no parameter types are encoded, declarations that differ only in
parameter types would share a symbol; this ABI revision does not support
function overloading. The class tag is the class name with its namespace
qualifier flattened, so two classes with the same unqualified name in different
namespaces would collide.

| Declaration | Emitted symbol |
| --- | --- |
| `int add(int, int)` | `add` |
| `void Widget::set(int)` | `Widget_set` |
| `void Widget::draw() const` | `Widget_draw__const` |
| `Widget::Widget()` | `Widget_ctor_0` |
| `Widget::~Widget()` | `Widget_dtor` |
| `Widget::operator+` | `Widget_op_add` |

Vtable, typeinfo, and typeinfo-name objects keep Itanium-like names:
`_ZTV<tag>`, `_ZTI<tag>`, and `_ZTS<tag>`.

### `this` and member functions

- A non-static member function receives `this` as an implicit first
  integer-class argument in `R0`; the first explicit parameter therefore starts
  in `R1` (or the first FP register if it is FP class). This keeps the call
  convention compatible with the existing integer argument assignment and makes
  virtual dispatch a normal indirect call.
- `this` is a 4-byte pointer. A `const` member function receives a pointer to a
  const object, but the bit pattern in `R0` is an ordinary pointer.
- A static member function has no `this` and is an ordinary function whose
  mangled name is class-qualified.
- A virtual call loads the vptr from offset 0 of `*this`, indexes the slot, and
  calls it with `this` still in `R0`.
- Constructors and destructors also receive `this` in `R0`.
- `this` is assumed non-null for a well-formed call; revision 1 does not add a
  null check.

### Constructors and destructors

| Variant | Meaning | Status in revision 1 |
| --- | --- | --- |
| `C1` | complete-object constructor | emitted |
| `C2` | base-subobject constructor | emitted when needed |
| `C3` | allocating constructor | reserved |
| `D0` | deleting destructor | emitted for `delete` |
| `D1` | complete-object destructor | emitted |
| `D2` | base-subobject destructor | emitted when needed |

- Constructors and destructors return `void`; `R0` is unspecified on return.
  `this` is in `R0` on entry.
- Construction runs base constructor, then member constructors in declaration
  order, then the constructor body. The vptr is installed by each constructor so
  virtual calls during construction dispatch to the class under construction.
- Destruction runs the destructor body, then member destructors in reverse
  declaration order, then the base destructor. `D1`/`D2` restore the vptr to
  their own class's vtable before the body so virtual calls in a destructor
  dispatch to that class.
- A virtual destructor reserves two vtable slots: `D1` (complete) followed by
  `D0` (deleting). The current code generator places `D1` in both slots and
  performs deallocation at the `delete` site after the virtual call; a derived
  override replaces both slots.
- `new T` allocates with `__kr32_new_alloc`, then constructs the object;
  `new T[n]` uses `__kr32_new_array`, which stores the element count and
  original allocation pointer in a 12-byte header before the first element.
  `delete`/`delete[]` recover the original pointer from that header and call
  `free`. The header is implementation-private and is not part of the object
  layout.
- Allocation respects the pointee alignment (including 8-byte `double` and
  16-byte `kr32::mat4`). A failed allocating `new` throws `std::bad_alloc`;
  `new (std::nothrow)` returns null instead. `delete` and `delete[]` ignore null
  pointers. Placement `new (pointer) T` constructs into the supplied storage
  without allocating.
- `delete` dispatches a virtual destructor through the vtable. Array
  construction that throws destroys the already-constructed elements and frees
  the allocation; a scalar constructor that throws also frees the allocation
  before continuing unwinding.

The constructor return convention is approved in the review decisions below.

### Virtual dispatch, vtable layout, and RTTI

A polymorphic object stores its vptr at offset 0. With single inheritance the
base subobject is at offset 0 and the whole object shares one vptr.

```text
                +----------------------+
                | type_info pointer    |  word 0 of the _ZTV object, vptr - 4
                +----------------------+
        vptr -> | slot 0               |
                | slot 1               |
                | ...                  |
                | slot n-1             |
                +----------------------+
```

- The vptr points at the first virtual slot, so slot *k* is at `vptr + 4*k`.
  Word 0 of the `_ZTV` object, one word before the vptr, is the `type_info`
  pointer; `dynamic_cast` and `typeid` read it from `[vptr - 4]`.
- There is no offset-to-top word; single inheritance puts the base at offset 0,
  and revision 1 has no secondary vtables, thunks, or virtual bases.
- Slots follow source declaration order: base-class virtual functions first in
  their declaration order, then new virtuals in derived declaration order. An
  override replaces the base slot rather than appending a new one.
- A pure virtual slot points at the runtime's `__cxa_pure_virtual` stub.
  Abstract classes cannot be instantiated but still have a vtable and typeinfo.
- The vtable is emitted as a weak COMDAT symbol named `_ZTV<tag>`; the typeinfo
  object is `_ZTI<tag>` and its name string is `_ZTS<tag>`.

`type_info` layout, four words:

| Offset | Field |
| --- | --- |
| 0 | reserved, zero |
| 4 | pointer to the type name (`_ZTS<tag>`) |
| 8 | flags, zero in revision 1 |
| 12 | base typeinfo pointer, or zero for a class with no base |

- `typeid(T)` for a non-polymorphic type yields the static `_ZTI<tag>` address.
  For a polymorphic glvalue it loads `[vptr - 4]`.
- `dynamic_cast` walks the base typeinfo chain in word 12. A failed pointer cast
  yields null; a failed reference cast throws `std::bad_cast` from the runtime.
  Cross-casts and virtual-base casts are outside revision 1.

### Exceptions, cleanup, and landing pads

Exceptions are table-driven and unwind through every live destructor.

- `throw` copies the thrown object into a runtime-allocated exception object via
  `__cxa_allocate_exception` and calls `__cxa_throw(object, typeinfo,
  destructor)`. The exception object starts with a `__cxa_exception` header
  (typeinfo, destructor, reference/handler counts, current-exception link, and
  the generic unwind header). The thrown object follows at a fixed aligned
  offset. `__cxa_begin_catch` returns a pointer to the thrown object;
  `__cxa_end_catch` releases it. The header layout is defined by the krc KR32
  runtime, not by this document.
- Every function that needs cleanup or handlers contributes a language-specific
  data area (LSDA) to an allocated read-only `.cpp_except` section. The section
  is ordinary rodata in the `.kr32` container: it is not a debug section and is
  present in the run image.
- An LSDA contains a call-site table, an action table, and a type table:
  - call-site entries map `[start_pc, end_pc)` ranges to a landing pad and an
    action index;
  - action entries describe either a cleanup or a catch filter;
  - type entries hold `type_info` pointers for the catch clauses.
- The unwinder walks the saved `R7` frame chain (return address at
  `R7 + frame + 4`, saved `R7` at `R7 + frame`, matching `docs/debug.md`), finds
  the innermost call-site entry that covers the return address, and looks the
  landing pad up with the runtime's descriptor scan (`__krc_eh_lookup` in the
  KR32 runtime's `eh.s`). There is no personality routine.
- A landing pad receives the exception object pointer in `R0` and the exception's
  `type_info` pointer in `R1`. A cleanup landing pad runs the required
  destructors and then resumes unwinding outward. A catch landing pad compares
  the typeinfo in `R1`, calls `__cxa_begin_catch`, executes the handler, calls
  `__cxa_end_catch`, and either continues after the try block or rethrows.
- Full destructor unwinding: the compiler emits a cleanup action for every
  automatic object that is live at a potentially throwing call. Destructors run
  in reverse construction order. Arrays, conditionals, and subobjects use
  construction-completion flags so that a destructor never runs for an object
  whose construction did not finish. Temporaries destroyed at the end of a full
  expression are represented the same way.
- Cleanup actions are idempotent and must not throw. An exception escaping
  `main` or a thread entry calls `std::terminate`.
- `throw;` rethrows the exception currently being handled, using the
  per-thread exception state described below.
- Revision 1 has no exception specifications (`noexcept` is not a supported
  language feature yet) and no dynamic exception specifications.

The `.cpp_except` descriptor encoding and the image-level handler index are
defined by the krc KR32 exception runtime; KRCompiler `docs/abi.md` records the
emitted form.

### Variadic functions

- Named arguments keep the normal register ABI (`R0..R3` and `F0..F7`).
  Fixed integer-class arguments beyond `R3` use stack slots before variadic extras.
- Default argument promotions apply: `float` promotes to `double`, and integer
  types smaller than `int` promote to `int`.
- Variadic arguments are passed on the stack, in declaration order at
  increasing addresses, starting immediately after any stack-passed named
  arguments. They never consume the named-argument registers.
- Each variadic argument occupies one 8-byte, 8-byte-aligned slot. A promoted
  `double` uses the whole slot; smaller promoted values are stored in the
  low-addressed bytes of the slot and the remaining bytes are unspecified. The
  variadic area starts at an 8-byte-aligned outgoing offset.
- `va_list` is a 4-byte pointer to the first variadic slot. `va_start`
  computes that address from the frame pointer using the fixed size of the named
  argument area (named FP arguments in registers do not need a register save
  area because variadic arguments are stack-only). `va_arg` reads the slot and
  advances by 8; `va_copy` copies the pointer; `va_end` is a no-op.
- `va_arg` on a named parameter is outside the ABI (standard C++ leaves it
  undefined). Aggregate/class variadic arguments are rejected with a diagnostic
  in the first gate; only scalar and pointer variadic arguments are supported.

Uniform 8-byte variadic slots are approved in the review decisions below; the
alternative is naturally-sized 4-byte slots with explicit padding before
`double`.

### Threads: `R11` thread pointer, TCB, and TLS

`R11` is the C++ thread pointer (TP). The thread runtime sets it before entering
C++ code, and every C++ function may assume it is valid and stable on entry.
Ordinary C++ code does not modify it. C code does not set or depend on it. The
runtime installs TP for the initial thread before `main` and for every guest
thread before its entry function, so C++ code reached from a C caller on a
properly initialized thread still sees a valid TP.

The TCB begins at TP and uses non-negative offsets. The layout direction is:

| TP offset | Field |
| --- | --- |
| 0 | self pointer (equal to TP) |
| 4 | thread id |
| 8 | stack base (highest usable address) |
| 12 | stack limit (lowest usable address) |
| 16 | current `TSP` (transform stack pointer) |
| 20 | FPR context save-area pointer |
| 24 | current-exception pointer (per-thread handler state) |
| 28 | reserved, zero |
| 32 | start of the static TLS block |

These offsets are installed by the thread runtime and recorded in
`include/kr32/vm/threads.h`. The static TLS block immediately follows the TCB
header: every `thread_local` object has a link-time-constant positive offset from
TP, and code generation uses `TP + 32 + offset` (initial-exec model). Offsets are
assigned after `.tls` sections are merged; each access loads its link-time
offset from a data cell rather than assuming a per-TU base. There are no
negative TP offsets. Dynamic TLS (`__tls_get_addr`) is outside revision 1.

Per-thread context:

- A thread context switch saves and restores the GPRs, `SP`, `PC`/`FLAGS`, all
  16 FPRs (128 bytes), and `TSP`. The FPR save area is addressed from the TCB;
  `TSP` is stored in the TCB. The transform-stack memory region belongs to the
  thread.
- Tile registers `T0..T15` are caller-saved evaluation temporaries and are not
  part of the saved thread context. A context switch is a call-like boundary for
  tiles; a thread that needs a tile value across a switch must spill it.
- A migrated thread restores `TP` and `TSP` before resuming; the transform-stack
  memory is owned by the thread, not by a core.
- The thread entry thunk installs the TCB address in `R11` before calling the
  C++ entry function. Zero-initialized and constant-initialized TLS is ready
  before entry; dynamic `thread_local` initialization uses the same guard
  mechanism as function-local statics.
- Guest thread create/join/yield/exit and futex services are host services
  documented in [`docs/host.md`](host.md); the compiler only assumes the TP/TLS
  and context rules above.

### Tiles, matrices, and the transform stack

- `T0..T15` are 512-bit (64-byte) row-major 4x4 `f32` tiles. They are
  caller-saved: no function may assume tile contents survive a call or a thread
  switch. The compiler allocates tiles only while evaluating an expression and
  spills with `MPUSH`/`MPOP` or `MLOAD`/`MSTORE`.
- Matrices are ordinary aggregates in memory; they are not a tile-class
  argument. In revision 1 every matrix/vector argument is passed by pointer or
  reference (4-byte integer class). A by-value `mat4`/`vec4` uses the
  aggregate memory/register-class rules above; `mat4` is memory class and uses
  `sret`.
- `kr32::vec4` is 16 bytes, alignment 16, `{float x, y, z, w;}`.
  `kr32::mat4` is 64 bytes, alignment 16, row-major 4x4 `f32`. These alignments
  permit `VLOAD`/`VSTORE` and tile transfers without unaligned faults.
- `TSP` is per-thread, 64-byte aligned, grows down in 64-byte entries, and is
  read/written with `RDSP`/`WRSP`. `MPUSH`, `MPOP`, and `MDROP` operate on one
  entry.
- The transform stack is explicit: the library's `kr32::push`/`pop`/`drop` are
  the language-level operations, and the compiler never silently maintains a
  transform stack across a call.
- `TSP` is callee-preserved: a function must return with the same `TSP` value it
  entered with, and must balance every `MPUSH` with an `MPOP`/`MDROP` on every
  exit path, including exception cleanup. Entries above the entry `TSP` belong
  to the caller and are not modified.
- A function that uses the transform stack owns only the region below its entry
  `TSP`; the thread runtime initializes `TSP` to the top of the thread's
  transform-stack region and restores it on a context switch.
- `MLOAD`/`MSTORE`/`VLOAD`/`VSTORE` follow the ISA's 4-byte alignment rule;
  the 16-byte object alignment above is stronger and always satisfies it.

### Weak and COMDAT symbols

The `.kr32` object model already has weak symbol binding and a reserved COMDAT
section flag. Revision 1 uses them as follows:

| Definition | Linkage |
| --- | --- |
| Inline function | weak, COMDAT |
| Function template instantiation | weak, COMDAT |
| Class template instantiation members | weak, COMDAT |
| Vtable (`_ZTV...`) | weak, COMDAT |
| Typeinfo and typeinfo name (`_ZTI...`/`_ZTS...`) | weak, COMDAT |
| Guard variable for a static local of an inline/template function | weak, COMDAT |
| Non-inline function, namespace-scope object, `extern "C"` definition | global strong |
| `static` function, anonymous-namespace entity, local symbol | local |
| Function-local static guard in a non-inline function | local |

- A COMDAT group is keyed by the mangled symbol name (the vtable/typeinfo
  special name for those objects). Every copy must be byte-identical, must use
  the same group key, and must carry the same relocations.
- The linker (krld) keeps the first definition, discards duplicate weak
  definitions, lets a strong definition replace a weak one, and reports duplicate
  strong definitions as an error. COMDAT group merging is krld's job; the
  container reserves the section flag for it.
- Guard variables are zero-initialized before any constructor runs. The
  runtime provides `__cxa_guard_acquire` and `__cxa_guard_release`; the guard is
  a 4-byte object aligned to 4.
- Output remains deterministic: the same inputs produce the same symbol names
  and group keys in every translation unit.

### Static initialization and destruction

- Per-translation-unit static constructors are emitted as `.init_array` entries
  (allocated arrays of function pointers). The linker concatenates them and
  defines `__init_array_start`/`__init_array_end`; `main` walks the range forward
  before its body. Static destructors use `.fini_array` with
  `__fini_array_start`/`__fini_array_end` and are walked in reverse at exit.
- Dynamic initializers within a translation unit run in declaration order.
  Ordering across translation units follows link order; revision 1 does not
  promise more.
- Static destruction is registered with a `__cxa_atexit`-style runtime call and
  runs in reverse registration order during normal exit.
- Function-local statics use a guard variable plus
  `__cxa_guard_acquire`/`__cxa_guard_release`. The guard protocol blocks on a
  futex when another thread is initializing; the compiler must not elide the
  guard for a type with a non-trivial constructor.
- Exception frame tables are emitted per translation unit and registered in
  `.eh_frame_array`; the linker defines `__eh_frame_array_start/end` and the
  unwinder walks every table. The TLS section is merged by the linker and each
  `thread_local` access loads its link-time offset from a data cell, then adds
  `TP + 32 + offset`.

### Approved review decisions

The following details were frozen for implementation and approved during the
2026-11-02 review. They are called out because the design record does not spell
them out.

1. `this` is the implicit first integer-class argument in `R0` (rather than a
   dedicated register), shifting explicit integer parameters by one.
2. Constructors and destructors return `void`; they are named by the mangle
   rules above (`_ctor_<n>`, `_dtor`).
3. Variadic arguments use uniform 8-byte, 8-byte-aligned stack slots.
4. Aggregate classification uses the 8-byte register threshold and the 16-byte
   FP-only return rule described above; non-trivial types are passed by
   invisible reference.
5. The vptr points at the first virtual slot; the typeinfo pointer is at
   `vptr - 4` and is also word 0 of the `_ZTV` object, with no offset-to-top.
   `type_info` is four words: zero, name, flags, base.
6. `.cpp_except` is the exception section name; a landing pad receives the
   exception in `R0` and its typeinfo in `R1`; the runtime looks the pad up with
   `__krc_eh_lookup` and has no personality routine.
7. TCB offsets are frozen at the table values (0/4/8/12/16/20/24/28, TLS at 32,
   160-byte header + 128-byte FPR save area) as recorded in
   `include/kr32/vm/threads.h`; the thread runtime installs these fields.
8. Empty base optimization is disabled in revision 1 (an empty base occupies one
   byte at offset 0).
9. `long double` is identical to `double` in layout and value representation.
10. Variadic `va_list` is a simple 4-byte slot pointer with no register save
    area.

## Runtime

`_start` calls `main`, then `exit` with `main`'s return value in `R0`.
`stdin`, `stdout` and `stderr` are real `FILE` objects with descriptors 0/1/2;
`printf` is `fprintf(stdout)`, and `puts`/`putchar`/`putc(stdout)`/`fputs`/
`fwrite(stdout)` use that stream (ADR 0091). Default stdout and stderr both
route to the common text display as separate streams, and a normal `vm` run
mirrors display-bound stdout to host stdout and stderr to host stderr; `dbg`,
DAP and HTTP do not mirror, and guest `freopen` redirection changes the
destination. Direct `display_put*` calls never use stdout/stderr. The legacy
`SYSCALL #33` still writes `R0` as a character to the display and mirrors it on
a normal `vm` run, but the C `putchar` runtime no longer uses it. `getchar` and
the other stdin functions read the display line editor (`READ_LINE_PREFILL`
through the SYS 60 display device), serving the completed line followed by
`\n` and returning `-1` at end of input. `SYSCALL #34` remains available as the
host-console input service for callers that want the console/COM stream
directly. `SYSCALL #32` exits with `R0`.
`memcpy`, `memset`, `strlen`, `malloc`, `free`, `calloc`, `realloc`, and
`printf` are supplied by the runtime. The allocator is the shared family heap
(`krc/targets/common/runtime/heap.inc`, also used by KR216 and KR232): an
address-ordered single-linked free list over `__heap_start..__heap_end`, with
first-fit allocation, an eight-byte `{size, next}` block header, splitting when
the remainder holds a header plus one 8-byte-aligned payload, coalescing with a
physically adjacent free predecessor and successor on `free`, and a merged block
that reaches the bump cursor returned to the top. There is no previous pointer,
footer or boundary tag, so `free` is O(n) in the free list, and the heap is not
compacted, so external fragmentation can still refuse a request. `calloc` clears
blocks above 32 bytes through the family `memset` hypercall and refuses a
`count * size` overflow; `realloc` allocates, copies the smaller of the old
recorded size and the new request, and frees the old block, leaving the original
on failure. `<stdlib.h>` declares `struct heap_info` and
`int _heapwalk(struct heap_info *)`: the free-list block count, payload bytes,
extremes and mean, the unallocated top region (`top_bytes`) and the region
bounds. The libc and its allocator are krc's, documented in KRCompiler
`docs/krc-user-manual.md`.

`memcpy`, `memmove` and `memset` are the family memory hypercall shape
(`../../krcm/docs/memory-abi.md`): each builds the same six-word request block
and makes one SYS 61 host call, at every size, so the guest never loops over the
range. The host validates the block and the caller's whole virtual range through
the emulated MMU before it moves a byte, so a rejected range changes nothing, and
copy and move keep `memmove` semantics. `sys_mem_copy` and `sys_mem_fill` remain
the deprecated raw wrappers over vectors 77/78 for a caller that needs the error
result ([host.md](host.md)).

The C++ runtime adds `operator new`/`delete`, constructor/destructor array
helpers, `__cxa_atexit`, `__cxa_guard_acquire`/`__cxa_guard_release`,
`__cxa_allocate_exception`/`__cxa_throw`/`__cxa_begin_catch`/`__cxa_end_catch`,
the unwinder and exception lookup, typeinfo support, thread/TLS setup, and the
matrix/FP library. They are supplied by the krc KR32 runtime (`libkrcrt`,
`eh.s`, `fileio.s`) and documented in KRCompiler.

## C++ readiness

The `.kr32` container and linker are language-neutral: sections, symbols,
relocations, weak bindings, and the reserved COMDAT section flag are available.
C++ adds the layout, naming, call, exception, TLS, and COMDAT rules in this
document; it does not change the container header or the C object model.

No code generation may depend on an ABI rule that is not written down here.

## Verification status

This revision was checked against krc for the data-model alignment and `long
long` placement, integer argument assignment beyond four, symbol names,
vtable/RTTI layout, and exception landing-pad arguments and lookup.

The following were not re-verified in that correction and remain the text
approved on 2026-11-02: aggregate classification details beyond `min(size, 8)`,
`va_list` and variadic edge cases, static initialisation order and guard
variables, COMDAT/weak emission, TLS layout beyond the TCB offsets, and the
runtime allocator description (the allocator is now krc's). Treat them as the
revision-1 intent until a later pass checks them against krc.

## Revision history

| Revision | Date | Change |
| --- | --- | --- |
| 1.0 | 2026-11-02 | Approved. |
| 1.0a | 2026-11-27 | Corrected to the krc-emitted ABI: alignment and `long long`, argument assignment, symbol names, vtable/RTTI layout, exception landing pads; removed the deleted `abi.h`, `tests/cxx`, and `cpp-plan.md` references. |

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
