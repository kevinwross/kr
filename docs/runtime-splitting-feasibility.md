# Runtime splitting feasibility: KR32, KR216, KR232

**Status:** planning investigation, 2026-12-14. Read-only with respect to tracked code:
no source, build file, test or fixture was changed. This report is the only tracked
addition. Scratch scripts, objects, images and logs live under
`build/runtime-split/` (see [Evidence and scratch paths](#evidence-and-scratch-paths)).

**Question.** The three VM targets carry large monolithic C/C++ runtimes. Is it
worth breaking them into smaller, individually compiled pieces in a managed library
file so the linker includes only what a program uses — especially to help KR216's
64 KiB address space? What savings are possible on each target?

## Implementation update (2026-12-14)

The §4.2 linker defects are fixed under task-110 / ADR 0080: GC targets resolve
object-scoped locals, strong-over-weak and first-definition order; `.cpp_except`
tables are pruned for collected functions with rebased records; `.init_array` and
`.fini_array` are rooted and traversed; debug records from collected objects are
skipped; no-GC output is byte-identical. 8 linker unit cases and 11 CTest rows
cover C, C++ EH/cleanup/destructors, `.init_array`, archives, KR32 `atexit` and
KR232 weak overrides. The measured KR216 table in §3.2 stands, and `cpp_string`
now links and runs in native order at 2,190 B loaded (runtime-only 1,074 B; the
§3.3 estimate was 1,077 B). `cpp_vector` (2,109 B) and `cpp_rtti` (538 B) no
longer need the libc-before-eh reorder workaround. A GC `min` image now carries
802 B of debug data instead of 21,349 B because collected objects are filtered.
The archive claim in `krc/docs/object.md` is corrected to unconditional member
linkage; no archiver or lazy extraction was added. KR216 now defaults to GC with
an explicit `GC_SECTIONS=OFF` / `ld.gc_sections=false` opt-out across the build
recipes and debugger; measured `puts` retains 574 B (heap free 30,584→56,254 B),
`exception_cleanup` 7,405 B, an `init_array` program 215 B and `min` 63 B. KR232
GC and its per-function section work landed in task-112: KR232 defaults to GC
with an explicit opt-out, tries `fileio_full` before `libc_full` in the fallback,
and emits `.text.<fn>` sections with dynamic assembler/object support. Measured
KR232 retained loaded bytes: full `printf`/`malloc` 59,504 → 16,466 (72.3%),
`malloc`-only 1,867, weak/strong 3,262, unused-descriptor 3,581, function-drop
29, and `putchar` fallback 235 (vs 3,619 no-GC). Without GC a full-runtime narrow
link still overflows rel16; with GC narrow calls link (16,276 B vs 16,466 far).
KR32 and the raw `krld --gc-sections` flag remain opt-in.

**Follow-through (tasks 120/121/123/125).** V/W/I debug records are attributed to
their function's text section and dropped when GC removes it, so loaded bytes stay
unchanged while files shrink (KR232 full GC 187,450→154,287 B; KR216 `puts`
24,104→7,150 B); no-GC links remain byte-identical. `krc image` now accepts
`--gc-sections` and eager `ar` archives and is byte-identical to `krld`; the
archive no-GC image is 137,459 B, archive GC 1,301 B. KR232's native stng project
now uses far-call package copies staged under `debug-runtime/far` for the
full-runtime fallback; the fileio-first attempt keeps narrow packages, and an
absent `far` directory fails with a named error. Opt-outs are now executed for
the VM guest, display, debugger single-source and project retries. Pre-existing
failures were cleared: KR216's `exceptions.cpp` exit 126 was a hardcoded 4-byte
vptr layout on a 2-byte-pointer target (G-225 fixed); stng's duplicate
`__krc_memory_request` was a redundant `syscall.s` input; the host-build duplicate
block and end-of-program line-step expectation were corrected. Ordinary member
access on a call-returned record was a separate pre-existing miscompile (G-227
fixed). KR32 now also emits per-function `.text.<fn>` sections (task-128):
loaded bytes are unchanged without GC, but GC drops unreachable KR32 functions and
descriptors, and measured runtime savings are 57.6–76.2 KB against the model's
56.6–75.1 KB (puts 75,276→2,067 loaded, atexit 75,356→2,167, display
79,772→5,907); KR32 GC and raw `krld` remain opt-in, and no-GC bytes/addresses
change with section layout and file size grows by one header per function. The
KR216 non-clone display-name collision is fixed with per-object debug identities
(task-129), and GC links now trim debug records: KR232 full GC falls
154,287→40,855 B file and 136,778→23,346 B KDBG at the same loaded bytes (lines
5,031→520, types 61→12, symbols 34→12); KR216 dropped overload records no longer
survive. `.data` remains one section per object; archives remain eager. The
measured tables in §3 remain the planning baseline; the implementation updates
record the final numbers.

## Verdict

The premise is true for **KR32** and **KR216** as the tree's normal link recipes run
today. It is only partly true for **KR232**: the debugger's package path always
links all seven packages (about 3.5 KB loaded), but the 55–56 KB full C library is
linked only after a package-only probe fails, or when a test row names it. The
numbers below are loaded image bytes (allocated non-debug sections), not file size
and not debug payload.

| Target | Runtime loaded by the normal recipe | Share of guest memory | Verdict |
|---|---:|---|---|
| KR32 | **76,976 B** in every image | 0.06% of 128 MiB default RAM (`vm/kr32/docs/isa-v1.md:580`) | Not a memory problem. A per-function split could save 56.6–75.1 KB per image, but that is a size/cleanliness win, not a fit win. |
| KR216 | **26,170 B** payload (26,173 B measured cost) in every image | **39.9% of 64 KiB**, 46.0% of the 0x0200–0xDFFF image/heap region | Real memory problem. Measured `--gc-sections` with existing per-function sections retains 53–9,812 B for C programs and 149–1,106 B for C++ examples once linker defects are worked around. |
| KR232 | **3,467 B** package-only; **~60,242 B** with the full fallback | 0.04% of 128 MiB kernel RAM; package-only 3.4 KB | Full-runtime programs pay 55–56 KB for one monolithic `libc_full` object, and the debugger fallback adds it even for `putchar`-only programs. A per-function split is estimated to save 45.0–60.0 KB there; GC alone already recovers 3.4–3.7 KB (and 60 KB for the `putchar` case). |

**Recommendation: do not start by building a managed library file.** The smallest
viable mechanism is already in the linker: section-level `--gc-sections` over
per-function sections. KR216 already emits `.text.<function>` sections for its C
runtime, so enabling GC (after fixing the defects in §4) delivers the measured
KR216 savings with no new container, archiver or package format. KR232 and KR32
emit one `.text` per translation unit, so the larger split savings require extending
per-function section emission (and `.cpp_except` granularity) to those back ends;
that is still less machinery than introducing lazy archive extraction, an archiver,
`krc image` archive support and new weak-symbol rules. A managed archive is worth
revisiting only if per-function object packaging is wanted for its own sake, or if
per-function `.cpp_except` pruning on KR32 is required without a linker fix.

There is one important correction to the mental model: a library file does not by
itself cause the linker to include only needed members. `krld` currently reads every
member of an `ar` archive and links it as an ordinary object. The documentation says
the opposite (`krc/docs/object.md:192-197`); the implementation and the measurement
in §2.5 show eager inclusion. The toolchain ships no archiver and `krc image` accepts
neither archives nor `--gc-sections`.

## 1. Current runtime composition

All runtime objects were compiled for this report with the canonical Release
`krc`/`krld` (0.2.0, revision `45d4f47`) at the default `-O1`, default (narrow)
calls except where `--far-calls` is shown. The working tree is at HEAD `cf8be59`
plus uncommitted display edits that predate this investigation. `krc` at HEAD
(`cf8be59`) differs from the canonical tools by one KR232-backend commit; a scratch
HEAD build gives `libc_full_far` 49 B smaller (54,927 vs 54,976 text) and C++ program
objects 12–18 B smaller; the conclusions do not change. See [Revision note](#revision-note).

Payloads below are the sum of allocated section payload bytes; link-time alignment
padding is small (for KR32 negligible, for KR232 package fragments 13 B). `file`
is the on-disk object size, dominated by `.debug_info`; loaded bytes exclude debug.

### 1.1 KR32

| Source | Source bytes / lines | Object | `.text` | `.data` | `.cpp_except` | Alloc total | Object file | Text symbols |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| `targets/kr32/runtime/libc.c` | 86,600 / 2,944 | `libc.kro` | 67,596 | 1,595 | 4,300 | 73,491 | 985,912 | 215 |
| `targets/kr32/runtime/display.c` | 7,478 / 258 | `display.kro` | 2,480 | 0 | 340 | 2,820 | 51,993 | 17 |
| `targets/kr32/runtime/crt0.s` | 1,020 / 39 | assembled at link | 84 | 0 | 0 | 84 | — | — |
| `targets/kr32/runtime/fileio.s` | 3,139 / 129 | assembled at link | 184 | 0 | 0 | 184 | — | — |
| `targets/kr32/runtime/eh.s` | 5,119 / 142 | assembled at link | 380 | 8 | 0 | 388 | — | — |
| `targets/kr32/runtime/display_call.s` | 493 / 11 | assembled at link | 8 | 0 | 0 | 8 | — | — |
| **Runtime payload** | | | **70,732** | **1,603** | **4,640** | **76,975** | | |
| **Measured runtime cost in a link** | | | | | | **76,976** | | |

The four `.s` sizes were isolated by differential links (crt0 + one piece + the
same program; see `build/runtime-split/logs/`). `krc -c` rejects KR32 assembly input
(`target 'kr32' does not accept assembly input for -c`), so `krld` assembles these at
link time. The published object sizes are dominated by debug: `libc.kro` carries
284,848 B of `.debug_info`; its loaded allocation is 73,491 B.

`libc.c` is the whole runtime: malloc/free, the string functions, all of `printf` /
`scanf` / stdio, time, locale, qsort, environment, PRNG, the C++ exception and
`dynamic_cast` helpers, the compiler's 64-bit arithmetic and floating helpers, and
the KR32 atomic lock helpers. The largest single functions are `format_output`
(7,876 B), `strftime` (3,236), `scan_text` (3,176), `print_integer` (2,784),
`strtod` (2,280) and `__krc_pair64_divide` (1,408).

**KR32 C++ support** is not a separate library. `krc/sysroot/include` ships only
header-only `array`, `atomic`, `exception`, `functional`, `memory`, `stdexcept`,
`string`, `tuple`, `typeinfo`, `utility` and `vector` (plus C headers and
`kr32/include/kr32/thread.hpp`); there is no `<iostream>`, `<sstream>` or
`<iomanip>` and no compiled libc++ (`krc/docs/stdlib.md:9-12,189-190`). The compiled
C++ runtime is inside `libc.c` (`__krc_dynamic_cast`, `__cxa_*`,
`__krc_eh_matches`, `__krc_run_atexit`, `malloc`/`free`) plus `eh.s` (unwinder) and
the per-function `.cpp_except` descriptors. Vtables and typeinfo are emitted in the
program object as weak data. KR32 emits a `.cpp_except` descriptor (20 B base plus
12 B per protected call site) for **every** function, including C functions, because
the unwinder needs each frame size (`krc/src/backend/kr32_backend.cpp:2638-2653`).
The C runtime has no protected sites, so its 232 runtime functions account for
4,640 B.

Packaging: `libkrcrt.kro`, `display.kro`, `crt0.s`, `fileio.s`, `eh.s` and
`display_call.s` are staged under `stage/sysroot/kr32/lib`
(`krc/CMakeLists.txt:291-323`). `LinkRuntime.cmake` always adds the libc object, IO,
EH, display, display trampoline and startup (`krc/cmake/LinkRuntime.cmake:53-95`).

### 1.2 KR216

| Source | Source bytes / lines | Object | `.text` | `.data` | `.bss` | `.cpp_except` | Alloc total | Object file | Text symbols |
|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
| `targets/kr216/runtime/libc.c` | 30,334 / 1,020 | `libc.kro` | 23,699 | 4 | 268 | 0 | 23,971 | 394,827 | 61 |
| `targets/kr216/runtime/display.c` | 7,471 / 263 | `display.kro` | 1,886 | 0 | 0 | 0 | 1,886 | 51,408 | 17 |
| `targets/kr216/runtime/eh.s` | 3,565 / 123 | `eh.kro` | 175 | 4 | 0 | 0 | 179 | 1,892 | 13 |
| `targets/kr216/runtime/syscalls.s` | 1,887 / 91 | `syscalls.kro` | 81 | 0 | 0 | 0 | 81 | 777 | 9 |
| `targets/kr216/runtime/crt0.s` | 813 / 42 | `crt0.kro` | 53 | 0 | 0 | 0 | 53 | 981 | 6 |
| **Runtime payload** | | | **25,894** | **8** | **268** | **0** | **26,170** | | |
| **Measured runtime cost in a link** | | | | | | | **26,173** | | |

KR216 is the one backend that already emits one `.text.<function>` section per
function (`krc/src/backend/kr216_backend.cpp:2755`; its encoder accepts
`.section .text.<name>` at `krc/src/asm/kr216_encoder.cpp:1283-1284`). The assembly
files remain one `.text` section each. KR216 has no `.cpp_except` in the C runtime;
descriptors are emitted only for functions with protected call sites
(`kr216_backend.cpp:2681-2695`). The `.bss` holds the heap cursor/catch object and
stdin state (`heap_cursor`, `__krc_catch_object`, `stdin_*`); libc `.data` holds
`random_state`; the EH `.data` is `__krc_current_object` and `__krc_current_type`.

KR216's `libc.c` is a reduced C library: no stdio stream objects, no `scanf`, no
floating `%f` conversion; it has display-backed output, malloc, a small string set,
file-API wrappers (SYS 35–39), the exception helpers, `getchar`/`printf`, and the
compiler's arithmetic/float helpers. Largest functions: `printf` 3,840 B,
`__krc_udiv64` 2,068, `print_unsigned_long_long` 2,011, `__krc_urem64` 1,838,
`__krc_mul64` 1,181.

Packaging: the CMake target only copies the five source files into
`stage/sysroot/kr216/lib`; it does not stage prebuilt `.kro` files
(`krc/CMakeLists.txt:370-384`). Every KR216 link recompiles all five sources:
`BuildAndRunKr216.cmake:48-66` compiles `crt0.s syscalls.s eh.s libc.c display.c`
for every row, and the debugger build chain does the same
(`debugger/src/host/build_chain.cpp:217-241`; `project_builder.cpp:978-992`). This is
a build-time cost, not a memory cost, but it is the main thing a prebuilt managed
library would save for KR216.

**KR216 C++** is supported (single inheritance, RTTI within the program, EH) and a
C++ ownership row exists (`krc_run_aggregate_argument_ownership_kr216`); I found no
KR216 exception/RTTI test rows, so the `cpp_exc`/`cpp_rtti`/`cpp_string`/`cpp_vector`
results here are my own probes. There is no iostream and no compiled C++ library, as
for KR32. KR216 defers threads, atomics and TLS (`krc/docs/abi-kr216.md:241-245`).

### 1.3 KR232

| Source | Source bytes / lines | Object | `.text` | `.data` | Alloc total | Object file | Text symbols |
|---|---:|---|---:|---:|---:|---:|---:|
| `targets/kr232/runtime/libc_full.c` (default) | 86,525 / 2,935 | `libc_full.kro` | 54,295 | 1,387 | 55,682 | 1,861,615 | 210 |
| `targets/kr232/runtime/libc_full.c` (`--far-calls`) | same | `libc_full_far.kro` | 54,976 | 1,387 | 56,363 | 1,868,567 | 210 |
| `targets/kr232/runtime/display.c` | 6,764 / 250 | `display.kro` | 1,513 | 0 | 1,513 | 66,420 | 17 |
| `targets/kr232/runtime/display_call.s` | 291 / 10 | `display_call.kro` | 5 | 0 | 5 | 797 | 1 |
| `targets/kr232/runtime/fileio_full.s` | 5,243 / 226 | `fileio_full.kro` | 193 | 5 | 198 | 11,135 | 30 |
| `targets/kr232/runtime/eh.s` | 5,542 / 138 | `eh.kro` | 191 | 4 | 195 | 7,630 | 12 |
| `targets/kr232/runtime/crt0.s` | 928 / 27 | `crt0.kro` | 14 | 0 | 14 | 1,444 | 3 |
| `targets/kr232/runtime/cons_user.c` | 1,094 / 36 | `cons_user.kro` | 324 | 0 | 324 | 13,059 | 3 |
| `targets/kr232/runtime/gfx_user.c` | 2,441 / 76 | `gfx_user.kro` | 971 | 4 | 975 | 36,718 | 8 |
| `targets/kr232/runtime/fb_user.c` | 1,149 / 50 | `fb_user.kro` | 400 | 16 | 416 | 16,592 | 5 |
| `targets/kr232/runtime/input_user.c` | 432 / 14 | `input_user.kro` | 174 | 0 | 174 | 7,219 | 2 |
| `targets/kr232/runtime/syscall6.s` | 800 / 25 | `syscall6.kro` | 33 | 0 | 33 | 1,821 | 1 |
| **Package set payload** (`cons_user`, `display`, `display_call`, `fb_user`, `gfx_user`, `input_user`, `syscall6`) | | | **3,420** | **20** | **3,440** | | |
| **Package-only payload incl. crt0** | | | **3,434** | **20** | **3,454** | | |
| **Full-runtime payload incl. crt0** (far-calls for libc/crt0) | | | **58,797** | **1,416** | **60,213** | | |

The KR232 `.data` holds read-only and zero-initialised data too: the assembler has
only `.text`, `.data`, `.debug_info` and `.cpp_except` sections
(`krc/src/asm/kr232_assembler.cpp:104-138`), and the backend emits data into
`.data`. `.cpp_except` descriptors are emitted only for functions with invoke
regions (`krc/src/backend/kr232_backend.cpp:4047-4059`), so the C runtime has none.

Packaging is different from KR32/KR216. CMake builds seven package `.kro` files into
`stage/sysroot/kr232/lib` (`krc/CMakeLists.txt:330-349`) and copies the full runtime
*sources* into `stage/sysroot/kr232/lib/debug-runtime` (`:350-366`); there is no
prebuilt `libc_full.kro`. `BuildAndRunKr232.cmake` takes a glob of the package
directory and compiles `libc_full.c`/`fileio_full.s` only when a row asks for them
(`:54-111`). The debugger's auto path links startup + all packages
(`debugger/src/host/build_chain.cpp:158-195`); if that probe fails because a libc
symbol is missing, it retries with `libc_full`, `fileio_full` and `eh.s` compiled
wide (`:326-397`; the project builder does the same at
`project_builder.cpp:1276-1375`). The retry adds the full runtime for **any**
missing symbol, including `putchar` and `exit`, which live in `fileio_full.s` rather
than `libc_full.c`.

The full runtime is compiled with `--far-calls` because KR232's direct call has a
16-bit PC-relative displacement; a program calling a function past the ±32 KiB reach
fails to link without wide calls (`krc/docs/krc-user-manual.md:468-480`;
`abi-kr232.md:96`). `libc_full` costs 681 B more text in wide form (54,976 vs
54,295). The kernel's address space is 128 MiB (`abi-kr232.md:380-390`), so this is
an image-size and recipe-complexity cost, not a RAM-fit cost.

**KR232 C++** is the same header-only subset; the full C library supplies `malloc`,
`free`, `__krc_dynamic_cast` and the exception helpers; `fileio_full.s` defines weak
`_Unwind_Resume`, `__krc_current_exception` and `__krc_eh_terminate` stubs so a
non-throwing program can link `libc_full` without `eh.s`, while `eh.s` overrides the
first two strongly (`krc/docs/abi-kr232.md:310-349`; user manual 139–145). The
minimal `libc.c`/`libc_user.c` provide only `putchar_`/`puts_` and are not in the
auto package probe.

### 1.4 What is "large": loaded bytes versus file bytes

The large object files are mostly debug data. Examples: KR32 `libc.kro` 985,912 B
file, 73,491 B loaded; KR232 `libc_full.kro` 1,861,615 B file, 55,682 B loaded;
KR216 `libc.kro` 394,827 B file, 23,971 B loaded. A minimal KR32 image is 1,003,931
B on disk but 77,024 B loaded; a minimal KR216 image is 132,314 B on disk but
26,183 B loaded. The 64 KiB constraint is on loaded RAM; file size matters for
downloads/disk but not for the fit question. Splitting the runtime reduces both
loaded bytes and debug payload if the split is at object/section granularity; the
tables here measure loaded bytes only.

## 2. How runtime code and data enter an image

### 2.1 Build and staging

`krc` compiles one source to one `.kro`; `krld` links objects, `.s` inputs and
archives; `krc image` links objects and `.s` inputs. Neither `krc -c` nor `krld`
links a runtime implicitly (`krc/docs/krc-user-manual.md:1004-1013`).

- **KR32.** CMake compiles `libc.c` to `libkrcrt.kro` and `display.c` to
  `display.kro`; copies the four `.s` files; the build target is `ALL`
  (`krc/CMakeLists.txt:291-323`). The `.s` files are assembled by `krld` at link
  time; `krc -c` refuses them.
- **KR216.** CMake copies sources only (`:370-384`). `BuildAndRunKr216.cmake`
  compiles all five per row; the debugger does the same.
- **KR232.** CMake compiles each package to its own `.kro`; the full runtime remains
  source in `debug-runtime`; `BuildAndRunKr232.cmake` and the debugger compile it
  on demand.

The host `krc_toolchain` library's `link`/`build` API has no archive parameter; only
`krld` reads archive bytes. `krc image` does not: a `.a` input is treated as assembly
and fails with `unsupported instruction '!<ARCH>'` (measured; see §2.5).

### 2.2 Section granularity by target

| Target | Text sections emitted | Data sections | Function descriptors | Function-level GC possible today? |
|---|---|---|---|---|
| KR32 | One `.text.<symbol>` per function after task-128; assembler sections are dynamic | One `.data`; assembler folds `.rodata`/`.bss` into it | One `.cpp_except` per object; 20 B base per function plus 12 B per protected site; pruned per function | **Yes** (measured in task-128); GC stays opt-in and no-GC section layout/file size changes. |
| KR216 | One `.text.<name>` per function for C/C++ objects; one `.text` for hand-written `.s` (`kr216_backend.cpp:2755`) | `.rodata`, `.data`, `.bss`, `.cpp_except` separate | `.cpp_except` only for functions with protected regions; one section per object | **Yes for C** (the measurement); **not yet for C++** because of the linker defects in §4. |
| KR232 | One `.text.<name>` per function after task-112 (dynamic assembler sections); `.data` stays one section per object | One `.data`; no separate `.rodata`/`.bss` | `.cpp_except` only for invoke functions; one section per object | **Yes** (measured in task-112); file size remains debug-heavy. |

Without GC, every section of every input is laid out; a function in a monolithic
`.text` cannot be omitted. With `--gc-sections`, reachability is at section
granularity: the entry symbol's section is the root, and a relocation from a
reachable section marks the target symbol's section
(`krc/src/linker/linker.cpp:275-360`). Debug sections and `.cpp_except` are forced
reachable for any object that keeps at least one section (`:349-359`) — the
`.cpp_except` rule is what breaks C++ programs, and the descriptor section is
object-wide even when the text is not.

`--gc-sections` is a `krld` option (`krld --help`; `krc/src/tools/krld/main.cpp:46,
215-218`) and a debugger setting that defaults to **false**
(`debugger/src/core/tool_settings.cpp:251-255`). No build recipe passes it:
`LinkRuntime.cmake` does not, `BuildAndRunKr216.cmake` does not, and
`BuildAndRunKr232.cmake` does not. `krc image` has no such option (its help lists
only `--target`, `--base`, `--entry`, `--flat`, remap, map, sym, listing and `-o`;
`krc/src/tools/krc/main.cpp:297-309`), so it links without GC even where `krld` is
used elsewhere. I found no test row that exercises `--gc-sections`: two fixtures,
`krc/tests/fixtures/c/gc_main.cpp` and `gc_unused_object.cpp`, encode the intended
object-drop behaviour, but no CMake row references either file. The feature is
effectively untested in the suite.

### 2.3 What the normal link recipes pass

- **KR32** (`LinkRuntime.cmake:30-100`): program object, `libkrcrt.kro`, `fileio.s`,
  `eh.s`, `display.kro`, `display_call.s`, `crt0.s`. The display and EH pieces are
  added unconditionally when present. All are linked; GC off.
- **KR216** (`BuildAndRunKr216.cmake:48-66`): program, `crt0.s`, `syscalls.s`,
  `eh.s`, `libc.c`, `display.c`, compiled fresh; GC off.
- **KR232** (`BuildAndRunKr232.cmake:53-111`; debugger chain): startup, program,
  all packages found in the package directory, optional `libc_full.c` +
  `fileio_full.s` + `eh.s`; `--far-calls` on the full runtime and on the program
  when the row requests it. The debugger's package probe includes all seven
  packages; on failure it adds the full runtime.
- **`krc image`** is used for guest artefacts and the kernel; it links objects and
  `.s` only, with no runtime or archive. Guest programs that need the runtime use
  `krld`/the test scripts.

### 2.4 Weak symbols, packages and ordering

Weak/strong overrides are part of the runtime design, not an accident:

- KR32: `crt0.s` defines weak `__krc_run_atexit` (no-op) and `libc.c` defines it
  strongly; `eh.s` defines weak `__krc_eh_terminate` and `libc.c` defines it
  strongly. The strong definitions must win when the C library is linked.
- KR232: `fileio_full.s` defines weak `_Unwind_Resume`,
  `__krc_current_exception` and `__krc_eh_terminate`; `eh.s` defines the first two
  strongly and `libc_full.c` the last. A program that never throws can link
  `libc_full` + `fileio_full` without `eh.s`; a throwing program must add `eh.s`
  and gets `__cxa_throw` from it (`abi-kr232.md:336-349`).
- KR232 packages are separate objects; `gfx_user` references `fb_flip` in
  `fb_user`, and package objects reference `__kr232_syscall6` in `syscall6`.
  Selecting packages requires dependency closure; selecting members of a package
  additionally requires the weak/strong rules above.

`krld` resolves global/weak definitions after layout: strong overrides weak; a
duplicate strong is an error; multiple weak definitions pick the first reachable
one (`linker.cpp:547-569,669-717`). Local symbols are invisible to other objects.
The **GC reachability pass does not use that resolution**: it builds
`symbol_section` from every defined symbol, including locals, keyed only by name
(`linker.cpp:289-304`). Section 4 shows the consequence.

### 2.5 Archives and managed libraries today

`krld` accepts a Unix `ar` archive (`archive.cpp`). The reader skips the `/` symbol
index, supports GNU long names and yields each member's name and bytes
(`krc/src/linker/archive.cpp:40-71,117-136`). `krld` then pushes **every** member into
the object list as if it had been named on the command line
(`krc/src/tools/krld/main.cpp:264-276`). There is no symbol-index-driven extraction,
no undefined-symbol fixed point and no archive member selection.
`krc/docs/object.md:192-197` states that "a member is linked only when a symbol it
defines is referenced"; that is not the implemented behaviour. `krc image` rejects
archives entirely, and the user manual says the toolchain ships no archiver
(`krc/docs/krc-user-manual.md:1004-1007`).

Measured probe (`build/runtime-split/logs/archive-eager.txt`): an archive containing
`ar_used.kro` and `ar_unused.kro` (the latter defines a 4,096-byte `.data` blob) was
linked with `crt0.s` and `ar_main.kro` (which calls `used` only). The image loaded
4,096 B of data and reported 4 objects, byte-for-byte the same section sizes as
naming both objects explicitly. A second `krc image` run with the archive failed at
`unsupported instruction '!<ARCH>'`. So a "managed library file" today is only a
container; it does not reduce what is included.

## 3. Estimated savings

### 3.1 Scenarios and method

Twelve small programs were compiled for all three targets (`build/runtime-split/src`):

| Scenario | What it uses |
|---|---|
| `min` | `int main(void) { return 0; }` |
| `putc` | `putchar('A')` |
| `printf_int` | `printf("v=%d s=%s\n", 42, "ok")` |
| `printf_float` | `printf("f=%.2f\n", 1.25)` (KR216's printf has no float conversion; the same code path) |
| `malloc` | `malloc(128)` + `free` |
| `cstring` | `strlen`, `strcmp`, `strcpy`, `memset` |
| `file` | `open`, `write`, `close` |
| `display` | `display_puts("hi")` |
| `cpp_string` | `std::string` + `push_back` + `strcmp` |
| `cpp_vector` | `std::vector<int>` + `push_back` + indexing |
| `cpp_exc` | throw a derived object, catch as base, call a virtual |
| `cpp_rtti` | `dynamic_cast<void*>` on a virtual base pointer |
| `cpp_thread` (KR32 only) | `kr32/thread.hpp`: `atomic_int`, `mutex` link coverage |

**Measured:** object/section sizes, current images, current `--gc-sections` images,
the KR216 C++ failures/reorder workaround, the archive probe, and run checks of the
subset in `logs/runs.txt` (all listed current and GC images exit 0 except
`cpp_thread`, whose mutex path needs a guest kernel; current and GC both exit 224,
so the scenario is a link-size probe). Other scenarios were linked but not run.

**Estimated:** per-function split savings for KR32 and KR232. The model
(`build/runtime-split/reach.py`) uses each function's exact byte range (derived from
the object's `.text` symbols; coverage was 100% for every object), follows
relocations from `_start` through functions and monolithic data sections, applies
strong-over-weak resolution, and prices reachable functions plus reachable runtime
data plus (KR32 only) 20 B per reachable function descriptor. It was validated
against the measured KR216 GC images: it predicts `printf_int` runtime text within
about 6 B, `malloc` exactly, and the reordered C++ vector/RTTI images within 2 B.
It assumes **no data splitting** (a whole object's `.data`/`.bss` is kept if any
symbol in it is referenced); data totals are small, so this is conservative.

### 3.2 Measured current images and same-object GC

Loaded bytes, program included. "GC" is `krld --gc-sections` on the **current**
objects; it demonstrates what the existing section granularity can do without any
codegen change.

| Target | Scenario | Current | GC (same objects) | GC reduction |
|---|---|---:|---:|---:|
| KR32 | `min` | 77,024 | 74,196 | 2,828 |
| KR32 | `printf_int` | 77,096 | 74,268 | 2,828 |
| KR32 | `display` | 77,084 | 77,084 | 0 |
| KR216 | `min` | 26,183 | 63 | 26,120 |
| KR216 | `printf_int` | 26,232 | 9,871 | 16,361 |
| KR216 | `malloc` | 26,310 | 654 | 25,656 |
| KR216 | `cpp_exc` | 26,698 | 1,631 | 25,067 |
| KR232 | `min` (packages) | 3,477 | 26 | 3,451 |
| KR232 | `display` (packages) | 3,513 | 1,584 | 1,929 |
| KR232 | `putc` (full) | 60,259 | 238 | 60,021 |
| KR232 | `printf_int` (full) | 60,327 | 56,670 | 3,657 |
| KR232 | `cpp_exc` (full) | 60,907 | 57,444 | 3,463 |

The full 37-row table is `build/runtime-split/logs/tables.md`; raw section listings
are in `results.json`. The pattern:

- **KR32** GC only drops `display.kro` when the program never calls the display
  (2,480 text + 340 descriptors + padding); it cannot touch `libkrcrt`'s 67.6 KB
  `.text`, and it leaves the 4,640 B descriptor table. GC alone saves almost nothing
  here.
- **KR216** GC works well for C because `libc`/`display` are per-function sections.
  It drops whole `syscalls`/`eh` objects when unreachable and drops `.bss` when no
  allocator state is referenced. It **fails** on three of the four C++ scenarios;
  see §4.2.
- **KR232** GC drops unreferenced packages and `eh` (3.4–3.7 KB) from full-runtime
  images, and can drop `libc_full` entirely when the only runtime symbol is
  `putchar` (60,259 → 238). It cannot remove functions inside `libc_full`'s one
  `.text`, so `printf`/`malloc`/C++ full-runtime images remain ~56–61 KB.

### 3.3 Per-function split savings — estimates

KR216 rows marked **M** are measured GC or the measured reorder workaround; **E**
is the model estimate (only `cpp_string`, whose GC link fails on the unused
`_op_add` descriptor). KR32/KR232 rows are all model estimates. "Current runtime" is
measured current image minus the program object's payload; "Split runtime" is the
estimated runtime retained by a per-function split (text + data + descriptors).

#### KR32 (per-function split model; 128 MiB target)

| Scenario | Current runtime | Split runtime | Saving | % of runtime |
|---|---:|---:|---:|---:|
| `min` / `putc` / `cpp_thread` | 76,976 | 1,831 | 75,145 | 97.6% |
| `printf_int` / `printf_float` | 76,976–76,978 | 20,399 | 56,577–56,579 | 73.5% |
| `malloc` | 76,976 | 2,455 | 74,521 | 96.8% |
| `cstring` | 76,976 | 2,779 | 74,197 | 96.4% |
| `file` | 76,979 | 2,351 | 74,628 | 96.9% |
| `display` | 76,977 | 2,059 | 74,918 | 97.3% |
| `cpp_string` | 76,979 | 3,207 | 73,772 | 95.8% |
| `cpp_vector` | 76,977 | 2,955 | 74,022 | 96.2% |
| `cpp_exc` | 76,976 | 3,387 | 73,589 | 95.6% |
| `cpp_rtti` | 76,976 | 1,943 | 75,033 | 97.5% |

The split runtime is dominated by data (1,595 B) for every row except the C++
rows that also pull `eh.s`'s 8 B. On `min`, the only text retained is `crt0.s` (84)
plus libc's strong `__krc_run_atexit` (132); the 1,595 B is libc's whole `.data`
(the atexit list and string tables), kept because the model does not split data.
A per-function **archive with lazy extraction** would not pull libc's strong
`__krc_run_atexit` because `crt0.s` already defines a weak one; that could shrink
`min`/`putc`/`display`/`cpp_rtti`/`cpp_thread` by another ~1.7 KB, but it would also
change atexit semantics (see §4.3).

If per-function `.text` is introduced but `.cpp_except` remains one section per
object, add `4,640 − reachable descriptors` back: `min` becomes ~6.4 KB (still 91.6%
saving) and `printf_int` ~24.7 KB (67.9% saving). Most of the 4,640 B descriptor
table is unused on small programs; pruning it is the main extra gain from
per-function objects on KR32.

#### KR216 (measured; 64 KiB target)

| Scenario | Current runtime | Split runtime | Saving | % of runtime | Basis |
|---|---:|---:|---:|---:|---|
| `min` | 26,173 | 53 | 26,120 | 99.8% | M |
| `putc` | 26,173 | 228 | 25,945 | 99.1% | M |
| `printf_int` | 26,173 | 9,812 | 16,361 | 62.5% | M |
| `printf_float` | 26,173 | 9,812 | 16,361 | 62.5% | M |
| `malloc` | 26,173 | 517 | 25,656 | 98.0% | M |
| `cstring` | 26,173 | 756 | 25,417 | 97.1% | M |
| `file` | 26,173 | 213 | 25,960 | 99.2% | M |
| `display` | 26,173 | 289 | 25,884 | 98.9% | M |
| `cpp_string` | 26,173 | 1,077 | 25,096 | 95.9% | E |
| `cpp_vector` | 26,173 | 793 | 25,380 | 97.0% | M (reorder) |
| `cpp_exc` | 26,173 | 1,106 | 25,067 | 95.8% | M |
| `cpp_rtti` | 26,173 | 149 | 26,024 | 99.4% | M (reorder) |

KR216 is where the savings matter. `printf` is the expensive case: `format_output`,
the `print_*` family and the 32/64-bit divide/remainder helpers retain ~9.8 KB,
still 62.5% less than the always-loaded 26.2 KB. `malloc` retains just allocator,
`free` and the 268 B `.bss` heap state (517 B). C++ without exceptions is 149–1,077 B
after the linker fixes; exception handling retains the `eh.s` walk plus `__cxa_*`
and `malloc` (1,106 B).

Heap space freed (measured `--map`, `__heap_start` to the 0xE000 stack limit;
kernel guard band excluded):

| Scenario | Current `__heap_start` | Current heap | GC `__heap_start` | GC heap |
|---|---:|---:|---:|---:|
| `min` | 0x686C (26,732) | 30,612 B | 0x0240 (576) | 56,768 B |
| `printf_int` | 0x68A0 (26,784) | 30,560 B | 0x2898 (10,392) | 46,952 B |
| `malloc` | 0x68EC (26,860) | 30,484 B | 0x0492 (1,170) | 56,174 B |

This is roughly 16–26 KB of additional heap and leaves the C++ programs far more
headroom; it directly addresses the R17/G-021 concern that a stdio layer may not fit
in 64 KiB (`migration.md:1022`; `gaps.md:77,176`), although the remaining `printf`
cost is still ~9.8 KB and a full libc stdio layer is not measured here.

#### KR232 (per-function split model; 128 MiB target)

| Scenario | Current runtime | Split runtime | Saving | % of runtime |
|---|---:|---:|---:|---:|
| `min` (packages) | 3,467 | 14 | 3,453 | 99.6% |
| `display` (packages) | 3,469 | 146 | 3,323 | 95.8% |
| `putc` (full) | 60,240 | 218 | 60,022 | 99.6% |
| `printf_int` / `printf_float` | 60,240–60,242 | 15,248 | 44,992–44,994 | 74.7% |
| `malloc` | 60,242 | 1,851 | 58,391 | 96.9% |
| `cstring` | 60,242 | 697 | 59,545 | 98.8% |
| `file` | 60,245 | 1,744 | 58,501 | 97.1% |
| `cpp_string` | 60,242 | 2,481 | 57,761 | 95.9% |
| `cpp_vector` | 60,243 | 2,288 | 57,955 | 96.2% |
| `cpp_exc` | 60,241 | 2,343 | 57,898 | 96.1% |
| `cpp_rtti` | 60,241 | 260 | 59,981 | 99.6% |

Same caveats: data is monolithic per object (libc_full's 1,387 B and fileio_full's
5 B stay whenever referenced); the KR232 C runtime has no descriptors. The `putc`
row is already achievable with current-object GC (60,259 → 238) because `putchar`
lives in `fileio_full`, not `libc_full`; the model's 218 is the same set of
functions. `min` and `display` are package-only rows; current GC already reduces
`min` to 26 B and `display` to 1,584 B, while per-function splitting would take
`display` from 1,584 to ~190 B (runtime 146 + program 44).

Actual GC on current objects gives 56.6–56.8 KB for full-runtime programs, i.e. it
removes packages and `eh` but leaves `libc_full`'s 55 KB; the per-function estimate
is the additional gain from function sections inside `libc_full`.

### 3.4 Sensitivity: granularity, data, descriptors, far calls

- **Per-file versus per-function.** Splitting the existing `libc.c`/`libc_full.c`
  into a handful of files only helps if each file is a coherent subsystem and the
  linker drops whole files. An illustrative grouping of the measured functions
  (printf/print/scan/fopen/… in one "format/stdio" object) is 22,960 B on KR32 and
  19,573 B on KR232 before its core dependencies; a single "core/misc" group is
  31,944 B on KR32 and 26,328 B on KR232. `printf` therefore still needs roughly
  20–25 KB in a coarse grouping (vs 18.5/13.8 KB per-function), and `malloc` can fall
  from a 74.5/58.4 KB saving to a 40–43/32–34 KB saving if the allocator shares an
  object with string/time/compiler helpers. The per-function table is the upper
  bound; fine-grained sections (or per-function objects) are what approach it.
- **Data.** The model keeps a whole data section if any symbol in it is referenced.
  Runtime `.data` is 1,595 B (KR32), 1,387 B (KR232), plus 268 B `.bss` (KR216). A
  per-variable data split could save at most those amounts; it is a second-order
  improvement and much harder to attribute for shared state (heap, errno, stdio
  streams, atexit list, typeinfo). KR216 already gets the `.bss` drop for free when
  no allocator is used because `.bss` is its own section.
- **Descriptors.** KR32's per-function 20 B descriptor is 4,640 B of runtime. Per-
  function objects drop unused descriptors; per-function `.text` sections with one
  object-wide `.cpp_except` do not (see above). KR216/KR232 C runtimes have no
  descriptors, so this only affects C++ program objects and KR32.
- **Far calls.** `libc_full_far` is 681 B larger than the narrow build. If splitting
  brings typical full-runtime images below the 16-bit call reach (±32 KiB), programs
  could avoid `--far-calls`; `printf` at ~15 KB plus a C++ program may still fit,
  while a large user program may not. The debugger/project-builder currently
  recompiles the program and runtime wide on any fallback; a per-function library
  could compile narrow by default and widen only when the link says so. That is a
  recipe/build-time simplification, not a measured memory number here.
- **Debug/file size.** GC keeps all debug records of an object that retains any
  section; a per-function split (or per-function debug filtering) would also shrink
  `.kdbg` and file size. The KR216 `min` image shrinks from 132,314 to 21,373 B on
  disk even with current-object GC, but the loaded saving is the 26,120 B above.
- **Build cost.** Per-function *objects* mean 215/210/61 compile units for the three
  libcs (plus display/malloc support) or a compiler mode that emits them from one
  source; **neither exists**. Per-function *sections* keep one compile per source
  and need back-end/assembler/linker work only. Per-function objects would raise
  link inputs and package complexity; a prebuilt library would save the KR216/
  KR232 per-link runtime compiles, but that is a build-time argument, not a memory
  one.

### 3.5 Model limitations

The model uses static relocation reachability, not a full call graph from source:
it does not see indirect calls through runtime data tables (none were found in the
C runtime data sections), does not root `.init_array`/`.fini_array` directly, and
assumes each function is an indivisible section (no inlining; `-O1` has no inlining
per `optimize.md`). The scenarios have no global constructors; global ctors are
compiled into the `main` wrapper and would be reached from `_start` -> `main`.
Alignment is simulated; KR216 validation was within a few bytes. The data costs are
upper bounds. `krc` at HEAD differs slightly from the canonical tools used for the
tables (see Revision note).

## 4. Feasibility, risks and the smallest viable design

### 4.1 Design options

| Option | Work | Savings | Main risks |
|---|---|---|---|
| A. Enable `--gc-sections` on current objects | Wire option into recipes/debugger, fix linker defects; no codegen | KR216: measured 16–26 KB saved for C; C++ retains 149–1,106 B after fixes. KR232: 3.4–3.7 KB on full images; 60 KB for `putc`; package-only already 26 B/1.58 KB. KR32: 2.8 KB (display only). | C++ GC failures (§4.2); no function-level split on KR32/KR232; GC currently untested. |
| B. Function sections + GC (KR32/KR232) | Back-end emit `.text.<fn>`; assembler/object support; `.cpp_except` pairing; linker fix | Per-function estimates above: KR32 56.6–75.1 KB, KR232 45.0–60.0 KB; no archive/archiver. | Assembler refactor (KR32 fixed 3 sections; KR232 fixed 4); descriptor/GC defects; image/golden changes; data remains monolithic. |
| C. Per-function objects + managed archive | Split sources/objects; archiver; lazy extraction; `krc image` support; weak rules; package/install changes | Similar to B, plus KR32 descriptor pruning (up to ~4.6 KB more) and optional lazy parse. | No archiver today; current archives eager; weak/startup semantics; hundreds of members; build cost; debug/symbol/test churn; biggest scope. |
| D. Coarse subsystem files (per-file split) | Split libc into coherent files; linker/file inclusion | Less than B; `printf` still ~20–25 KB, `malloc` may share a core group; no function granularity. | Source churn; shared static state and helpers must become internal interfaces; limited gain. |

**A is the smallest viable step and should come first on all targets.** It needs no
new file format, no source split and no archive. For KR216 it is enough to capture
nearly all of the possible saving; for KR232 it captures the cheap package/EH and
`putc` wins and makes the remaining `libc_full` cost explicit. For KR32 it is only a
2.8 KB win until B or C is done.

**For KR232, B is the best next step** if the 55 KB full library cost is to be
removed: extend the KR232 back end/assembler to emit per-function text sections (the
linker already merges arbitrary section names; the KR216 encoder is the working
pattern). For **KR32, B is more invasive** because its assembler has only three fixed
sections and every function carries a descriptor; C (per-function objects) may be
competitive there, but it requires the archive/lazy-extraction work first. **For
KR216, B/C add almost nothing over A**: its C runtime is already per-function
sections, and the hand-written `syscalls`/`eh`/`crt0` total only 309 B of text
(53 + 81 + 175), so per-function objects for those would save at most ~250 B, while
its C++ program-object failures still need the same linker fix.

### 4.2 Linker defects found during the GC prototype

Two concrete failures on KR216 (both reproduced in `build/runtime-split/logs/
kr216-gc-cpp-failures.txt`) plus a coverage gap:

1. **Local symbols shadowing globals in the GC name map.** `eh.kro` has a *local*
   label `__krc_eh_terminate`; `libc.kro` has the global function. The GC map is
   built with `emplace` from all symbols (locals included), so `eh`'s local wins if
   `eh.kro` is earlier in the link. A program that references
   `__krc_eh_terminate` (e.g. a `noexcept` cleanup pad in `cpp_vector`/`cpp_rtti`)
   marks `eh`'s text, not `libc`'s `.text.__krc_eh_terminate`; then the final
   canonical definitions table cannot resolve it, and `krld` reports
   `undefined symbol '__krc_eh_terminate'`. Reordering the inputs so libc precedes
   eh makes both images link and run (vector 2,109 B, RTTI 538 B), proving the
   cause. The fix is to build the GC target map with the same rules as the final
   resolution: locals only resolve within their object; globals/weaks use the
   strong-over-weak, first-definition table.
2. **Kept `.cpp_except` references dropped functions.** `.cpp_except` is forced
   reachable for every object that keeps any section, but its relocations are not
   traversed for reachability. On KR216 `cpp_string`, the unused `operator+`
   (`_op_add`, 190 B) has a descriptor; `_op_add`'s `.text` is unreachable and
   dropped, but its descriptor is kept and its function-start relocation then fails:
   `symbol '_op_add' is defined but has no address in the image`. Reordering does
   not fix this. Options: emit a per-function descriptor section (e.g.
   `.cpp_except.<fn>`) and keep it only with `.text.<fn>`; or prune descriptors in
   the linker after text GC; or treat descriptor references as keep-edges (this
   keeps all functions that have descriptors and largely defeats GC on C++).
   The same defect will appear on KR32/KR232 as soon as their `.text` becomes
   per-function.
3. **GC coverage is unproven.** No test row exercises `--gc-sections`. The current
   `symbol_section` map, `.cpp_except` special case and `--init_array` handling need
   unit/link/run coverage before enabling it by default.

Additional GC/root questions to decide before enabling broadly:
- `.init_array`/`.fini_array` are not rooted by the GC pass; generated constructors
  are called from the `main` wrapper, but hand-written arrays or future constructor
  registration could be dropped. The linker should define `__init_array_start/end`
  after GC; currently it does, but no array entry is a root.
- Weak definitions and atexit: the final definitions table handles strong-over-weak,
  but the GC map does not. A lazy archive would make this worse: `crt0.s`'s weak
  `__krc_run_atexit` would normally suppress libc's strong member in a classic
  archive, silently disabling atexit registration. If archives are pursued, either
  force the strong member when `atexit` is referenced or remove the weak default and
  always link a small atexit object.
- KR232's weak unwinder stubs (`fileio_full`) vs strong `eh.s` need explicit
  throw/no-throw tests under GC and under any lazy archive.
- Synthetic symbols (`__heap_start`, `__krc_eh_start`, `__init_array_start`, …) are
  added after GC; they are not in the GC map and are fine as targets only if the
  referencing section is already reachable. Keep that behaviour.

### 4.3 Risks specific to a managed archive

1. **Eager reader.** Every member is included today. Lazy extraction requires new
   linker logic: archive symbol scanning/index, undefined-symbol worklist, member
   pull order, weak/strong resolution, `--whole-archive`-like escape, dependency
   closure (packages), and deterministic order. None exists.
2. **No archiver; `krc image` accepts eager archives.** `ar` is external and not
   produced by this tree; `krc image` now expands archive members eagerly and
   supports `--gc-sections`, but lazy extraction and `--whole-archive` do not
   exist. A "managed" file would need producer,
   consumer, index, deterministic timestamps/order, CRC/build-ID considerations,
   install/staging and release-verifier coverage. The KRO `ArchiveMember` kind is
   defined but unused; the current archive is the `ar` container.
3. **Weak/startup semantics** as above; the KR32 `__krc_run_atexit` case would change
   behaviour for a program that does not directly name `atexit`. The KR232 unwinder
   weak/strong pair is safe only if the throw path pulls `eh`; test both.
4. **Members are whole objects.** A per-function member only helps if the library is
   split per function; an object containing several functions still pulls all of
   them. Without per-function text sections/objects, a managed archive buys nothing
   over naming the same files.
5. **Program objects are not in the library.** The KR216 `cpp_vector`/`cpp_rtti`
   failures come from the local/global name collision in the runtime objects
   (`eh.kro`'s local `__krc_eh_terminate` vs `libc.kro`'s global), and `cpp_string`
   from the program object's `.cpp_except` descriptor for unused `_op_add`; neither
   is fixed by changing runtime packaging. The linker fix is required for C++
   regardless.
6. **Debug/golden/determinism/build cost.** Per-function objects or sections change
   section layout, symbol addresses, `.kdbg`, image bytes and any golden tests;
   hundreds of objects increase build/link cost; package/install paths, docs and
   release verification change. Public target headers need not change for a C
   runtime split, and the C++ library is header-only, but the staged
   `stage/sysroot/*/lib` layout, the debugger's fallback source paths and the manual
   all name the current files.

### 4.4 Non-obvious interactions

- **KR232 fallback logic is the biggest cheap win.** `putchar` and `exit` are in
  `fileio_full.s`, not `libc_full.c`; a `putchar`-only program currently triggers
  the full fallback and loads ~60 KB, while GC or a `fileio_full`-only retry needs
  238 B. Try `fileio_full` first when only these symbols are missing, and keep
  `libc_full` for `printf`/`malloc`/string/C++.
- **KR216 `printf` dominates the remaining runtime.** Even after GC, ~9.8 KB of
  26.2 KB remains for `printf`; the formatter and divide/remainder helpers are the
  next target, not the library mechanism. If R17/stdio is revisited, measure a
  trimmed formatter or `-Os`; this report does not.
- **KR32 is memory-rich.** 76,976 B is 0.06% of 128 MiB; the same split work there
  is justified by image/file size, debug cleanliness or uniformity, not by fit.
  Do not let KR32's lower urgency block the KR216 win.
- **KR232 is memory-rich too.** The 55 KB library is a small fraction of 128 MiB;
  the case for splitting is image/far-call/build simplicity and the debugger
  fallback experience, not RAM exhaustion.
- **Threads/TLS.** KR32 has `thread_local`/TLS and header-only `thread.hpp`; the
  runtime has no compiled thread library. KR216 defers threads/atomics/TLS and
  KR232 has no thread surface. TLS sections are ordinary sections for GC; no extra
  runtime split is needed, but any archive/section change must keep `.tls` and
  `.init_array` handling intact.
- **RTTI/vtables.** Vtables and typeinfo are weak program data; they are not in the
  runtime library. GC must root them through the referencing code/data; the model
  follows program data relocations, and KR32/KR232 C++ GC succeeded with current
  objects. Cross-TU weak type identity must keep choosing one definition
  (`linker.cpp:691-697`).

### 4.5 Recommended sequence and next steps

1. **Fix linker GC and add tests (blocking all GC use).**
   - Make GC target resolution use canonical definitions (skip locals except within
     their object; strong-over-weak; first-definition order). Test a local/global
     name collision like `eh.kro`'s `__krc_eh_terminate` vs `libc.kro`'s.
   - Resolve `.cpp_except`: per-function descriptor sections or pruning; test an
     unused function with a descriptor (`operator+` in `cpp_string`), a throwing
     program, and a program with destructor cleanup.
   - Add `--gc-sections` unit/link/run rows for C, C++ EH, weak/strong (KR32 atexit,
     KR232 unwinder), `.init_array`, and archive input. Verify no-GC output is
     unchanged.
2. **Enable GC on KR216.** After the fixes, wire `--gc-sections` into
   `BuildAndRunKr216.cmake` and the debugger chain (or default the debugger option
   on); keep an opt-out. Re-run the KR216 C++ rows and record the measured retained
   sizes. KR216's C runtime already has the right section granularity; this is the
   high-value/low-scope change.
3. **Enable GC on KR232 immediately for the cheap wins, then add per-function
   sections.** GC alone drops unused packages/EH and fixes the `putchar` fallback;
   make the fallback try `fileio_full` before `libc_full`. Then add `.text.<fn>`
   emission to `kr232_backend.cpp`/`kr232_assembler.cpp` (dynamic sections; mirror
   KR216), handle `.cpp_except`, and measure `libc_full` splitting and whether
   narrow calls become viable.
4. **Enable GC on KR32 only as an opt-in/after B.** Current GC gives 2.8 KB.
   Adding function sections requires the KR32 assembler's fixed Section enum to
   become dynamic and needs descriptor handling; decide between B and C after
   KR216/KR232 experience. If C is chosen, build the archive producer/consumer
   abstraction and weak/startup tests first.
5. **If the managed library is still wanted:** define the member granularity
   (per-function is the only one that reaches the estimates), add a deterministic
   archiver/index, lazy extraction, `krc image` support, and explicit weak/startup
   rules; start with KR32 or KR232, not KR216. Measure member pull/link time and
   compare with B; do not ship both mechanisms without a reason.
6. **Documentation and gates.** Correct `krc/docs/object.md:192-197` or implement
   lazy extraction; update the user manual's "no archiver" statement if changed;
   add an ADR for the object/section/archive change (per the project rules);
   record the revision and re-measure after the chosen changes; re-run the image/
   golden rows and the family gate.

### 4.6 Open questions

- Should KR216 C++ GC be in the first slice, or is a C-only GC default acceptable
  while the C++ defects are fixed? (The defects are in program objects, not runtime;
  C-only would leave the C++ improvement unclaimed.)
- Do we need per-variable/data data splitting? If yes, what is the model for shared
  state (heap, `krc_errno`, stdio streams, atexit handlers, typeinfo)? The measured
  upper bounds are 1.6/1.4 KB on KR32/KR232 and 0.27 KB on KR216.
- Is the goal for KR232 image size, far-call avoidance, debugger build speed, or
  uniformity? RAM is not tight; the answer changes the priority relative to KR32.
- Are weak defaults (`__krc_run_atexit`, KR232 unwinder stubs) required to remain
  weak, and what atexit/unwind behaviour must a lazy library preserve?
- Do we want to revisit R17/G-021 (stdio on KR216) now that ~16 KB of heap can be
  reclaimed for `printf`? The report does not measure a stdio layer.
- Image/layout churn: which goldens/tests pin runtime addresses or `.kdbg` contents?
  The parity corpus is source-level; test goldens and symbol-dump rows need review.
- Should `krc` gain `-ffunction-sections`/`-fdata-sections`-style control, or should
  per-function emission be the target default? (A default changes all objects.)
- Is `krc image` expected to be able to produce runtime-linked guest images, or is
  `krld` the only path? Any archive/GC feature needs a decision for both.

## 5. Assumptions and revision note

- **Tools/date.** Canonical `bin/krc.exe` and `bin/krld.exe`, 0.2.0, Release, revision
  `45d4f47`, MSVC 19.52.37029.0, Windows x64. `krc` was invoked at the default
  `-O1`; target codegen is deterministic for the same inputs and options. The
  working tree is HEAD `cf8be59` plus pre-existing uncommitted display edits in
  `krc/targets/kr32/runtime/display.c` and `display_call.s`; the scratch display
  object was compiled from those current sources. Other modified files in the tree
  are not runtime inputs and were not touched.
- **Revision note.** HEAD `cf8be59` ("Give caller-saved homes first claim on kr232
  values") changes only `kr232_backend.cpp` relative to the canonical tools. A
  scratch HEAD build (`build/runtime-split/krc-head`) produced `libc_full_far` at
  54,927 B text / 56,314 B alloc (49 B smaller than canonical) and C++ program
  objects 12–18 B smaller; `display`, packages, `fileio_full`, `eh`, `crt0` are
  unchanged. The KR232 table is therefore within ~50 B of HEAD; re-measure after
  rebasing the canonical tools.
- **Loaded bytes.** Sum of allocated non-debug, non-`.kdbg` sections reported by
  `krld --print-size`; debug is excluded. `.cpp_except` is allocated and is
  counted. Section payload tables exclude link alignment padding; measured image
  totals include it. Image file sizes are noted separately and are not memory.
- **Scenarios.** Small synthetic programs, not the full test corpus. `printf_float`
  on KR216 exercises the same printf path (KR216 has no float conversion).
  `cpp_thread` is a link-size scenario; its mutex path needs a guest kernel and is
  not a run check. `file` images were linked but not run with a filesystem root.
- **Model.** Per-function text/data reachability from `_start`; all runtime data
  sections are treated as monolithic; KR32 descriptors are 20 B per reachable
  C function; alignment is simulated. Validated against measured KR216 GC images
  (within a few bytes for C; within 2 B for the reordered C++ vector/RTTI images).
- **No change to tracked code.** Only this report and scratch files under
  `build/runtime-split/` were created.

## Evidence and scratch paths

All under `build/runtime-split/` unless noted:

| Path | Contents |
|---|---|
| `measure.py`, `src/`, `img/`, `obj/` | Scenario sources, compiled objects and current/GC images |
| `results.json` | Per-scenario link results, section listings, GC exit/status |
| `reach.py`, `reach_specs.py`, `reach.json` | Per-function reachability model and outputs |
| `logs/measure.log`, `logs/reach.log` | Run logs |
| `logs/tables.md` | Generated savings tables and full current-vs-GC table |
| `logs/composition-table.md` | Runtime object composition rows |
| `logs/archive-eager.txt` | Archive eager-inclusion probe and `krc image` archive rejection |
| `logs/kr216-gc-cpp-failures.txt` | KR216 C++ GC failures and reorder measurements |
| `logs/runs.txt` | Run exit codes for current/GC images |
| `logs/kr32-*.s`, `logs/kr216-libc.s`, `logs/kr232-libc.s` | Generated assembly used to inspect `.cpp_except` emission |
| `krc-head/` | Scratch HEAD `krc` build used for the revision delta |

Reproduction highlights:

```powershell
python build\runtime-split\measure.py    # compile + link all scenarios; writes results.json
python build\runtime-split\reach.py      # run the per-function model; writes reach.json
# Differential KR32 assembly sizes: link crt0.s + one piece + the same program and
# compare --print-size .text; see logs/.
# KR216 GC: krld --entry=_start <program> <crt0> <syscalls> <eh> <libc> <display> ^
#           --gc-sections --print-size -o image
```

**Measured versus inferred, one line each.** Section/object sizes, current image
sizes, same-object GC, KR216 GC retained sizes, C++ GC failure messages, reorder
images, heap starts, archive eager behaviour and run exits are **measured**. KR32
and KR232 per-function savings, KR232 descriptor-free split totals, the KR216
`cpp_string` retained size, and all "functional group" sums are **estimated from
measured function sizes and reachability**. Per-function section/object effort,
far-call relief and build-cost claims are **inferred from the code and object
data**, not prototyped end to end. The smallest viable design recommendation rests
on the measured KR216 result plus the measured archive/GC limitations; the KR32/
KR232 split designs were not built.
