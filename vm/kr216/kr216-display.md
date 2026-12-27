# kr216 — Host text display

| | |
|---|---|
| Status | **Proposed extension, version 7** — this is the kr216 binding of the common display ABI (version 7). The host device is KRCompiler's `krc::display` package and the guest side is the common `<krc/display.h>` API with the kr216 runtime; `kr216` contributes only the SYS 5 front end. It claims an ISA 1.x reserved SYS number; freezing it takes the ISA revision described in §6 |
| Date | 2026-11-27T22:05:00-08:00 |
| Authority | `kr216-isa.md` §13 fixes the SYS register roles and §15.13 reserves calls 5 and above; `kr216-plan.md` §14 fixes the device model; `..\krcompiler\docs\display-abi.md` fixes the common command set, canonical block and statuses |
| Applies to | `kr216`'s `Machine` SYS 5 front end and guest tests, KRCompiler's `krc::display` package and kr216 runtime, and the krdbg kr216 adapter's DISPLAY surface |
| Open items | §6 (adoption into the frozen ISA) and §10 (UTF-8 cell codes) |

The key words MUST, MUST NOT, SHOULD and MAY are used as in RFC 2119.

The host owns the text screen. The guest has no screen memory, no framebuffer and no
cell-readback command: it writes through the SYS 5 hypercall and the host renders the cells.
The device is an output-and-polled-input terminal, not a graphics adapter.

The display is the program's **stdin and stdout**: the C runtime's `putchar`, `puts`, `printf`,
`getchar` and `getc` use it (§8). The console device (`0xFF00`/`0xFF02`/`0xFF04`, SYS 1/SYS 2)
is the **debug serial port**, not stdio: a program reaches it only by calling `__krc_write` /
`__krc_debug_write` (§7). In the debugger that split is the DISPLAY tab and the COM tab.

## 1. Scope

Version 1 provides a character-cell display with per-cell foreground and background colour, a
hardware cursor, a host-side line editor, and polled keyboard and mouse input. It deliberately
leaves out:

- **Guest screen memory and readback.** Every write is a hypercall; there is no command that
  returns a cell.
- **Interrupts.** Input is polled, exactly like the console; no input device raises an
  interrupt (the timer compare interrupt of `kr216-isa.md` §14.1 is unrelated to the
  display). There is no WaitingForHost stop state.
- **Alpha.** Colours are XRGB8888; the high byte is stored and not interpreted.
- **UTF-8.** Cell codes are 16 bits, but guest strings are 8-bit ASCII today (§10).
- **The wheel.** A click carries the button mask only.

## 2. Machine model

| Property | Default | Notes |
|---|---|---|
| Grid | 80 columns × 30 rows | `MachineOptions::display_cols` / `display_rows` at construction; 1–32767, at most 4,000,000 cells |
| Viewport | full grid | Active absolute screen rectangle (`Viewport{row, col, rows, cols}`); output, erase, cursor validation and the line editor stay inside it (§4.15–§4.18). Reset restores the full grid |
| Cell | `{u16 code, u32 fg, u32 bg}` | A code of 0 renders blank; codes 0x08, 0x09, 0x0A, 0x0D are control actions (§5) |
| Colour | XRGB8888 | High byte stored verbatim and not interpreted; no alpha blending |
| Default foreground | `0xFF_FFFFFF` | White |
| Default background | `0xFF_000000` | Black |
| Cursor | row, column, visible | Visible at (0, 0) after reset |
| Reset | clear, home, show, defaults, full viewport | `TextDisplay::reset()` restores the full-grid viewport; `Machine::reset()` calls it and reopens a closed input source |

`CLEAR` is `TextDisplay::clear_viewport()`: it paints every cell of the active viewport with
the *current* colours and code 0, cancels an active line editor and homes the cursor to the
viewport's top-left; cells outside the viewport keep
their contents. The host's `TextDisplay::clear()` is the full-screen operation. `reset()` is
the device reset: it restores the construction colours, homes and shows the cursor, restores
the full-grid viewport, clears the screen, and drops the key queue, click queue, line editor,
any completed line and the input-closed state. The grid geometry is host-owned and survives a
reset: a front end replaces the display when it wants the construction size back, and the
guest reads the current size with `INFO`.

Within the active viewport the screen scrolls one row when a write advances past the
viewport's last row: the viewport's rows move up, its bottom row is filled with code 0 in the
current colours, and the cursor stays on that bottom row. A write past the viewport's last
column moves to its first column of the next row first. Cells outside the viewport never
change (§4.15–§4.18).

## 3. SYS 5

SYS 5 is a hypercall in the shape of `kr216-isa.md` §13: it enters the emulator directly,
uses no vector, pushes no exception frame and leaves the flags alone.

| Register | On entry | On return |
|---|---|---|
| R7 | 5 | unchanged |
| R2 | command number | status or result, as a signed 16-bit value |
| R3 | guest argument-block address | unchanged |
| R4 | argument-block length in bytes | unchanged |
| R5 | unused; MUST be ignored | unchanged |

A command with an argument block states its exact byte length in R4; the host rejects a
shorter or longer block with `-1`. Commands without a block ignore R3 and R4.

| Status | Value | Meaning |
|---|---:|---|
| `DISPLAY_OK` | 0 | the command succeeded |
| `DISPLAY_BAD_ARGUMENT` | -1 | bad block, bad pointer, bad length or bad argument value |
| `DISPLAY_NOT_READY` | -2 | no key or click is queued, or a line is still being edited |
| `DISPLAY_UNKNOWN_COMMAND` | -3 | the host does not know the command number |
| `DISPLAY_END_OF_INPUT` | -4 | `READ_LINE`/`GET_KEY` only: the host closed its input source |
| `DISPLAY_GRID_FIXED` | -5 | `SET_GRID` only: the host grid policy refused the request |

All values in an argument block are 16-bit little-endian words: word *n* is at
`block + 2n`, low byte first. A 32-bit colour is two words, low word first. A guest pointer
inside a block is a 16-bit guest address.

### 3.1 Guest pointer validation

The host MUST validate every guest block, and every guest pointer and length inside a block,
against the guest memory map before touching memory, and MUST return `-1` instead of raising a
trap. A **guest data range** is `0x0100–0xFEFF`: the null page `0x0000–0x00FF` and the
I/O/reserved windows `0xFF00–0xFFFF` are rejected. The range must not wrap the 16-bit address
space, so `address + length <= 0xFF00` and the last byte is at most `0xFEFF`. A zero length
touches no byte and is valid whatever the address.

The host reads blocks with its raw memory view, never through the trap-checked or MMIO
accessors: a display call MUST NOT consume console input or fault.

## 4. Commands

| # | Command | R3 block | R4 | Result in R2 |
|---:|---|---|---:|---|
| 0 | `INFO` | out: 8 bytes | 8 | 0; block written |
| 1 | `CLEAR` | ignored | ignored | 0 |
| 2 | `SET_COLOR` | in: 8 bytes | 8 | 0 |
| 3 | `GET_COLOR` | out: 8 bytes | 8 | 0; block written |
| 4 | `PUT_CHAR` | in: 2 bytes | 2 | 0 |
| 5 | `PUT_STRING` | in: 4 bytes | 4 | 0 |
| 6 | `CURSOR` | in: 6 bytes | 6 | 0, or `-1` |
| 7 | `READ_LINE` | in: 4 bytes | 4 | length ≥ 0, `-2` not ready, `-4` input closed, or `-1` |
| 8 | `GET_KEY` | ignored | ignored | key code, `-2`, or `-4` |
| 9 | `GET_CLICK` | out: 6 bytes | 6 | 0 and block written, or `-2` |
| 10 | `SET_GRID` | in: 6 bytes | 6 | 0, `-1`, or `-5` |
| 11 | `CLEAR_CELLS` | in: 2 bytes | 2 | 0 |
| 12 | `CLEAR_TO_EOL` | ignored | ignored | 0 |
| 13 | `GET_CURSOR` | out: 6 bytes | 6 | 0; block written |
| 14 | `READ_LINE_PREFILL` | in: 6 bytes | 6 | length ≥ 0, `-2`, `-4`, or `-1` |
| 15 | `SET_VIEWPORT` | in: 8 bytes | 8 | 0, or `-1` |
| 16 | `GET_VIEWPORT` | out: 8 bytes | 8 | 0; block written |
| 17 | `RESET_VIEWPORT` | ignored | ignored | 0 |
| 18 | `CHANGE_COLOR_BG` | in: 12 bytes | 12 | 0, or `-1` |
| 19 | `CHANGE_COLOR_FG` | in: 12 bytes | 12 | 0, or `-1` |

Any other command number returns `-3`.

### 4.1 `INFO` (0)

| Word | Out |
|---:|---|
| 0 | ABI version, 5 for this document |
| 1 | rows |
| 2 | cols |
| 3 | reserved, 0 |

This is the capability probe. A guest MUST read the version and MUST treat a host that cannot
answer as having no display (§6). A guest that only uses the C runtime can call
`display_rows()` and `display_cols()`, which answer from `INFO`.

### 4.2 `CLEAR` (1)

Clears the active viewport with the current colours; cells outside the viewport are unchanged.
An active line editor is cancelled and its echo erased. The cursor homes to the viewport's
top-left `(0, 0)` relative cell; cursor visibility and the queues are unchanged.

### 4.3 `SET_COLOR` (2) and `GET_COLOR` (3)

| Word | `SET_COLOR` in / `GET_COLOR` out |
|---:|---|
| 0 | foreground, low 16 bits |
| 1 | foreground, high 16 bits |
| 2 | background, low 16 bits |
| 3 | background, high 16 bits |

The colours apply to text written afterwards, to `CLEAR`, to scrolling, and to the line
editor's echo. The high byte is the X in XRGB8888: it is stored and returned verbatim, and a
renderer ignores it.

### 4.4 `PUT_CHAR` (4)

| Word | In |
|---:|---|
| 0 | cell code |

Writes one cell at the cursor and advances inside the active viewport. Control codes are
actions, not cells: `0x08` Backspace moves left one column and never past the viewport's left
edge (it never crosses a row); `0x09` Tab advances to the next multiple of 8 columns counted
from the viewport's left edge, wrapping to the viewport's first column of the next row if it
would pass its last column; `0x0A` Line feed moves to the viewport's first column of the next
row (scrolling the viewport at its bottom); `0x0D` Carriage return moves to the viewport's
first column of the current row. Other codes are stored as cells; a write past the viewport's
last column wraps to its first column of the next row, and a write past its last row scrolls
only the viewport's rows up one. Cells outside the viewport never change. The C wrapper
(`display_putc`) rejects a code below 0 or above `0xFFFF` with `-1` before the call, so an
out-of-range code is never truncated into this 16-bit word.

### 4.5 `PUT_STRING` (5)

| Word | In |
|---:|---|
| 0 | guest address of the bytes |
| 1 | byte count |

Each byte is one 16-bit cell code and goes through `PUT_CHAR`'s viewport-local rules. The bytes
are not required to be NUL-terminated and the host never reads past byte count. A count of 0
succeeds and writes nothing. An invalid range returns `-1` and writes nothing.

The kr216 C runtime's `display_puts` computes the count with a NUL scan and calls this
command, so the C API takes an ordinary C string.

### 4.6 `CURSOR` (6)

| Word | In |
|---:|---|
| 0 | row |
| 1 | column |
| 2 | visible: 0 or 1 |

The row and column are 0-based coordinates relative to the active viewport's top-left: they must
be below `viewport.rows` and `viewport.cols`. A row or column outside that range, or a visibility
other than 0/1, returns `-1` and leaves the cursor and visibility unchanged.

### 4.7 `READ_LINE` (7)

| Word | In |
|---:|---|
| 0 | guest buffer address |
| 1 | capacity in bytes, 1 to `0xFFFF` |

The call is polled:

1. If no line is being edited and no completed line is waiting, the host arms the line editor
   and returns `-2`. The editor's echo starts at the current cursor position.
2. While a line is being edited, every call returns `-2` and the editor's state is unchanged.
   The host echoes each printable key, Backspace, Left and Right; Enter completes the line and
   Escape cancels it (§5).
3. Once a line is complete, the next call copies its bytes to the buffer without a terminator,
   returns the length, and forgets the line. The buffer is not touched past the length.
4. If the completed line is longer than the current capacity the call returns `-1` and the
   line stays pending, so a caller that shrinks its buffer can retry.
5. A capacity of 0, or a buffer range that fails §3.1, returns `-1` without arming or
   consuming anything.
6. If the host has closed its input source (never to reopen before a reset) and no line is
   complete, the call returns `-4`. A non-empty draft that was being edited when the source
   closed is completed first, so the guest receives it before the `-4`.

The editor caps the line at `capacity - 1` bytes so the C wrapper can NUL-terminate it, and
at the remaining columns of its starting row inside the active viewport. Its echo, caret and
bottom scroll stay inside the viewport, and Enter moves the cursor to the viewport's first
column of the next row. The guest only ever receives a completed line; guest code does not
echo.

### 4.8 `GET_KEY` (8)

Returns the oldest queued key code, or `-2` when the queue is empty and the input source is
open, or `-4` when the queue is empty and the host has closed it. Key codes are
`0x0000–0x7FFE`; the negative answers are `-2` (0xFFFE in R2) and `-4` (0xFFFC), so a code
that would be negative on return is not representable.

| Key | Code |
|---|---:|
| Backspace | 0x08 |
| Tab | 0x09 |
| Enter | 0x0D |
| Escape | 0x1B |
| Printable ASCII | the ASCII code |
| Left arrow | 0x0102 |
| Right arrow | 0x0103 |

The host front end owns the mapping from physical keys to these codes; codes above the ones
listed here MAY be added without an ABI change as long as they stay in `0x0000–0x7FFE`.

### 4.9 `GET_CLICK` (9)

| Word | Out |
|---:|---|
| 0 | row |
| 1 | column |
| 2 | button mask |

Returns `0` with the block written when a click is queued, or `-2` with the block untouched.
Rows and columns are absolute screen cell coordinates; the viewport does not clip, offset or
filter a click, and the host is trusted to queue coordinates inside the screen. Buttons are a
mask: left = 1, right = 2, middle = 4. There is no wheel event in version 7.

### 4.10 `SET_GRID` (10)

Block: `rows, column count, locked` as three 16-bit words. Rows and cols must be
non-zero; locked is 0 or 1. The host validates the request and either applies it or
answers `-1` (bad geometry) or `-5` (host grid policy fixed). `-5` means the host's grid is
fixed and the request named a different geometry; a request that only changes the lock is
still applied, and the shared library sets the policy through
`TextDisplay::set_grid_fixed`. A resize preserves the overlapping top-left cells, blanks new
cells with the current colours and clamps the cursor and an active line editor; an active
line editor is cancelled. The viewport follows the resize: a viewport that covered the full
grid becomes the full new grid; otherwise it becomes the intersection of its old rectangle
with the new grid, or the full new grid when that intersection is empty; the cursor is then
clamped into the resulting viewport. The actual size is read back through `INFO` and the
viewport through `GET_VIEWPORT`; a guest can always unlock with `locked = 0`.

### 4.11 `CLEAR_CELLS` (11)

Block: one 16-bit count. Erases up to count cells starting at the cursor, in the current
row only, with code 0 and the current colours. The cursor does not move and no wrap or
scroll occurs; a count past the viewport row end clips at the viewport's last column. The
count has no upper bound, so any value at or above the cells remaining in the viewport row
erases exactly those cells; the C wrapper rejects only a negative count.

### 4.12 `CLEAR_TO_EOL` (12)

No block. Erases from the cursor through the last column of the active viewport in the
current row, with the same blank, clipping and cursor rules as `CLEAR_CELLS`.

### 4.13 `GET_CURSOR` (13)

Out block: row, column, visible (0/1), three 16-bit words. Row and column are relative to the
active viewport's top-left, always inside it; visibility is the stored cursor flag.


### 4.14 `READ_LINE_PREFILL` (14)

Block: buffer address, capacity, prefill address (the last is 0 for an empty line). The
capacity is a 16-bit field, 1 to `0xFFFF`, the same bound as `READ_LINE`; the C wrapper
rejects a `NULL` buffer, a capacity outside that range and a bad prefill with
`DISPLAY_BAD_ARGUMENT` without arming. The host
reads the prefill only when it arms the editor: a NUL-terminated printable-ASCII string
bounded by capacity and narrower than the columns left in the active viewport row. It must
leave room for the output terminator; a length of `capacity` is `-1` without arming. The caret
starts after the prefill. The output buffer is untouched until a line is delivered and is
written exactly as `READ_LINE`.

### 4.15 `SET_VIEWPORT` (15)

| Word | In |
|---:|---|
| 0 | row (absolute screen row of the top-left cell) |
| 1 | col (absolute screen column of the top-left cell) |
| 2 | rows (rectangle height) |
| 3 | cols (rectangle width) |

Block length 8 bytes. Sets the active viewport to the rectangle `row .. row + rows - 1` by
`col .. col + cols - 1`. All four fields are 16-bit words holding 0-based absolute screen
cells or extents, never offsets. The request is valid only when `rows` and `cols` are non-zero
and the rectangle lies wholly inside the grid; otherwise it returns `-1` and nothing changes.
Re-applying the active rectangle is a no-op that keeps an active line editor; a different
valid rectangle cancels an active line editor and keeps the cursor on the same viewport-relative
row/column, clamping only to the new extent. Apart from erasing the echo of a cancelled line
editor, no cell is cleared or recoloured. `GET_VIEWPORT` reads the result; the full rules are
`krcm/docs/display-abi.md` §6.17.

### 4.16 `GET_VIEWPORT` (16)

Out block, 8 bytes: `row, col, rows, cols`, four 16-bit words in absolute 0-based screen
cells. Returns the active viewport, always a valid non-empty rectangle wholly inside the
current grid; the default is the full grid. The call changes nothing.

### 4.17 `RESET_VIEWPORT` (17)

No block. Restores the full-grid viewport `(0, 0, grid rows, grid cols)`. It clears or
recolours no cell itself; cancelling an active line editor erases that editor's echo. Already
full: a no-op that keeps an active line editor. Otherwise: an active line editor is cancelled
and the cursor keeps its viewport-relative row/column, now measured from the full grid's
top-left. It is not the device reset; grid, colours, input queues and any completed line stay.

### 4.18 Viewport scope in the binding

The viewport is one absolute rectangle of the grid, and the shared `TextDisplay` implements the
scope of `krcm/docs/display-abi.md` §6.20 in one place. Commands 15–17 are reached through the
C wrappers `display_set_viewport`, `display_get_viewport` and `display_reset_viewport` (§8);
their guest struct is `display_viewport { uint16_t row, col, rows, cols; }`. In the kr216
binding:

- `CLEAR` (1), `CLEAR_CELLS` (11) and `CLEAR_TO_EOL` (12) erase only inside the viewport and
  clip at its right edge. `CLEAR` also cancels an active line editor and homes the cursor to
  the viewport's top-left; the erase commands do not.
- `PUT_CHAR` (4) and `PUT_STRING` (5) wrap, scroll and apply their controls inside the
  viewport; tab stops count from its left edge and a new row starts at its first column.
- `CURSOR` (6) takes and validates viewport-relative coordinates; `GET_CURSOR` (13) returns
  viewport-relative coordinates. Moving, resetting or resizing the viewport preserves the
  relative cursor cell and clamps only when the new viewport is too small. The line editor (`READ_LINE` 7, `READ_LINE_PREFILL` 14) echoes and
  edits only in the viewport row, and Enter moves to the viewport's first column of the next
  row, scrolling the viewport at its bottom.
- `SET_GRID` (10) adjusts the viewport as §4.10 states.
- `INFO` (0) still reports the full grid. `SET_COLOR`/`GET_COLOR`, `GET_KEY`, `GET_CLICK`
  and the input queues are unaffected; `GET_CLICK` still reports absolute screen coordinates.
- The viewport is state of the `TextDisplay`, not of the SYS 5 front end: `Machine::display()`
  exposes the same object and its `viewport()` reflects `SET_VIEWPORT`/`RESET_VIEWPORT`.

### 4.19 `CHANGE_COLOR_BG` (18) and `CHANGE_COLOR_FG` (19)

In block, 12 bytes: `row, col, rows, cols, color_low, color_high` — six 16-bit words.
The rectangle is the absolute grid rectangle at 0-based screen cell `(row, col)` with `rows`
rows and `cols` columns. The active viewport is ignored; the rectangle is clipped only to the
full grid, parts outside the grid are ignored and the call still succeeds. Every cell in the
clipped rectangle changes, blank cells included, keeping its code and the other colour:
`CHANGE_COLOR_BG` sets only the background, `CHANGE_COLOR_FG` only the foreground. A zero
rows or cols, or a rectangle wholly outside the grid, is a success no-op. `row`, `col`, `rows`
and `cols` are 16-bit quantities; a canonical value above `0xFFFF` is `-1`. The 32-bit colour
is split low word then high word and stored verbatim. The cursor, line editor, viewport,
current colours and input queues are unchanged. The full rules are
`krcm/docs/display-abi.md` §6.21; the C wrappers are
`display_change_color_bg(const struct display_viewport *range, uint32_t color)` and
`display_change_color_fg(...)` (§8); a `NULL` range is `-1`.

### 4.20 Range colour and the viewport

Range colour ignores the active viewport entirely: `(row, col)` is an absolute screen cell and
clipping is only to the full grid. A rectangle wholly outside the grid, or one with zero rows
or cols, succeeds without changing a cell. Unlike `CLEAR`, it cancels no editor and clears
nothing; unlike `SET_COLOR`, it changes only the covered cells and leaves the colours used
for later text unchanged.

## 5. Host line editor

The editor is host state, not guest state. It is armed by the first `READ_LINE` that finds no
completed line, and it draws at the cursor position where it was armed. The echo and caret stay
inside the active viewport row; the line is capped at the columns left in that row.

| Input | Effect |
|---|---|
| Printable ASCII (0x20–0x7E) | insert at the caret; ignored at the capacity limit |
| Backspace (0x08) | erase the character before the caret |
| Left (0x0102) | move the caret left |
| Right (0x0103) | move the caret right |
| Enter (0x0D) | complete the line; the cursor moves to the first column of the active viewport on the next row (scrolling the viewport at its bottom); the echo stays visible |
| Escape (0x1B) | cancel; the echo is erased and the cursor returns to the arming position; no line is delivered |
| anything else | ignored by the editor and not queued for `GET_KEY` |

The echo uses the current colours and the current cursor. While the editor is active it
consumes every key, so raw `GET_KEY` input is only available when no editor is armed. A
completed line that no `READ_LINE` has collected leaves the editor inactive; keys typed in
that window go to the raw key queue.

### 5.1 Closing the input source

The host MAY close the input source when nothing more can arrive: a scripted session or pipe
reaching end of file, or a front end's close gesture. `Machine` uses the package's
`TextDisplay::close_input()`; the emulator closes it when `--display-input`'s script is
exhausted (§7), which is how a guest `getchar` loop sees end of input.

Closing:

- ignores later keys and text (the source stays closed until `Machine::reset()`),
- completes a non-empty editor draft as the final line, so an unterminated last line is still
  delivered, and cancels an empty draft,
- leaves an already completed line available to the next `READ_LINE`,
- makes `READ_LINE` and `GET_KEY` answer `-4` once their queued input is drained,
- leaves the screen, colours, cursor and click queue alone.

The input source is host state, not a guest command; a guest observes it only through `-4`.

## 6. Capability and version rule

This is an **ISA 1.x extension, not an ISA 1.0 instruction**. `kr216-isa.md` is frozen at 1.0
and its §13/§15.13 currently say calls 5 and above are reserved and trap. This document is the
proposal that claims call 5; the frozen ISA document is not edited here. The extension changes
no encoding, no trap vector and no existing SYS call, so an ISA 1.0 host and an ISA 1.0 image
are unaffected:

- **Old host, new image.** SYS 5 traps on the illegal-operand vector exactly as the frozen ISA
  says. A guest that wants to detect the display calls `INFO` and handles the trap, or probes
  first with `display_rows()` and treats a negative answer as "no display".
- **New host, old image.** The image never executes SYS 5, so nothing changes. An image that
  did execute SYS 5 on an ISA 1.0 host was already trapping; on the new host it now gets a
  device answer. Call numbers 6 and above still trap.
- **Version field.** `INFO` word 0 is the ABI version, 7 for this document. A new command, a
  changed block layout or a changed status value takes the next version; a guest MUST compare
  the version and MUST NOT use a layout or status it does not know. Adding key codes and cell
  codes is compatible and does not change the version. Version 2 added `DISPLAY_END_OF_INPUT`
  and the input-close rule of §5.1; version 3 added `SET_GRID`, `CLEAR_CELLS`, `CLEAR_TO_EOL`,
  `GET_CURSOR`, `READ_LINE_PREFILL` and `DISPLAY_GRID_FIXED`; version 4 adds `SET_VIEWPORT`,
  `GET_VIEWPORT`, `RESET_VIEWPORT` and the viewport scope of §4.15–§4.18; version 5 adds
  `CHANGE_COLOR_BG` and `CHANGE_COLOR_FG` (§4.19–§4.20); version 6 makes `CURSOR` and
  `GET_CURSOR` viewport-relative and preserves the cursor's relative cell across viewport
  changes (§4.6, §4.13, §4.15–§4.18; ADR 0089); version 7 makes `CLEAR` cancel an active
  editor and home the cursor to the viewport's top-left (ADR 0090). The default full-grid viewport keeps
  the version-3 behaviour; a version-3 host answers `-3` to the viewport commands and a
  version-4 host answers `-3` to the range-colour commands. A version 1 guest that reads input
  must treat any negative answer as "no input", because it has no name for `-4`.

Adoption into the frozen ISA takes the next `kr216-isa.md` revision: record SYS 5 in §13 and
change "5 and above" to "6 and above" in §15.13, citing this document.

## 7. Host API

The device is the shared `krc::display` package (`..\krcompiler`, installed as `krc-display`);
`kr216` does not carry a copy. `Machine` owns a `krc::display::TextDisplay` and exposes it:

```cpp
krc::display::TextDisplay& Machine::display();
const krc::display::TextDisplay& Machine::display() const;
```

`MachineOptions` carries `display_rows`, `display_cols`, `display_foreground` and
`display_background`, defaulted from `krc::display`'s constants. `Machine::do_sys()` translates
SYS 5's 16-bit block into the canonical 32-bit block and calls
`krc::display::DisplayService::execute` with a `DisplayMemory` over the machine's 64 KiB; it
never traps and always writes a status or result to R2. The command semantics, the cell model
and the line editor are the package's and are specified in `..\krcompiler\docs\display-abi.md`;
`tests/display_test.cpp` keeps the SYS-level marshalling evidence.

The shared `TextDisplay` owns the viewport. `viewport()` returns the `Viewport{row, col, rows,
cols}` in absolute screen cells, `viewport_full()` reports a full-grid rectangle,
`set_viewport()` validates and applies one, `reset_viewport()` restores the full grid and
`clear_viewport()` fills only the active viewport, cancels an active line editor and homes the
cursor to the viewport's top-left. The `CLEAR` command calls `clear_viewport()`;
`TextDisplay::clear()` remains the full-screen host operation, and `TextDisplay::reset()`
restores the full-grid viewport. `Machine::display()` exposes the same object, so a host
reading the display sees the active viewport.

A host that scripts input registers a callback:

```cpp
void Machine::set_display_input_refill(std::function<void()> refill);
```

It runs at the start of every SYS 5 `READ_LINE` and `GET_KEY`, before the command, so it can
queue text with `display().push_text()` once the poll has armed the editor, and call
`display().close_input()` when its script is exhausted. A windowed front end does not need it:
it pushes keys as the user types and closes the source with `close_input()` on its EOF gesture.

The console device is unchanged and is the debug serial port. SYS 1 (`write`) appends to
`Machine::console_output()` and the `0xFF00` data register does the same; SYS 2 (`read`) and
`0xFF02` consume `console_input()`. `--console` still makes the emulator read the console from
stdin, so an interactive debug session keeps working beside the display.

The emulator (`tools/kr216-emu`) renders the display through the shared `krc::presenter`
package (ADR 0074): `Machine` owns the `TextDisplay`, and the emulator owns the window and the
event loop. The presenter is a front-end dependency, so `kr216::core` stays free of a window
backend. The display options are canonical names of the family's `krvm surface 1` CLI
(`..\krcompiler\docs\vm-cli.md`), parsed through the installed header-only `krc-vmcli` package.
Options:

| Option | Effect |
|---|---|
| `--display[=MODE]` | present the text display; `MODE` is `auto` (the compiled backend: Win32 on Windows, SDL2 on Linux), `window` (require a platform window) or `headless`/`null` (the null backend, no window). `window` is the default; a bare `--display` is `auto`. The bare spelling is the VM's compatibility expansion of the surface option, which otherwise takes `--display=MODE` |
| `--display-font-scale <percent>` | presentation font scale for the text grid, 50-200, default **130** — the debugger DISPLAY terminal's default. 130% composes 10x21-pixel cells (the default 80x30 grid is 800x630); 100% is the native 8x16 cell (640x480). The window opens at the scaled natural size, so the setting is visible instead of being fitted away. Out-of-range values are a named usage error (125) |
| `--screenshot PATH` | after the run, write the last presented image as a binary P6 PPM; with no `--display` it stays headless and opens no window |
| `--display-input TEXT` / `--display-inputfile PATH` | queues text for the display line editor, one line at a time, and closes the input source when it is exhausted, so a `getchar` loop reaches EOF |
| `--kr216.display-dump` (`--display-dump`) | after the run, prints `console:` (the debug serial bytes) and `display:` (the screen rows as text) |

The parenthesized spellings are the pre-surface-1 aliases: they still work and print one
deprecation warning on stderr, which `--quiet` suppresses. `--display-dump` and
`--dump-disassembly` are the only names this VM deprecated into its own namespace; the other
display names were introduced by surface 1 and have no alias.

Display is on by default: a run with neither `--display` nor `--screenshot` presents in the
platform window, and the instruction budget defaults to `0` (no limit). A window backend that
cannot open is the named host error — 125 under `--exit-policy family`, the VM's own
host-error status under `legacy` — and never a silent fallback to headless. Automated callers
pass `--display=null` explicitly and an explicit `--max-steps` bound; omitting either option is
neither headless nor bounded. `--screenshot` without `--display` is the no-option form that
stays headless and writes the image without opening a window.

A windowed run forwards the presenter's neutral events into the device: printable input and the
editor keys (Backspace, Tab, Enter, Escape, Left, Right) call `push_text`/`push_key` exactly as
the scripted input does, and a mouse button calls `push_click` at the cell under the pointer.
Key-up, focus and wheel events have no display queue. The presenter pumps between
instruction chunks, so typing is delivered while the guest polls the display; the window closes
with the run. Closing the window while the guest is still running stops the machine where it is
and exits 0 with a diagnostic, because that stop is neither budget exhaustion nor a trap.

The window resizes in display cells. With an unlocked grid a user drag changes the host grid —
the guest observes the new geometry through `display_get_grid()`/`INFO` — and the window snaps
to the new whole-cell natural size. A guest-locked grid (`display_set_grid(rows, cols, 1)`) owns
the geometry: the window stops being user-resizable, any resize the host receives is followed by
a snap back to the locked natural size, and a `display_set_grid()` from the running guest moves
the window to the new natural size. The same policy is in `--display-font-scale`'s scaling: the
window's natural size is the grid times the scaled cell.

Every run with a presenter prints one diagnostic to stderr when it ends:

```text
kr216: display: <backend> backend <W>x<H>, <n> present(s), presentation hash <FNV-1a>
```

The hash and the PPM are deterministic and host-independent (compiled glyph data, integer
drawing); the committed golden is `tests/fixtures/presenter/hello-golden.ppm`. Presentation
changes nothing a script reads: the display diagnostic goes to stderr, so a headless
`--display-dump` run prints the same stdout whichever presenter backend rendered it.

A build configured with `-DKR216_DISPLAY=OFF` links no presenter. An explicit
`--display=null`/`headless` selects the null backend and runs without a window; the default
window, `--display=auto`/`window` and `--screenshot` need the presenter and fail with a
diagnostic instead of being silently ignored. That build is the headless path for a host that
cannot provision the SDL2 the installed Linux presenter package requires, so its callers pass
`--display=null` like every other build's automated callers.

The interactive surface of the debugger remains the DISPLAY view (phase 2), which reads the same
`TextDisplay`.

## 8. Guest runtime

`..\krcompiler` ships the guest side:

| File | Contents |
|---|---|
| `sysroot/include/krc/display.h` | the common C API `<krc/display.h>`: statuses (including `DISPLAY_END_OF_INPUT`), command/key/button codes, the `display_grid`/`display_cursor_info`/`display_viewport` structs and `display_*` declarations |
| `targets/kr216/runtime/syscalls.s` | `__krc_display` trampoline: R7 = 5, `sys`, result in R2; `__krc_write` / `__krc_exit` |
| `targets/kr216/runtime/display.c` | the kr216 wrappers: `display_clear/rows/cols/get_grid/set_grid/set_viewport/get_viewport/reset_viewport/set_color/get_color/putc/puts/cursor/get_cursor/clear_cells/clear_to_eol/read_line/get_key/get_click` |
| `targets/kr216/runtime/libc.c` | stdio over the display (below), `rand`/`srand`, strings and memory, and `__krc_debug_write` for the console |

The common header is staged with the rest of the common sysroot, so `#include <krc/display.h>`
resolves under `krc --target=kr216`. A program links `display.c` beside the rest of the kr216
runtime; the wrappers build the 16-bit blocks of §4 and return R2 as-is. `display_read_line`
NUL-terminates its buffer when the returned length leaves room.

### 8.1 stdio is the display; the console is the debug serial port

| Function | Path |
|---|---|
| `putchar`, `puts`, `printf` (all conversions including `%s`) | `DISPLAY_CMD_PUT_CHAR` / `DISPLAY_CMD_PUT_STRING` |
| `getchar`, `getc`, `getc(stdin)` | `DISPLAY_CMD_READ_LINE` on the host line editor |
| `__krc_debug_write(buffer, count)`, or SYS 1 directly | the console device (debug serial) |

`getchar` keeps a per-program 256-byte line buffer. It polls `display_read_line` until the
host has a completed line (`DISPLAY_NOT_READY` means the host is still editing), serves the
line's bytes followed by `'\n'`, and returns `-1` at end of input: either
`DISPLAY_END_OF_INPUT` when the host closed the source (§5.1) or a hard display failure. A
line the host can deliver is at most the editor's capacity and the columns left in the active
viewport row, so it always fits the buffer with room for the terminator.

`rand`/`srand` are the 32-bit LCG KR32 and KR232 use (`1103515245 * state + 12345`, result
`(state >> 16) & 0x7FFF`), with `sys_random` as the step, so a seeded program answers the same
sequence on every target.

`__krc_debug_write` is the explicit serial path: it calls `__krc_write(1, ...)` and never goes
through stdio. printf-style debug output is therefore not available on the console; a program
that wants both streams keeps its display output in `printf` and its serial output as raw
bytes.

## 9. Tests and evidence

- `..\krcompiler`'s unit `tests/unit/test_display_text.cpp`,
  `test_display_surface.cpp` and `test_display_service.cpp` cover the device, the framebuffer
  core and the dispatcher, including the canonical marshalling, `close_input()` and the `-4`
  statuses.
- The cross-VM parity matrix (`krcm/tests/unit/display_parity_matrix.h`, cited by
  `..\krcm\docs\display-abi.md` §7.2) runs the same named cases over every binding; the kr216
  run is inside `tests/display_test.cpp` (row `kr216_display`) and marshals the canonical
  block into the 16-bit layout of §4, so a kr216 drift fails the case that names the family
  rule.
- `tests/display_test.cpp` (kr216, host) covers the SYS 5 front end: defaults through
  `MachineOptions`, `INFO`, colour round-trips, `PUT_CHAR`/`PUT_STRING` wrapping and control
  codes, the cursor, every bad-block/bad-pointer path, the key and click queues, the line
  editor, `reset`, the 16-bit `INFO`/`GET_COLOR`/`GET_CLICK` marshalling, the display input
  refill (including `-4` when the script is exhausted), and the console/display split.
- `src216/display.c` is the guest evidence for the raw wrappers: it calls every wrapper and the
  raw hypercall under the emulator, checks the documented statuses and exits 42. Its CTest row
  is `guest_display`.
- `src216/stdio.c` is the stdio evidence: `printf` writes the screen, `getchar`/`getc` read the
  host-edited lines, `rand` is deterministic, a `getchar` loop reaches EOF when the scripted
  input is exhausted, and the explicit `__krc_debug_write` text appears only in the console
  section. Its CTest row is `guest_stdio`.
- `guest_tictactoe` builds `..\krcompiler\examples\tictactoe.cpp` with the kr216 runtime and no
  input/PRNG shims, plays a scripted game through the display line editor and exits 0 at EOF.
- `tests/presenter_test.cpp` (`display_presenter`) drives the emulator's display session
  headlessly: the `TextDisplay` renders at 640x480, an unchanged screen presents once and hashes
  identically in a second session, a changed cell repaints, and text, the editor keys and a click
  reach the device's line editor, key queue and click queue.
- The display CLI rows run headless over the image `guest_hello` builds.
  `display_null_matches_dump` checks that a `--screenshot` run with no `--display` (the headless
  no-option form) prints the same stdout as an explicit `--display=null` run,
  `display_screenshot_golden` compares the PPM written by that no-`--display` run with
  `tests/fixtures/presenter/hello-golden.ppm` byte for byte, and `display_presentation_hash`
  pins the final presentation hash under `--display=null`. `display_invalid_mode` pins the
  status-2 diagnostic of an unknown `--display` value. Every scripted row that runs the guest
  passes `--display=null` and an explicit `--max-steps` bound, because both defaults are the
  interactive ones.
- The guest rows are opt-in: `-DKR216_BUILD_GUEST_TESTS=ON`.
- `..\krcompiler`'s `krc_kr216_display_link` compiles the runtime and a fixture that calls
  every wrapper and references `getchar`/`rand`/`srand`, links the image and checks that the
  entry points survive in its symbol payload; `krc_display_package_consumer` installs the
  build tree into a private prefix and builds a separate CMake project against
  `find_package(krc-display)`.
- `..\krcompiler`'s `krc_run_display_errata_kr216` builds `tests/fixtures/c/display_errata.c`
  with this runtime, runs it under the emulator, and asserts the C-level edge statuses (an
  out-of-range cell code, the line-capacity bound, required `NULL` pointers, an unbounded
  clear count) that the same source checks on kr32 and kr232.

## 10. Deferred

- **UTF-8 strings.** A future revision can define `PUT_STRING` as UTF-8 and keep 16-bit cell
  codes; today every byte is a code.
- **Cell readback.** A command that returns cells would let a guest verify its own drawing;
  it would also make the host's screen state part of the guest's observable model.
- **Interrupts and a WaitingForHost stop state.** Version 2 stays polled.
- **Wheel and pointer motion.** Clicks carry a button mask at a cell coordinate only; a wheel
  event has no display command to reach.
- **Cursor shape and blinking.** The ABI carries position and visibility only; a renderer
  chooses how to draw the cursor.

## 11. Version history

| Version | Date | Change |
|---|---|---|
| 0.1 | 2026-11-27 | First draft: machine model, SYS 5 ABI, command set, line editor, guest runtime, capability rule. |
| 0.2 | 2026-11-27 | The device moved to KRCompiler's shared `krc::display` package and the guest API to the common `<krc/display.h>`; this document now records the kr216 binding and cross-references `..\krcompiler\docs\display-abi.md`. |
| 0.3 | 2026-11-27 | Display ABI version 2: `DISPLAY_END_OF_INPUT` (-4) and the host input-close rule (§5.1). stdio (putchar/puts/printf/getchar/getc) is defined on the display and the console becomes the debug serial port; the runtime gains `getchar`/`getc`, `rand`/`srand` and `__krc_debug_write`, and the emulator gains `--display-input`/`--display-dump`. |
| 0.4 | 2026-12-01 | The emulator renders the display through the shared `krc::presenter` package: `--display`, `--screenshot`, forwarded window input, the presentation-hash diagnostic and the `-DKR216_DISPLAY=OFF` headless build path (§7). The device model and the guest ABI are unchanged. |
| 0.5 | 2026-12-01 | The emulator adopts the family's `krvm surface 1` CLI (ADR 0074) through the installed `krc-vmcli` package: `--display`, `--screenshot` and the input options are the shared canonical spellings, the bare `--display` stays as this VM's compatibility expansion of the auto mode, and `--display-dump`/`--dump-disassembly` become deprecated aliases of the namespaced names that warn once and are suppressed by `--quiet` (§7). |
| 0.6 | 2026-12-01 | The displayed defaults become the family's 2026-12-01 decision (ADR 0074 implementation decision 11): a run with no `--display` presents the platform window, `--screenshot` without `--display` stays headless, and `--max-steps` `0` (no limit) is the default. Every scripted row passes `--display=null` and an explicit budget, and a build without the presenter accepts `--display=null` while the default window is its named host error (§7, §9). |
| 0.7 | 2026-12-02 | Display ABI version 3: `SET_GRID` (10), `CLEAR_CELLS` (11), `CLEAR_TO_EOL` (12), `GET_CURSOR` (13) and `READ_LINE_PREFILL` (14), the struct cursor C API and `DISPLAY_GRID_FIXED` (-5). The grid lock is advisory to the host window and reset clears it; erases use code 0 with the current colours, never move the cursor and never wrap (§3, §4.10–4.13). |
| 0.8 | 2026-12-04 | Display ABI errata: the C wrapper rejects an out-of-range cell code instead of truncating it to the 16-bit word (§4.4), the line capacity is bounded 1–`0xFFFF` in every binding (§4.7, §4.14), the clear count has no upper bound and clips (§4.11), and `DISPLAY_GRID_FIXED` is the shared library's fixed-policy refusal, applied to a different geometry only (§4.10). A fixed-policy test was added to the SYS 5 host suite and the cross-VM `krc_run_display_errata_kr216` row runs the same edge checks as kr32 and kr232 (§9). |
| 0.9 | 2026-12-21 | Display ABI version 4: `SET_VIEWPORT` (15), `GET_VIEWPORT` (16) and `RESET_VIEWPORT` (17), the absolute viewport rectangle and its scope (§3, §4.15–4.18). The default full-grid viewport keeps version-3 behaviour; `CLEAR`, text output, erase, cursor validation and the line editor are viewport-local (ADR 0084). |
| 0.10 | 2026-12-23 | Display ABI version 5: `CHANGE_COLOR_BG` (18) and `CHANGE_COLOR_FG` (19), a 12-byte 16-bit block (`row, col, rows, cols, color_low, color_high`) recolouring an absolute grid rectangle (the active viewport is ignored; only the full grid clips) without changing codes, the other colour, cursor, editor or queues. The C API takes a `const struct display_viewport *range` and `NULL` is `-1` (ADR 0085). |
| 0.11 | 2026-12-26 | Display ABI version 6: `CURSOR` and `GET_CURSOR` use coordinates relative to the active viewport's top-left; the cursor keeps its relative cell when the viewport moves, resets or the grid resizes (clamping to a smaller viewport). Viewport and range-colour rectangles and clicks remain absolute (ADR 0089). |
| 0.12 | 2026-12-26 | Display ABI version 7: `CLEAR` cancels an active line editor and homes the cursor to the active viewport's top-left `(0, 0)` cell while still clearing only the viewport and leaving visibility and input queues unchanged (ADR 0090). |
