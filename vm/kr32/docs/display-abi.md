# kr32 — Common display device (SYS 60)

| | |
|---|---|
| Status | Implemented; the kr32 binding of display ABI version 7 |
| Authority | [`../../krcm/docs/display-abi.md`](../../krcm/docs/display-abi.md) owns the command set, block layout, statuses and semantics. This document owns only the kr32 binding, the host implementation and the guest packaging. |
| Applies to | `vm/kr32` (host device, marshalling, presentation, `--dump display`), `krc/targets/kr32/runtime/display.c` and `display_call.s`, and the staged `kr32/lib` runtime |

kr32's MMIO **terminal page** (`docs/terminal.md`, page 8) is a different device: the
kr32OS kernel paints a framebuffer through it. The **common display** is a host-owned
character device reached by a hypercall, and a guest program uses the same
`<krc/display.h>` API on all three machines. The guest has no screen memory; the host
owns the grid, the cursor, the line editor and the input queues.

## 1. Why SYS 60

KR32 `SYSCALL #vec` accepts `vec` 32–255, except that an installed host handler
may claim a lower vector (SYS 61 is the family memory hypercall). The host-service
layout (`host.md`) is: 32–43 (exit, console, files, time, arguments), 44–50
(thread/futex services, `vm::ClusterHost`), 51 (file dialog) and 52–59 (filesystem
and descriptor calls); 77–78 are the raw bulk memory services. The kr32OS kernel
owns 64–79 for its own system calls (64–76 kernel calls, 77–78 the host
bulk-memory services, 79 the kernel-mediated display entry described in §4).
Vectors 60–63 are unassigned host-service slots, and 60 is reserved for the whole
display family so no kernel vector or future thread service collides with it. It
is one vector for every command; no command has a vector of its own.

The family number is per VM: kr216 and kr232 use SYS 5, kr32 uses SYS 60 because its
ISA and host-service layout differ. The command numbers inside the family do not change
(§2 of the common ABI).

## 2. Binding

| | |
|---|---|
| Vector | `SYSCALL #60` |
| `R0` | on entry: command number; on return: status or result, as a signed value |
| `R1` | guest address of the canonical 32-bit argument block (`0` for no block) |
| `R2` | block byte length (`0` for no block) |
| `R3` | untouched; a command reads or writes only the registers above |

The block is the canonical **32-bit little-endian word** block of
`docs/display-abi.md` §3 — no 16-bit marshalling is needed because kr32 pointers and
registers are 32-bit. Word counts are exact: INFO 4, CLEAR 0, SET_COLOR 2, GET_COLOR 2,
PUT_CHAR 1, PUT_STRING 2, CURSOR 3, READ_LINE 2, GET_KEY 0, GET_CLICK 3, SET_GRID 3,
CLEAR_CELLS 1, CLEAR_TO_EOL 0, GET_CURSOR 3, READ_LINE_PREFILL 3, SET_VIEWPORT 4,
GET_VIEWPORT 4, RESET_VIEWPORT 0, CHANGE_COLOR_BG 5, CHANGE_COLOR_FG 5.

Commands 15–17 are the viewport family. `SET_VIEWPORT` and `GET_VIEWPORT` carry the canonical
four 32-bit words `row, col, rows, cols` in absolute 0-based screen cells; `RESET_VIEWPORT`
carries no block. The guest struct is `display_viewport { uint16_t row, col, rows, cols; }`.
The shared `TextDisplay` owns the active rectangle and implements the rules of
`krcm/docs/display-abi.md` §6.17–§6.20; kr32 adds only the block words and the wrappers
`display_set_viewport`, `display_get_viewport` and `display_reset_viewport`. The default is the
full grid, so a version-3 guest is unaffected. The four viewport fields are 16-bit quantities
on every binding: `display_set_viewport` takes `uint16_t` arguments, and the shared service
answers `-1` for a canonical word above `0xFFFF`.

Version 6 makes `CURSOR` and `GET_CURSOR` use coordinates relative to the active viewport's
top-left. `CURSOR` row/column must be below `viewport.rows`/`viewport.cols`; `GET_CURSOR`
returns those relative values. Moving, resetting or resizing the viewport preserves the cursor's
relative cell and clamps only when the new viewport is too small. Viewport and range-colour
rectangles and click coordinates remain absolute grid cells.

Version 7 makes `CLEAR`/`display_clear()` cancel an active line editor and home the cursor to the
viewport's top-left `(0, 0)` cell, while continuing to clear only the active viewport and leaving
visibility, the input queues and cells outside the viewport unchanged.

Commands 18 and 19 are the range-colour family. `CHANGE_COLOR_BG` and `CHANGE_COLOR_FG` carry
the canonical five 32-bit words `row, col, rows, cols, colour`: an absolute grid rectangle.
The active viewport is ignored; the rectangle is clipped only to the full grid, a zero rows
or cols or a rectangle wholly outside the grid is a success no-op, and only the background or
only the foreground of each cell changes, keeping the cell code and the other colour. `row`,
`col`, `rows` and `cols` are 16-bit quantities on every binding, so the service answers `-1`
for a canonical word above `0xFFFF`. The wrappers are
`display_change_color_bg(const struct display_viewport *range, uint32_t color)` and
`display_change_color_fg(...)`; a `NULL` range is `-1`. The shared rules are
`krcm/docs/display-abi.md` §6.21.

The dispatcher (in `vm/kr32/src/vm/display_bridge.cpp`, shared by the `kr32 vm` host
and the `kr32 dbg` adapter) validates and copies the block itself:

- a command with a block requires `R2 == words * 4` and an accessible guest range for
  the whole block; a wrong length or an inaccessible block is `DISPLAY_BAD_ARGUMENT`
  (-1) and the command does not run;
- a command with no block ignores `R1`/`R2` (CLEAR, GET_KEY, CLEAR_TO_EOL and RESET_VIEWPORT
  answer normally with arbitrary block registers);
- an unknown command number answers `DISPLAY_UNKNOWN_COMMAND` (-3) rather than trapping;
- output words are copied back for every command that carries a block, including on
  `-2`/`-4` where they are unchanged.

## 3. Guest pointers

`PUT_STRING` reads the range `address .. address + count - 1`; `READ_LINE` and
`READ_LINE_PREFILL` write `capacity` bytes at their buffer address and read a
NUL-terminated prefill. The host validates every such range through the machine's
current address translation (`Machine::valid_virtual_range`) before the command acts on
it, then copies byte by byte through the same translation, never through a device or
MMIO accessor. A null-page, unmapped, ROM-write or overflowed range is
`DISPLAY_BAD_ARGUMENT`; no fault is raised and no cell or guest byte changes.

The same rule applies to the block itself: a block address in the null page, the device
window or an unmapped hole is `-1`.

## 4. Debugger and kr32OS routing

Two modes reach the same host device through different front ends.

`kr32 dbg` loads the guest through the krdbg adapter (`vm/kr32/src/adapter/`), which
installs its own syscall handler. That handler answers SYS 60 with the shared
canonical-block dispatch (`kr32::vm::dispatch_display`) against an adapter-owned
`krcm::display::TextDisplay`, so a loaded guest calls `display_*` exactly as it does
under `kr32 vm`, the debugger's DISPLAY tab renders the cells, and the tab's input
(`send_key`, `send_text`, `send_click`) feeds the same key, click and line-editor
queues. The marshaller reads the machine's current translation, so a kernel-mode guest
call is validated against kernel memory and a user-mode call against user memory.

A kr32OS user program does not call SYS 60 directly. It calls the kernel's
`SYSCALL_DISPLAY` vector 79 with the same three registers (R0 command, R1 canonical
block, R2 byte length) through the `<kr32/sys.h>` `sys_display` trampoline in
`kr32os/libc/syscall.S`. Vector 79 is not a host-service vector, so the software
interrupt reaches the kernel's vector table. `sys_display` then:

- rejects a known command whose byte length is not its exact word count, or whose block
  is not a mapped, writable user range, with -1; the table includes the viewport commands
  (15 `SET_VIEWPORT` and 16 `GET_VIEWPORT` are four words; 17 `RESET_VIEWPORT` has no block)
  and the range-colour commands (18 `CHANGE_COLOR_BG` and 19 `CHANGE_COLOR_FG` are five
  words);
- validates each guest buffer the command names against the user page tables: the
  `PUT_STRING` string, the `READ_LINE` output buffer, and the `READ_LINE_PREFILL` buffer
  and seed. The walk requires the page-table present and user bits everywhere, plus the
  writable bit for an output buffer, so a kernel address or the null page is -1 and the
  host never reads or writes memory the process could not map;
- forwards the user block through the host hypercall SYS 60 from kernel mode and returns
  the family status/result. The kernel handles user addresses only as validated
  pointers; the host acts in kernel mode on what the kernel proved is user memory.

Two consequences follow from the validation being eager: a `READ_LINE_PREFILL` seed must
stay a valid user buffer for the whole poll sequence (the kernel validates it on every
poll, where the shared service reads it only when arming), and a command with no block is
forwarded with `R1 = R2 = 0`, exactly like a direct call that leaves the block registers
arbitrary. Command numbers, block layout and statuses stay the family's; 79 is the only
ABI number the kernel adds, and the `user_range_accessible` page walk is the kernel's
user/kernel boundary.

## 5. Input and end of input

The host device owns the key queue, the click queue and the line editor. `READ_LINE`
and `READ_LINE_PREFILL` arm the editor at the cursor; a completed line is delivered on a
later poll and the guest buffer gets only its bytes (the C wrapper NUL-terminates when
the capacity leaves room). `GET_KEY` drains the raw key queue; `GET_CLICK` drains cell
coordinates and the button mask.

Scripted input comes from `--display-input <text>` / `--display-inputfile <path>`:

- the text is delivered one line at a time, and only to an armed line editor, so the
  bytes are edited (echo, caret) rather than queued as raw keys;
- `GET_KEY` receives the script bytes and, once it is exhausted, `DISPLAY_END_OF_INPUT`;
- when the script ends with no newline the last partial draft is completed as the final
  line (the ABI's close rule), so a `getchar`-style loop terminates;
- the source is closed at the end of the script only in a headless run. With a platform
  window open it stays open, because the window's keys can still arrive.

The window forwards text input and key-down events to the same queue the guest polls
through GET_KEY/READ_LINE, and mouse down/up to GET_CLICK when the text grid is the
presented content. The MMIO keyboard device still receives the same events, so
`--display-input` continues to reach kr32OS programs that read the keyboard page.

## 6. Presentation and the transcript

`--display auto` (the default) presents the committed framebuffer once the guest has
flipped — that is what kr32OS does — and the common display's text grid before that, so
a program that only writes through `display_*` is visible without a FLIP. The grid is
rendered by `krcm::presenter` with the embedded font, and a screenshot works for either
content. `--display-source framebuffer` forces the frame. A run with a text screen
prints `display: text <w>x<h> hash <hash>`; a run with a committed frame keeps the
existing `display: framebuffer ...` line. The viewport affects guest output only: the window
and `--dump display` still show the whole grid.

`--dump display` prints the MMIO terminal transcript under `transcript:` and then the
common display grid under `display:`, one trimmed row per line with cells outside
printable ASCII shown as a space. This is the headless observation path the desktop
rows use, and it keeps the two devices distinguishable.

## 7. Guest runtime and packaging

- `krc/targets/kr32/runtime/display.c` implements every `<krc/display.h>` wrapper over
  the canonical 32-bit block and calls `__krc_display`, including `display_set_viewport`,
  `display_get_viewport` and `display_reset_viewport` for commands 15–17. The wrappers
  validate the C-level bounds before the hypercall: a cell code outside `0x0000`–`0xFFFF`, a
  line capacity outside `1`–`0xFFFF`, and a required `NULL` pointer (including
  `display_get_viewport`) are `DISPLAY_BAD_ARGUMENT` without a SYS 60 call. The host validates
  a viewport rectangle and answers `DISPLAY_BAD_ARGUMENT` (-1) without changing anything when
  it is not wholly inside the current grid. `CLEAR_CELLS` has no upper count bound: a large
  count clips at the active viewport's row end.
- `krc/targets/kr32/runtime/display_call.s` is the trampoline: the kr32 C ABI already
  passes `command, block, length` in `R0/R1/R2` and takes the result from `R0`, so it
  only names `SYSCALL #60`.
- `krc/CMakeLists.txt` compiles `display.kro` and stages it with `display_call.s` in
  `stage/sysroot/kr32/lib` beside `libkrcrt.kro`, `crt0.s`, `fileio.s` and `eh.s`; the
  installed prefix carries the same files.
- `krc/cmake/LinkRuntime.cmake` and the kr32 test image tool add `display.kro` and
  `display_call.s` to every guest link, the way kr232 links its package set, so a
  program that calls `display_*` links without a second recipe.

A VM without the display leaves SYS 60 reserved: a guest probes with
`display_rows()`/`display_get_grid()` and treats a negative answer as "no display". A
host that never closes its input keeps the version-1 behaviour (`-2` means "nothing
yet" forever); kr32 closes the source for a headless scripted run and reports `-4`.

## 8. Limits

- A direct-guest call is reached through the **host** SYS handler; a kr32OS user program
  reaches it through the kernel's `SYSCALL_DISPLAY` vector 79, which the kernel
  validates and forwards from kernel mode. Both end in the same shared dispatcher, so
  the statuses, block lengths and results are identical; the kernel's eager validation
  is the one difference (a `READ_LINE_PREFILL` seed must be valid on every poll, §4).
- The kernel-mediated path validates the block and the buffers the common commands name
  (`PUT_STRING`, `READ_LINE`, `READ_LINE_PREFILL`). The block is still the user block: the
  kernel proves the addresses and the host writes the out words and a delivered line back
  through the page tables, so the kernel does not copy the block.
- In `kr32 dbg` the adapter's DISPLAY tab forwards keys, text and clicks, but the CLI has
  no scripted input for a debugger session: input is interactive in that mode. A headless
  `kr32 dbg` guest that polls for input reports `-2` (not ready) and keeps polling; the
  scripted source and `-4` belong to `kr32 vm`.
- `GET_CLICK` is fed by the window's mouse events. The CLI has no scripted click
  option, so click delivery is covered by the host unit test and the adapter test and is
  only reachable interactively in a real session.
- The kr32 front end never enables the shared library's fixed-grid policy, because its
  window is resizable: `SET_GRID` answers `-1` for an invalid geometry and never
  `DISPLAY_GRID_FIXED` (-5). `-5` is the shared library's refusal for a host that fixes its
  grid (`TextDisplay::set_grid_fixed`), and a fixed host still applies a lock-only request.

## 9. Tests

- `vm/kr32/tests/unit/test_text_display.cpp` drives `SYSCALL #60` through the machine
  and covers INFO, output, colours, cursor, grid, erase, the line editor, key/click
  queues, unknown-command and bad-block statuses, the scripted source and end of input,
  and reset.
- `vm/kr32/tests/unit/test_text_display.cpp` also runs the cross-VM parity matrix
  (`krcm/tests/unit/display_parity_matrix.h`, `../../krcm/docs/display-abi.md` §7.2) over the
  kr32 binding; its row is `kr32_display_parity`. The same named cases run on the reference
  service binding (`krcm_display_parity`), kr216 (`kr216_display`) and kr232 (`kr232_unit`),
  so a binding that drifts fails the case that names the family rule.
- `vm/kr32/tests/unit/test_adapter_display.cpp` loads guest images through the krdbg
  adapter (`kr32 dbg`'s front end): the adapter exposes a DISPLAY view with ABI geometry,
  a loaded guest's canonical-block calls reach the same `TextDisplay`, the view's
  `send_text`/`send_key` drive the guest's `READ_LINE`/`GET_KEY` polls, and the canonical
  block's bad-length/unmapped-block/unknown-command statuses come back as statuses.
  `display_debug_errors.c` and `display_debug_input.c` are its fixtures.
- `vm/kr32/tests/fixtures/display_guest.c`, `display_input.c` and `display_keys.c` are
  guest programs built by the kr32 test image tool with the staged runtime; rows
  `kr32_display_device`, `kr32_display_line_editor` and `kr32_display_input_keys` run
  them headless and read the screen through `--dump display`.
- `vm/kr32/kr32os/user/displaycheck.c` is the KR32OS user-mode row. It calls the kernel
  vector 79 through `<kr32/sys.h>` for INFO, colours, cursor, text, a prefilled
  `READ_LINE` and `GET_KEY` fed by `--display-input`, and for a bad block length, a kernel
  address and an unknown command. Rows `kr32_os_display_syscall` (the program's serial
  marker and failure count) and `kr32_os_display_screen` (`--dump display`) run it.
- `krc/tests/fixtures/c/guest_display_kr32.c` links through
  `krc/cmake/LinkRuntime.cmake` and runs as `krc_link_kr32_display` /
  `krc_run_kr32_display`, proving the staged `display.kro`/`display_call.s` reach a
  guest that only names `<krc/display.h>`.
- `krc/tests/fixtures/c/display_errata.c` is the cross-VM edge-rule fixture: the same
  source builds for kr32, kr216 and kr232 and exits with its failed-check count. The
  compiler-tree rows `krc_run_display_errata_kr32`, `krc_run_display_errata_kr216` and
  `krc_run_display_errata_kr232` run it, so a C-level status that drifts on one machine
  fails that machine's row.
