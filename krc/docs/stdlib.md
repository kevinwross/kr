# C++ standard-library subset

**Status:** current state, 2026-12-01. This document defines exactly what
`sysroot/include` ships and what a program can call. It is the reference the
user manual's standard-library section points at; the plan owns the library
ladder (`D-021`), and this document records the subset that ladder has delivered
so far.

The subset is freestanding: there is no allocator model, no `initializer_list`,
no locale, and no iostream. Containers allocate with `malloc` from the target
runtime, and the element types must satisfy the requirements stated per header
below.

## What ships

| Header | Provides |
|---|---|
| `<array>` | `array<T, N>`: construction, `operator[]`, `at`, `front`, `back`, `data`, `size`, `empty`, `fill`, `begin`/`end`, `==`, `!=` |
| `<exception>` | `exception` with the virtual destructor and `what()` |
| `<functional>` | fourteen function objects: `less`, `greater`, `less_equal`, `greater_equal`, `equal_to`, `not_equal_to`, `plus`, `minus`, `multiplies`, `divides`, `logical_and`, `logical_or`, `logical_not`, `negate` |
| `<memory>` | `unique_ptr<T>`: move construction and assignment, deleted copy, destructor, `operator*`, `operator->`, `get`, `release`, `reset(pointer = 0)`, `swap`, `explicit operator bool`; `make_unique<T>(args...)` |
| `<stdexcept>` | `logic_error`, `runtime_error`, `out_of_range`, `invalid_argument`, `length_error`, `overflow_error`, each built from a message |
| `<string>` | heap-owned byte sequence: default, `const char*`, copy and move construction; copy, move and `const char*` assignment; `c_str`, `data`, `size`, `length`, `empty`, `operator[]`, `clear`, `reserve`; `push_back(char)`, `pop_back()`; `append(const char*)`, `append(const char*, size_t)`, `append(const string&)`; `operator+=(const char*)`, `operator+=(const string&)`; `find(char)`, `find(const char*)`, `find(const string&)`, each with a position; `npos`; `compare(const char*)`, `compare(const string&)`; free `==`, `!=`, `+` |
| `<tuple>` | `tuple<Ts...>` and `tuple<>` with named access (`.head`/`.tail`, `tuple_size`, `tuple_head`, `tuple_tail`) and `make_tuple` |
| `<typeinfo>` | `type_info` with `name`, `raw_name`, `operator==`, `operator!=`, `before`, `hash_code`, and `bad_cast` |
| `<utility>` | `move`, `swap` |
| `<vector>` | `vector<T>`: default, copy and move construction; copy and move assignment; `size`, `capacity`, `empty`, `operator[]`, `at`, `front`, `back`, `data`, `begin`, `end`, `clear`, `reserve`, `resize(size_t)`, `resize(size_t, value)`, `push_back`, `emplace_back()`, `pop_back`, `insert(position, value)`, `insert(position, count, value)`, `insert(position, first, last)`, `erase(position)`, `erase(first, last)` |

## What shapes the headers

The front-end rules that decide the shape of these headers:

1. **A member function is selected by its argument list.** Overloads of one name
   are ranked by argument count and then by the conversion sequence each
   argument needs, the same rules an ordinary call uses; a call no overload can
   serve, or that two equally good overloads leave ambiguous, is diagnosed
   instead of taking the first declaration. A const receiver still selects the
   const overload. Member function templates are absent, so the overloads are
   ordinary functions.
2. **A class-template typedef does not resolve as a member declaration's type.**
   A `typedef` inside a class template is accepted, but its name is not a type
   name for the members that follow: a member whose return type is the typedef
   (or whose parameter type is) fails to parse, and `vector<int>::iterator` at a
   call site does not parse either. `iterator`/`const_iterator`/`size_type`
   typedefs are therefore absent, and `begin()`/`end()` return `T*`/`const T*`.
   A class template's constructor overloads do work, and default arguments do
   work.
3. **Value-initialisation of a scalar template parameter is not lowered.**
   `new (slot) T()` parses and, for a scalar `T`, emits no store, so the slot
   keeps its previous bytes; the non-placement forms `T()`, `T value{}` and
   `T value = {}` are diagnosed at instantiation. `<vector>` therefore implements
   value-initialisation as a zero fill followed by default construction (see the
   vector element model); the header's comment names the same limit.
4. **A bare `return;` in a void function runs no cleanup.** It skips the
   destructors of the function's local objects and of its by-value parameters;
   `return expression;` and a trailing exit point run them. The headers keep a
   function that owns a by-value parameter to a single exit (an `if`/`else` and
   a trailing `return`) rather than an early `return;`.

The copy and move assignment operators are selected from the operand's value
category: an rvalue prefers the move assignment and falls back to the copy
assignment, and an lvalue selects the copy assignment. A declared `operator=`
whose parameter is not the class itself is selected by argument conversion like
any other member, so `string::operator=(const char*)` serves `a = "literal"`.
When two assignment operators are equally good the assignment is diagnosed
instead of taking one.

Free functions are keyed by bare name, so a function or function template is never
overloaded; `tuple_head` and `tuple_tail` are separate names rather than `get<I>`.
Placement new, variadic templates, move construction and assignment, and a
user-declared assignment operator are in place.

## The vector element model

`vector<T>` keeps contiguous storage from `malloc` and constructs each element
with placement new. Following the rest of the header:

- `T` must be default-constructible and copy-assignable. Growth constructs the
  new block's elements with the default constructor and assigns the old values
  into them; it does not copy-construct, so a type that is copy-constructible
  but not default-constructible does not work here.
- An element's own copy assignment runs for every shift, growth and insert, so a
  type that owns a resource (another `std::string`, for example) moves that
  resource correctly rather than being field-copied.
- There is no allocator parameter; storage always comes from and goes to
  `malloc`/`free`, and `__krc_destroy` runs the element's destructor.
- An operation invalidates iterators, pointers and references to elements it
  moves or destroys, exactly as the standard allows for a reallocation.
- A *value-initialised* element (`resize(n)`, `emplace_back()`) is built by
  zeroing its slot and then default-constructing it there. For a scalar element
  that reads back as zero, which is the standard's result; a class element's
  constructor runs over the zeroed storage, which no defined program can
  observe. The front end cannot express value-initialisation directly (see
  "What shapes the headers"), so this is the implementation the header uses.

## The vector insertion/removal slice

`insert(position, value)` inserts one element before `position`, shifting the
elements at and after it one place right by assignment and growing the storage
with `reserve` when `size() == capacity()`. It returns the inserted element's
position. The parameter is a by-value copy, so inserting a copy of an element of
the same vector is safe even when the insert reallocates.

`insert(position, count, value)` inserts `count` copies of `value` before
`position` and `insert(position, first, last)` inserts the half-open range
`[first, last)` there. Both construct `count` new slots at the end of the block,
shift the elements at and after the position right by that many places, then
assign the inserted values into the vacated slots; both grow with `reserve` when
the result does not fit and return the position of the first inserted element.
A zero count, or `first == last`, is a no-op that returns `position`. The fill
form takes its value by value, so a copy of an element of the same vector
survives the reallocation; the range form's iterators must not belong to this
vector, because a growth moves the storage before the range is read.

`erase(position)` removes one element; `erase(first, last)` removes the half-open
range. Both shift the survivors left by assignment and destroy each removed
element exactly once, and both return the position of the element that followed
the removed ones (`end()` when the last element is removed). An empty range is a
no-op. The range form is one declaration with a defaulted second parameter, so
the call syntax is the standard one.

## The vector growth and access slice

`at(index)` is the bounds-checked accessor. On KR32, KR216 and KR232 it throws
`std::out_of_range` when `index >= size()`; on KR16 it calls `abort()` instead
because that profile has no exceptions. `operator[]` stays unchecked, so an
out-of-range index through it is undefined rather than diagnosed.

`resize(n)` grows to `n` elements by value-initialising each new one (a zero for
a scalar element) or shrinks by destroying the trailing elements. `resize(n,
value)` instead assigns `value` into each new element; it takes the value by
value, so a copy of an element of the same vector survives the reallocation.
Neither form reallocates when the capacity already suffices.

`emplace_back()` is the zero-argument form: it constructs the new last element in
place with `T`'s default constructor and returns a reference to it, so no copy
assignment runs before the element is usable. The forms that construct from
arguments are absent, because they need a member function template.

## The string mutation and search slice

`push_back(char)` appends one byte and keeps the sequence NUL-terminated, growing
the block when it has no room for the byte and the terminator. `pop_back()`
removes the last byte and restores the terminator; removing from an empty string
is a no-op here rather than undefined.

`find(char)`, `find(const char*)` and `find(const string&)` each take an optional
position and return the first occurrence at or after it, or `npos`. The empty
needle is found at the position when the position is at most `size()`. `npos` is
an enumerator with the value -1 rather than the standard's static member: a
header-defined static data member is emitted once per translation unit and the
linker reports a duplicate symbol for it, while the enumerator converts to the
maximum `size_t` in a comparison. A comparison such as `text.find(c) ==
std::string::npos`, and `size_t marker = std::string::npos;`, therefore both
behave as the standard's `npos` does. The enumerator's declared type is `int`
rather than `size_type`; `size_type`/`iterator` typedefs are absent for the
reason in "What shapes the headers".

`compare(const char*)` and `compare(const string&)` report `strcmp`'s sign:
negative when this string orders first, zero when equal, positive when it orders
last.

`substr` is **absent**, and not for want of a declaration. `string` is not a
class template, so the front end emits every in-class member body in each
translation unit that uses the class; a `substr` whose bound check throws would
therefore reference the exception runtime from every program that so much as
declares a `std::string`, and a KR232 program that never throws links its
exception runtime as a pair of weak trap stubs rather than `eh.s`, so it would
fail to link. Adding `substr` needs the front end to emit only the class methods
a translation unit uses, which is an IRGen change outside this header, or a
deliberately non-standard `substr` that does not throw. Neither is in this slice.

## Declared but not reachable

No shipped header has an unreachable declaration. `a = "literal"` calls
`string::operator=(const char*)`: assignment ranks a declared `operator=` by the
argument's conversion sequence, preferring the operand's value category between
the copy and move assignments. `a = other` and `a = std::move(other)` still
select the copy and move assignment, and the move empties the source, as it does
for `vector`.

The const overload pairs in `<array>`, `<vector>` and `<string>` are reachable
because constness is part of the member selection; constructors are selected by
their argument list, so the `tuple` constructors work; and the `<string>`
`append` and `operator+=` overloads are reachable by member overload resolution.

## Not in the subset

- `<iostream>`, `<sstream>`, `<iomanip>`: v1.3 in the plan; `printf` is the
  formatted-output path.
- `<algorithm>`, `<map>`, `<unordered_map>`, `<deque>`, `<list>`; the C++17
  library (`optional`, `variant`, `any`, `string_view`, `byte`, `apply`,
  `invoke`); filesystem and parallelism; `initializer_list`.
- `vector`: `iterator`/`const_iterator`/`size_type` typedefs, the count and range
  constructors, `emplace_back` with arguments, and `operator==`/`operator<`.
- `string`: `substr`, `rfind`, `insert`/`erase`, and the relational operators
  other than `==`/`!=`; `size_type`/`iterator` typedefs.
- `tuple`: `get<I>`, `tuple_cat`, `tie`, `apply` (member-function templates and
  function-template overloads are absent).

## Target notes

- `array::at` and `vector::at` throw `out_of_range` on KR32, KR216 and KR232; on
  KR16 they call `abort()` instead because that profile has no exceptions.
- `vector` and `string` allocate through the runtime's `malloc`, which every
  target's runtime provides; the KR232 link needs `libc_full.c` for it. A KR232
  program that calls `vector::at` also needs the exception runtime (`eh.s`,
  linked through `EXTRA_FAR`), even when it never throws at run time. A
  program that uses `string` does not, because the string slice has no throwing
  member.
- `vector` and `string` themselves do not throw. The insert/erase fixture and the
  growth fixture both compile and exit 42 on KR16; the growth fixture is
  registered as a row on KR32, KR232 and KR16, the insert/erase fixture on KR32
  and KR232. The string mutation/search fixture is registered on all three
  targets.
- Two defects in the shipped subset are open at this revision. A virtual call
  through a standard exception caught by reference — `what()` on a caught
  `std::out_of_range`, for example — faults on KR32 (general-protection,
  reading a small address); the same fault occurs with the unchanged
  `<array>::at`, and a catch by value reaches `what()`. The `at` rows therefore
  catch by type and do not read the message. Comparing a string with a
  `std::string` prvalue operand is also mis-lowered: the temporary on the left
  is rejected with `icmp has invalid operand or result types`, and on the right
  the comparison reports unequal. The string fixture compares expected bytes
  through `strcmp` and through named strings.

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
