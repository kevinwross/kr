# Release notes — v1.0

> **Imported pre-merge release notes, updated for the merged tree (M-39).**
> KR16 was removed by ADR 0076; the current build and gate entry points are the
> root [`README.md`](../../README.md) and [`scripts/README.md`](../../scripts/README.md),
> and current status/counts are in the root documents and
> [`krc/implementation.md`](../implementation.md). The v1.0 measurements below
> keep their original provenance; the benchmark tables under `krc/benchmarks/`
> retain their KR16 rows as pre-removal history (see
> [`krc/benchmarks/README.md`](../benchmarks/README.md)).

This is the reference release of KRCompiler: a retargetable C and C++ compiler
for the KR-family virtual machines, with its object format, linker, runtime, and
debug information.

## What the release contains

- `krc`, the compiler driver: preprocess, parse, check, lower to typed SSA IR,
  select instructions, emit assembly, write `.kro` objects, or link an image.
- `krld`, the linker: resolves objects, applies relocations, checks the object
  CRC, synthesises the stack and heap symbols, and writes `.kdbg` debug data.
- The C11 front end and the C++17 subset recorded in
  [`implementation.md`](../implementation.md), including classes, inheritance,
  virtual dispatch, RTTI, exceptions, destructors with cleanup, templates
  (function, class, and non-type parameters), and `thread_local`.
- Three code-generation targets: KR32 (ILP32), KR216 (IP16 with a 32-bit
  `long`), and KR232 (ILP32 without a 64-bit integer). KR64 is described by a
  target profile and has no code generator. KR16 was removed from the merged
  tree by [ADR 0076](decisions/0076-remove-kr16-target.md).
- A runtime and C library for KR32, KR216, and KR232: allocator, stdio with integer
  and floating formatting, string and memory functions, conversions, `qsort` and
  `bsearch`, environment table, `atexit`, and the C++ ABI runtime pieces
  (throwing, unwinding, typeinfo, `bad_cast`). The KR216 runtime sources are in
  the tree and the build stages all three runtimes.
- The debug format: KDBG sections in a linked image, source paths relative to a
  chosen root, and `.debug_info` records that name a member function by its
  source name (`Widget::size`), not its symbol.

## How to build and test

The toolchain is host software; KR32, KR216, and KR232 are output targets,
not hosts.

```pwsh
# Windows
pwsh -File scripts/doctor.ps1
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

The Linux presets are `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-debug`,
and `linux-sanitize`, under WSL or on a Linux host. In the merged root the
executed tests run the in-tree `kr32`, `kr216` and `kr232` targets; a standalone
component configure has no VM entries and warns with the number of skipped
VM-backed rows. `AGENTS.local.md` records the pre-merge environment assumptions,
and `implementation.md` records the counts the last gate produced.

## Compatibility

- Object format, symbol mangling, the KR32, KR216, and KR232 ABIs, and the
  KDBG encoding are frozen as documented in [`docs/abi.md`](abi.md),
  [`docs/abi-kr216.md`](abi-kr216.md),
  [`docs/abi-kr232.md`](abi-kr232.md), [`docs/object.md`](object.md),
  [`docs/symbols.md`](symbols.md), and the decision records under
  [`docs/decisions/`](decisions/README.md).
- Output is deterministic: the same inputs produce byte-identical objects and
  images, which the test suite checks by building twice.
- A profile the back end cannot honestly represent is a diagnostic, not a
  silent miscompile: a 64-bit integer type is rejected on KR232, and `_Atomic` is rejected outside
  KR32. KR32 supports LL/SC/FENCE, `_Atomic`/`<stdatomic.h>`, `__atomic_*` and
  C++ `<atomic>` for scalar and pointer types (aggregate atomic objects remain
  rejected; ADR 0079).

## Optimisation levels

`krc` has four levels. **`-O2` is the default**, so a build with no `-O` flag is
byte-identical to `-O2`; `krc_optimization_levels` asserts that identity and
that the level is deterministic. `-O1` runs the pass list in
[`docs/optimize.md`](optimize.md) §7 — constant folding, local
common-subexpression elimination, dead code elimination, single-block and
cross-block (`phi`) alloca promotion, empty-block elimination, and a register
allocator that keeps a value in a register rather than a frame slot.

**`-O0`** is straightforward lowering: every value keeps its frame slot, so it
is the level to use when a debugger needs a slot per source variable. It differs
from `-O1`, and the difference is asserted rather than assumed. Selection
quality — a literal operand folded into the instruction, an address computed in
the register it is needed in, an identity cast removed — belongs to lowering
rather than to a level (`D-049`), which is why `-O0` also improves on the
pre-optimiser compiler.

**`-O2`** takes the aggressive path: it inlines a one-call-site leaf, promotes
named locals on KR32, and runs the text pipeline to a second fixed
point, keeping the second result only when it makes the text smaller, so
repetition cannot inflate code.

**`-Os`** is the size tier. It runs `-O2`'s passes with a size-oriented inlining
policy — a body used at several call sites is inlined only when a strict
no-growth budget shows its copies cost no more than the calls and frame it
removes — plus the size-only text peepholes for the targets that support them.
Its text is never larger than `-O2`'s on the fixtures built to exercise the
policy. KR216 and KR232 run
`-O2`'s pipeline at `-Os`, because IR inlining on those targets can widen an
address encoding. See [ADR 0069](decisions/0069-size-optimisation-tier.md).

The v1.0 measurements are recorded in the imported benchmark tables
[`krc/benchmarks/size.tsv`](../benchmarks/size.tsv) and
[`krc/benchmarks/ticks.tsv`](../benchmarks/ticks.tsv). Those tables retain KR16
rows as pre-removal history and are not current target-support claims; see
[`krc/benchmarks/README.md`](../benchmarks/README.md). The current checked
code-size measurement is [`docs/code-size.md`](../../docs/code-size.md).

## What is not in this release

- KR64 code generation, and the kernel profile the plan reserves for it.
- Remote CI and a `check-family.ps1` gate. The merged tree's gates are local
  (`scripts/gate-x64.ps1` and its single-host entry points); see the root
  `README.md` and `docs/q4-family-gate-decision-brief.md`.
- Threads. `<threads.h>` refuses to be included: the VM is single-threaded, so
  `thread_local` is static storage with a guarded initializer.
- A separate debugger program: in the merged tree the debugger is embedded in the
  VMs (`<vm> dbg <image>`), not a standalone binary.
- Template machinery beyond the recorded subset: member templates, multiple packs
  in one template, and the fold forms other than `(expr op ...)`. A function
  template is not overloadable: two declarations that differ only in arity are
  `redefinition of function`, because the template table is keyed by bare name.
  Variadic function and class templates, `sizeof...(pack)`, left folds over a
  binary operator, pack expansion in a call or a `new` argument list, partial
  specialisation of a class template selected by argument count, and recursive
  variadic class templates do work. Explicit class-template arguments parse and
  instantiate, both `Box<int>` and `template <> struct Box<int>`; `sysroot/include/tuple`
  depends on the former throughout. Deduction of a non-type template parameter from
  an argument works: `int size(Fixed<N>&)` called with `Fixed<2>` binds `N` to 2, and
  the by-value, pointer, two-parameter and alongside-a-pack forms all bind. A
  qualified use through a template-id with a non-type argument (`Index<0>::pick`)
  parses but does not resolve: the instance's tag is found and its static members
  are registered too late for that lookup.
- `get<I>`, and the parts of `<tuple>` that need it. `sysroot/include/tuple` does
  ship — `tuple_size`, `tuple_head`, `tuple_tail`, the members `.head` / `.tail`,
  in-place construction, and `make_tuple` — with link-and-run fixtures on both
  targets. The element constructor takes one argument per element and works for three
  as readily as for two, `make_tuple` returns two-element, three-element and
  mixed-type tuples with each element keeping its own width, and `tuple<>` can be
  declared as a local. `get<I>` is the one
  absence, and the header states its measured reason: a member function template does
  not parse here, and neither does a qualified use through a template-id with a
  non-type argument.
- A callable supplied as a *template parameter* is still rejected, so no generic
  algorithm can take `std::function`-style function objects.
- Release tagging. The `v1.0` tag is an operator decision and is not created by
  this document.

## Where the detail lives

`implementation.md` is the imported live tracker: milestone checklists, evidence,
the running log, and the gate records with per-configuration counts. `plan.md`
is the design contract and the decision log. Neither is restated here. For the
merged tree, the root `README.md`, `AGENTS.md`, `migration.md` and
`scripts/README.md` are authoritative.
