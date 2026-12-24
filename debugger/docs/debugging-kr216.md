# Debugging kr216

How to build krdbg with the optional kr216 adapter and debug a `K216` image.
The presets and the packaged artifacts build with every VM adapter off; this
page covers the adapter-enabled build.

## What you need

- Windows: Developer PowerShell for VS 18 (it puts `cl`, CMake and Ninja on
  `PATH`). Linux: the GCC, CMake, Ninja and SDL2 packages from the family guide.
- The installed KRCompiler package. `CMakeLists.txt` requires `krc-debug` and
  `krc-toolchain`; `scripts/gate-windows.ps1` finds the prefix in `KRG_PREFIX`,
  `KRG_KRC`, or `../build/family-prefix`.
- The sibling `../kr216` tree (the adapter links its core).
- The fixtures are committed under `tests/fixtures/kr216/`; no compiler is
  needed to load them. Regenerating them needs the in-tree `krc`/`krld` built for
  kr216 (see the fixture README and `regenerate.ps1`).

## Build and start

There is no kr216 CMake preset. Configure with the adapter option and the
sibling tree named explicitly (the same contract as the other adapters: `OFF`
by default, and `ON` with a missing tree stops configuration naming the path):

```powershell
# Developer PowerShell for VS 18, from this repository
cmake -S . -B build/kr216-check -G Ninja `
      -DKRDBG_KR216_ADAPTER=ON -DKRDBG_KR216_ROOT=C:/Users/kevin/repos/kr216 `
      -DCMAKE_PREFIX_PATH=C:/Users/kevin/repos/build/family-prefix `
      -DCMAKE_BUILD_TYPE=Debug
cmake --build build/kr216-check --target krdbg_demo
build\kr216-check\krdbg_demo.exe tests\fixtures\kr216\session.kr216 --source-root .
```

The fixtures record their source paths relative to the repository root, so
`--source-root .` from the repository root opens `src/symbols_c.c`. The demo
defaults `--source-root` to the current directory when it is not given.

`krdbg_demo` opens Home with no arguments (recents, Continue, unified Open File,
catalog examples and the target selector). `--kr216 FILE` loads an image on the
command line without showing Home; the picker's default filter accepts `.kr216`
images, C/C++/assembly sources and project documents, with the other VM images
one filter away. kr216 has no kernel/privilege split and deliberately has no
boot/kernel group (owner-decided documented limitation, G-263(c)).

## Fixtures

| Fixture | Use |
|---|---|
| `loaded.kr216` | layout, memory regions, register/memory round-trips, variable-length disassembly, step/run/reset |
| `session.kr216` | globals and an aggregate, a three-frame ENTER chain with frame-relative locals, console output and input, exit code 7 |
| `session_o1.kr216` | the same sources optimized at `-O1`: direct `[SP+N]`/LEA frame operands for the frame-label tests |
| `symbols_cpp.kr216` | a class member function's `this` and locals, and a member global's type record |
| `symbols_asm.kr216` | a hand-written `_start` with no KDBG records calling a C helper that has source lines |

`tests/fixtures/kr216/README.md` records each fixture's source and build
recipe. `tests/fixtures/kr216/regenerate.ps1` rebuilds the committed images.
`CheckFixtureDrift.cmake` compares them byte for byte, and CTest runs it as
`krdbg_kr216_fixtures_match_source` when `KRDBG_KR216_KRC` and
`KRDBG_KR216_KRLD` are set at configure time.

## What the adapter exposes

Everything below is the kr216 machine (`../kr216`), not a krdbg-specific model.

| Capability | Detail |
|---|---|
| Target identity | KDBG target ID 4, 16-bit addresses and pointers, little-endian (`../kr216/include/kr216/image.h`: `kTargetId = 4`; the payload records a 2-byte pointer) |
| Memory | 64 KiB; the image's allocated sections are the memory regions. A debugger range is all-or-nothing and refuses the two windows the machine faults: the null page (`0x0000`–`0x00FF`) and the reserved window (`0xFF80`–`0xFFFF`). The I/O window (`0xFF00`–`0xFF7F`) is readable as raw bytes through this path; its device registers behave only through the machine, so the console is driven through `IComPort` (`kr216-isa.md` §2.3, §14) |
| Registers | R0–R15. R0 and R1 read as the constants 0 and 1 and are not writable; R11 is FLAGS, R12 EFP, R13 FP, R14 PC, R15 SP. Reserved flag bits 6–15 read as zero and writes are masked |
| Float | F0–F3 as binary64 bit patterns (`kr216-isa.md` §2.1) |
| Flags | Z, N, C, V, I, T — one row each, all writable (`kr216-isa.md` §2.2) |
| Instructions | Variable length, 1–6 bytes; the disassembly pane advances by the decoded length (`kr216/encoding.h`) |
| Unwind | The ENTER chain: `[FP]` = saved caller FP, `[FP+2]` = return address (`kr216-isa.md` §10.7). Frame zero is the current PC even when no KDBG function names it, and every frame's PC and frame base come from the same link |
| Source lines | From the image's embedded KDBG payload; a line breakpoint resolves against the line table and the run stops on the resolved address |
| Console | The three-register port at `0xFF00` (OUT), `0xFF02` (IN), `0xFF04` (STATUS), `kr216-isa.md` §14. In the surface this is the `COM1` tab: the debug serial stream |
| Video | None. `layout.has_framebuffer` is false and `video()` returns null; there is no framebuffer device in the kr216 machine, so the VIDEO tab has nothing to show (`kr216-plan.md` §11.8) |
| Text display | Not exposed yet. The kr216 machine is gaining a shared `krc::display` TextDisplay (separate host task); until the adapter wraps it in `ITextDisplay`, `text_display()` is null and the surface hides the `DISPLAY` tab. The adapter test asserts that null so the pending hook is visible |

The panel-level register labels, roles and memory regions are the same surface
every adapter drives; nothing in `krdbg_ui` knows a kr216 register number.

The disassembly pane prints numeric operands in hex (`enter #0x10, #0x0`,
`ld r2, [sp+0x4]`, `ld r2, #-0x4`) and resolves relative branch/jump/call targets
to absolute addresses when the instruction address is known (`bcs 0x0212`).
Branch targets that name a function, absolute addresses that name a global, and
unambiguous `[sp+N]`/`[fp+N]` frame slots carry a dim `;` comment from the shared
debug-info resolver (`; g_counter`, `; a`). The row comment stays separate; hovering
the instruction shows its actual text, canonical sign/operand template and a
descriptive name/explanation (for example `ld r2, [sp+0x4]`, `ld <dest>, <src>`,
`Load into dest the value from src`).
Frame slots reached through a register-indirect address
(`mov r3,sp; add r3,#N; st [r3]`) are not labelled because the operand is not a
static frame access. The `kr216` assembler accepts the hex spellings; its
Appendix A assembly column remains assembler input.

## COM1 is the debug serial stream

kr216's three-register console is exposed as the COM panel's `IComPort`. From the
diagnostics point of view COM is the **debug serial stream**: the guest's `write`
and `read` host calls and the machine's console bytes travel through it, and the
panel is a passive text view with a raw input queue. It is not the guest's
screen: the kr216 text terminal (when the adapter exposes it) gets its own
`DISPLAY` tab, and typing in one must not reach the other.

- `read_output` drains the machine's accumulated console output exactly once per
  byte; it never loses a byte the guest wrote.
- `write_input` appends to the machine's input queue, which the guest's IN read
  and `read` host call consume. The queue is an unbounded string, so a push is
  always accepted and an unread byte is never displaced.
- `status().tx_ready` is true: a console OUT never blocks (STATUS bit 1 is
  constant). `status().rx_ready` mirrors STATUS bit 0 as the adapter can observe
  it: a queued byte sets it, and the machine's input-refill hook clears it when
  the guest reads an empty queue. The machine keeps its queue cursor private, so
  a byte read as the last one without a following IN leaves RX reported ready;
  that is the one status state the public machine API cannot show.
- `status().overrun` is always false and `clear_overrun` does nothing: the ISA
  document lists an OVERRUN bit (`kr216-isa.md` §14), but the reference machine's
  console input is an unbounded string with no drop path and its status read sets
  only RX_READY and TX_READY (`src/machine.cpp`, `read_io16`), so the adapter
  reports the latch the machine actually has.

The COM panel's own input buffer (what you type before it is accepted) is the
surface's, not the machine's; it still reports its own `OVERRUN` when its 4096-
byte queue fills.

## DISPLAY is the guest text terminal

The bottom-right device panel has a tab per device the target exposes. `DISPLAY`
is the guest's character terminal (`ITextDisplay`): the debugger draws the whole
grid with per-cell colours and an inverse cursor block and forwards guest input,
while `COM1` stays the debug serial stream. When a target exposes a display the
panel opens on the DISPLAY tab; clicking the grid grants terminal guest focus,
after which printable keys, Ctrl-V paste, `Backspace`, `Tab`, `Enter`,
`Left`/`Right`, `Escape` and cell-coordinate mouse clicks go to the guest. The
debugger function keys still work and no single-letter shortcut is applied while
the terminal has guest focus. `POP OUT` shows the grid at natural size.

kr216 exposes this terminal through the adapter: `Machine::display()` is wrapped
as `ITextDisplay`, so the panel opens on DISPLAY, printf/getchar from the C
runtime write and read it, and the key/click queues receive `send_key`/
`send_click`. The three-register console is the `COM1` tab (the debug serial
stream), not stdio. The wrapper is the shared `krdbg::GuestTextDisplay` that
kr32 and kr232 use too (see `guest-display-adapters.md`), so the three adapters
share one grid/cursor/input implementation and differ only in how they reach
their machine's device. The shared display ABI's v2 end-of-input is host state,
not a key; krdbg does not send a key for it.

The real example is covered too: `scripts/build-tictactoe-kr216.ps1` (or `.sh`)
builds KRCompiler's tictactoe with the current runtime and no shims, and
`krdbg_kr216_tictactoe` runs it through the adapter when that transient image
exists.
The display stdio test is `kr216_scenario_display_stdio_and_debug_serial` on
`tests/fixtures/kr216/display.kr216`: the guest prints a prompt, the host line
editor delivers `ada`, the guest prints `HELLO ada`, then consumes a forwarded
key and click. The test asserts the DISPLAY cells and the separate `DBG` marker
on COM.
## Source and stepping

With the source pane focused, `F10`/`F11` step over/into one source line, and the
source pane's `OVER`/`IN`/`OUT` buttons do the same; with the disassembly pane
focused they step one instruction. Line stepping depends on KDBG line records.

A line record whose address is the function's entry stops before the ENTER
prologue, so frame-zero locals are not yet in their slots at that instant; step
once, or break on a body line, to inspect them. This is the same contract as
kr232 and is what the fixtures' tests do.

## Current limits

- **Source builds are wired.** `--load prog.c --target kr216` builds the source
  with `krc --target=kr216`, compiles the staged kr216 runtime
  (`crt0.s`, `syscalls.s`, `eh.s`, `libc.c`, `display.c`, plus the catalog-selected
  `printf_standard.c` or `printf_minimal.c`) and links the objects
  with `krld`, the same target table the compiler publishes. A target that is
  not `kr32`, `kr216` or `kr232` (kr16, kr64, a typo) is refused and the message
  names the supported targets. A prebuilt `.kr216` image still loads directly
  with `--kr216`.
- **No video.** kr216 has no framebuffer device; the adapter reports
  `has_framebuffer = false`. Video parity with kr232 is out of scope for this
  adapter.
- **DISPLAY is available.** The adapter exposes the machine's shared text terminal
  through `ITextDisplay`: the DISPLAY tab renders the grid and cursor and forwards
  printable keys, paste, editor keys and cell clicks with guest focus. The pop-out
  follows the display font scale and grid resizing rules.
- **The fixture images are `-O0`.** Named locals live in their frame slots at
  every source line. `-O1`/`-O2` use the target-independent promotion policy and
  can leave a variable without a home slot; no kr216 `P`/register-location
  producer exists yet, so `-O2` is not a supported debug level (see
  `docs/backend-debug-symbols-guide.md` §8.2).
- **Assembly has no debug records.** The kr216 producer is a C/C++ backend; its
  assembler emits no KDBG records for `.s` text. A hand-written assembly image
  disassembles and executes but has no source lines or named symbols; the
  `symbols_asm` fixture pairs its assembly entry with a C helper to get lines.
- The console's RX state is the observable approximation above; it is not a
  readback of the machine's private STATUS word.
- **crt0 has no debug records**, so the call stack ends with an unnamed frame
  whose PC is the return into `_start`. The chain itself is correct; kr216's
  assembler simply produces no KDBG function record for hand-written startup.
- A C/C++ image records the user `main` and the compiler's wrapper `main` with
  the same display name, but distinct resolution identities: the user main's
  `V`/`W`/`K` identity is its symbol `__krc_user_main`, the wrapper's is `main`.
  The call stack still shows two `main` rows; the wrapper has no variable records
  of its own, and a locals read on it is empty rather than borrowing the user
  `main`'s variables. Read locals from the user `main` frame.
- Source paths are resolved when the image loads. Changing `dbg.source_roots`
  affects the next load, not an already-loaded image.

## Follow-ups

These are tracked as task-20 and are not implemented yet:

- **Assembler debug bridge.** kr216's assembler emits no KDBG records for
  hand-written `.s` text, so assembly-only images have no source lines,
  function names, globals or locals, and crt0's outer frame is unnamed. The
  planned fix mirrors kr232's assembler: synthesise `F` for `.globl`/`.weak`
  text labels, `G`/symbols for `.globl` data and physical-line `L` records, and
  accept explicit `.debug_function`/`.debug_line`/`.debug_var`/
  `.debug_varinfo`/`.debug_scope`/`.debug_global`/`.debug_type` directives for
  richer records. An assembly fixture will assert the emitted records.
- **Same-named static identity.** External functions resolve by their symbol
  (unique across a link), while internal-linkage and weak definitions use the
  per-object debug id, because their symbol can repeat in another object. This
  covers non-clone display-name collisions (overloaded C++ members,
  wrapper/user `main`, `static` helpers and weak clones) as well as the clone
  case. The compiler regression tests and the `Calc::step` GC/no-GC rows pin the
  shape.
- **Wrapper `main` display name.** The wrapper and user `main` still display as
  two `main` rows; their identities are distinct (`main` vs `__krc_user_main`),
  so resolution and locals are correct. A distinct display name for the wrapper
  would be presentation-only and is not required for the identity contract.
