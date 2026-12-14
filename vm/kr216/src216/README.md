# src216 — guest code

Everything under this directory is compiled **for kr216**, by `krc` configured with
`--target=kr216` and the target sysroot. It is never compiled by the host toolchain and
never linked into the emulator, the disassembler, the loader or the test harness.

## What belongs here

- Hand-written assembly programs and their sources, the ones the emulator's conformance
  suites run and whose expected output the host tests check.
- C programs written to exercise the ABI, the frame instructions, exceptions, and the
  display-backed stdio.
- Guest-side test scaffolding: a guest program's own `main`, and any helper it needs.

## Guest I/O

A guest program's stdin and stdout are the host text display: `putchar`, `puts`, `printf` and
`getchar`/`getc` go through SYS 5 (`../kr216-display.md` §8). The console device is the debug
serial port; a program writes it explicitly with `__krc_debug_write` or `__krc_write`, and the
test harness checks the two streams in separate sections (`console:` and `display:`).

## What does not belong here

- The emulator, FPU, decoder, disassembler, image loader, debug interface, CLI tools or any
  host test — those are `src/` and `tests/`, compiled by the host toolchain.
- The kr216 runtime: `crt0`, libc and the exception runtime live in
  `../../krcompiler/targets/kr216/` (D32). A guest program here links against that runtime;
  it does not define or copy it.
- Host headers. A `#include` of anything under `src/` or `include/` is a boundary violation
  and the boundary check fails on it.

## How it is built

Each program is a CTest row, not a host build target. `tests/CMakeLists.txt` registers it through
`cmake/BuildGuestProgram.cmake`, which compiles the program and the runtime with
`krc --target=kr216`, links the objects with `krld --gc-sections`, and runs the image under
`kr216`. GC is the default because the runtime is per-function sections; a row can pass
`GC_SECTIONS=OFF` to keep the full runtime. The hello and file-API rows assert that the
default image has no `malloc` symbol while `kr216_guest_gc_opt_out` and
`kr216_guest_file_io_nogc` keep it. The image lands in the build tree and is never
committed.

The rows are opt-in: `-DKR216_BUILD_GUEST_TESTS=ON` at configure, because `krc` and `krld` come
from a separate checkout and `cmake/KrGuest.cmake` resolves them. Without the flag the suite is
the 11 host tests only. The build commands are in `../README.md`; the gate record is in
`../kr216-impl.md` §9.

`display.c` exercises the display wrappers, `stdio.c` exercises stdio over the display (printf,
getchar, getc, EOF and the debug serial split), `memory.c` exercises the SYS 6 family memory
hypercall (memcpy/memmove/memset plus the malformed-request statuses), and `guest_tictactoe`
builds `../../krcompiler/examples/tictactoe.cpp` with no shims. A row that asserts text names
the expected screen text with `EXPECT_DISPLAY`; scripted line-editor input uses `DISPLAY_INPUT`,
one line per `|`.
