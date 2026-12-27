# Corpus and tiers

`plan.md` §5.2 defines five corpus tiers. This file maps the fixtures that exist
to those tiers so the coverage can be inspected rather than asserted. The
merged tree compiles for **KR32, KR216 and KR232**; KR16 was removed by
[ADR 0076](../docs/decisions/0076-remove-kr16-target.md), so the original
KR16-era tier notes are no longer a target-support statement. The per-fixture
registrations in `tests/CMakeLists.txt` are the authority for which target runs
or syntax-checks a fixture.

## Where the fixtures live

- `tests/fixtures/c/*.c`, `*.cpp` — the fixture set. Each is registered in
  `tests/CMakeLists.txt` as a syntax-only check, a compile, or a link-and-run
  row for the targets its contents support.
- The link, run, and syntax-only registrations are in `tests/CMakeLists.txt`;
  their counts move with every fixture, so this file does not restate them.

## Tier mapping

The lists below are descriptive, not exhaustive or enforced (see *What this is
not*).

| Tier | Plan content | Where it is covered |
|---|---|---|
| **0 — Smoke** | hello, arithmetic, functions | `hello`, `variadic`, `printf`, `vsprintf` |
| **1 — C core** | structs, pointers, arrays, control flow, preprocessor, varargs, `printf` | `bits*`, `records_array`, `struct_local`, `switch`, `fnptr`, `matrix`, `pointer`, `string`, `shift`, `gep_stride`, `ptrdiff`, `call_loop`, `index`, `arguments`, `data`, `extern`, `multi`, `linked`, `runtime`, `heap` |
| **2 — C++ core** | classes, single inheritance, virtual, `new`/`delete`, templates, lambdas, `constexpr` | `moved_record`, `record_copy`, `const_overload`, `value_parameter`, `class_template_signature`, `member_pointer_type`, `record_array_lazy`, `template_shared`, `utility`, `functional`, `std_array`, `thread_local_storage`, `dynamic_cast_void`, `typeinfo_members`, `call_operator_reference`, `variadic_count` |
| **3 — Runtime/OS** | `libc.s`, `resources/fileio.c` | `file_layer` covers the stream layer's open/close/transfer under `--fs-root` |
| **4 — Stress** | `C-for-U.c`, extracted C++ fixtures, compiler sources | not attempted |

## What this is not

The plan's extraction path is `tests/corpus/extracted/<tier>/<name>.c`. The
extraction below is an inventory of example programs, not the doctest-string
corpus the plan describes: the strings have not been split out, and expected
output and exit codes are not recorded per tier. Two consequences:

- The tier-2 coverage above is a list of C++ fixtures, not a complete map of the
  language; nothing checks that the list is exhaustive.
- Nothing enforces this file. A fixture added without a tier entry is not
  detected, and a file renamed here would not break a test.

Completing the doctest-string extraction and recording per-tier expected output
is what the remaining corpus work still needs.

## What has been extracted

`tests/corpus/extracted/` holds fixtures copied from `../kr32/examples` at commit
`ba69940`, with a provenance header added:

| Tier | Files |
|---|---|
| 0 | `hello.c`, `arithmetic.c`, `functions.c` |
| 1 | `arrays.c`, `binarytree.c`, `control.c`, `floats.c`, `hello.cpp`, `mainentry.c`, `pointers.c`, `preprocessor.c`, `printf.c`, `strings.c`, `structs.c`, `varargs.c` |
| 2 | `balanced-tree.cpp`, `classes.cpp`, `constexpr2.cpp`, `cxx_libc.cpp`, `cxx_tls.cpp`, `FileOpen.cpp`, `inheritance.cpp`, `lambdas.cpp`, `new_delete.cpp`, `templates.cpp`, `virtual.cpp` |

The actual target coverage for each extracted fixture is the set of rows in
`tests/CMakeLists.txt`; a fixture can be compile-only or run on one target and
rejected by another when its profile lacks a required type or feature.
`matrix.cpp` is **not** extracted: it includes `kr32/matrix.hpp`, which this
sysroot does not carry. That is a dependency gap rather than a compiler one.
