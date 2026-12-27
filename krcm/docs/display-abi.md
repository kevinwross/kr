# Display ABI

| | |
|---|---|
| Status | **Current, version 7** — implemented in KRCompiler's `krcm::display` package and bound to a hypercall by `kr216`, `kr232` and `kr32` |
| Date | 2026-11-27T21:56:53-08:00 |
| Authority | The six user decisions of 2026-11-27 fix the device shape: 80x30 default, 16-bit cell codes with 8-bit guest strings, polled input, XRGB8888 with no alpha, left/right/middle mouse buttons, and the command set below. Version 2 adds the end-of-input status so a host can close stdin. Version 3 adds the grid request/lock, cell erase, cursor query and prefilled line-editor commands. Version 4 adds the absolute text-output viewport and its commands (ADR 0084). Version 5 adds the range-colour commands (ADR 0085). Version 6 makes cursor coordinates viewport-relative and preserves the cursor's relative cell across viewport changes (ADR 0089); viewport and range-colour rectangles remain absolute. Version 7 makes `CLEAR` cancel an active line editor and home the cursor to the viewport's top-left cell (ADR 0090). |
| Applies to | KRCompiler's `krcm::display` host library and `<krc/display.h>` guest header, each VM that binds the display family to a hypercall, and the debugger surfaces that render it |
| Related | `../../vm/kr216/kr216-display.md` records the kr216 binding and its ISA 1.x extension proposal |

The key words MUST, MUST NOT, SHOULD and MAY are used as in RFC 2119.

The display is a host-owned character device. A guest has no screen memory and no command
returns a cell: it writes through the command set below and reads input from polled queues.
The host owns the grid, the active viewport, the cursor, the line editor and the input events.

## 1. What is common and what is per-VM

| Layer | Owner |
|---|---|
| Command numbers, statuses, block field layouts, key and button codes, device semantics | This document |
| The hypercall number, the registers that carry command/block/length/result, and the mechanics of entering the host | Each VM (see §2) |
| The guest C API `<krc/display.h>` and the `display_*` wrappers | KRCompiler, implemented per VM under `krc/targets/<vm>/runtime/` |
| The host device, dispatcher and framebuffer core | KRCompiler's `krcm::display` package (§7) |
| Rendering the cells and forwarding input | A debugger front end (later task), not this ABI |

The display family is one reserved hypercall number per VM. The command number inside it is the
common axis; a VM MAY put the same family on a different hypercall and does not change the
command numbers.

## 2. VM binding

1. A VM that provides the display MUST reserve one hypercall number or trap/vector for the
   whole family. It MUST NOT allocate a new number per command.
2. On entry the VM carries the command number, the guest argument-block address and the
   block length in its own way; on return its result register carries the status or result
   below, as a signed value.
3. A VM without the display leaves the hypercall reserved, so a guest's capability probe traps
   or answers with a host-defined failure. There is no command outside the family that
   reveals a display.
4. The guest block belongs to the VM. Its length and layout are the VM's marshalling of the
   canonical block (§3); the command semantics do not change with the word size.
5. Statuses are `0`, `-1`, `-2`, `-3`, `-4` and `-5` (§4). A VM whose registers are 16 bits
   wide sign-extends the status into its result register.

`kr216` is the reference binding: SYS 5, R2 = command then result, R3 = block address,
R4 = block length, 16-bit little-endian words (`../../vm/kr216/kr216-display.md`).

`kr232` binds the family to SYS 5 with the canonical 32-bit block in R2/R3/R4
(`../../vm/kr232/kr232-devices.md` §7.5). `kr32` binds it to SYS 60 (its `SYSCALL` immediate
must be 32–255 and 32–43 are its other host services): R0 = command then status/result,
R1 = block address, R2 = block byte length, 32-bit little-endian words; the guest
runtime is `krc/targets/kr32/runtime/display.c` with the trampoline in `display_call.s`
(`../../vm/kr32/docs/display-abi.md`).

## 3. Canonical argument block

The canonical block is an array of little-endian 32-bit words. A command names the exact
number of words it carries; a block of any other length is `-1`. An unknown command number
is `-3` whatever block it supplies (§4). All values are 32-bit; a 16-bit VM zero-extends the
fields it marshals (§5.2).

| Command | # | Canonical words | In | Out |
|---|---:|---:|---|---|
| `INFO` | 0 | 4 | — | abi version, rows, cols, reserved (0) |
| `CLEAR` | 1 | 0 | — | — |
| `SET_COLOR` | 2 | 2 | foreground, background | — |
| `GET_COLOR` | 3 | 2 | — | foreground, background |
| `PUT_CHAR` | 4 | 1 | cell code | — |
| `PUT_STRING` | 5 | 2 | guest address, byte count | — |
| `CURSOR` | 6 | 3 | row, column, visible (0/1) | — |
| `READ_LINE` | 7 | 2 | guest buffer address, capacity | result length, `-1`, `-2` or `-4` |
| `GET_KEY` | 8 | 0 | — | result key code, `-2` or `-4` |
| `GET_CLICK` | 9 | 3 | — | row, column, button mask |
| `SET_GRID` | 10 | 3 | rows, cols, locked (0/1) | — |
| `CLEAR_CELLS` | 11 | 1 | count | — |
| `CLEAR_TO_EOL` | 12 | 0 | — | — |
| `GET_CURSOR` | 13 | 3 | — | row, column, visible (0/1) |
| `READ_LINE_PREFILL` | 14 | 3 | buffer address, capacity, prefill address (0 = none) | result length, `-1`, `-2` or `-4` |
| `SET_VIEWPORT` | 15 | 4 | row, col, rows, cols | — |
| `GET_VIEWPORT` | 16 | 4 | — | row, col, rows, cols |
| `RESET_VIEWPORT` | 17 | 0 | — | — |
| `CHANGE_COLOR_BG` | 18 | 5 | row, col, rows, cols, colour | — |
| `CHANGE_COLOR_FG` | 19 | 5 | row, col, rows, cols, colour | — |

Canonical block, word by word:

| Word | `INFO` | `SET_COLOR` / `GET_COLOR` | `PUT_STRING` | `CURSOR` / `GET_CURSOR` | `READ_LINE` | `READ_LINE_PREFILL` | `GET_CLICK` | `SET_GRID` | `SET_VIEWPORT` / `GET_VIEWPORT` | `CLEAR_CELLS` | `CHANGE_COLOR_BG` / `CHANGE_COLOR_FG` |
|---:|---|---|---|---|---|---|---|---|---|---|---|
| 0 | abi version | foreground | address | row | buffer | buffer | row | rows | row | count | row |
| 1 | rows | background | byte count | column | capacity | capacity | column | cols | col | | col |
| 2 | cols | | | visible | | prefill address | buttons | locked | rows | | rows |
| 3 | reserved (0) | | | | | | | | cols | | cols |
| 4 | | | | | | | | | | | colour |

`PUT_CHAR` word 0 is the cell code. `CLEAR`, `GET_KEY` and `RESET_VIEWPORT` carry no block; the
VM ignores its block registers for them. `SET_VIEWPORT`'s and `GET_VIEWPORT`'s four words are
absolute 0-based screen cells (§6.17, §6.18). `CHANGE_COLOR_BG`'s and `CHANGE_COLOR_FG`'s
`row`, `col`, `rows` and `cols` are absolute 0-based grid cells or extents and each is a
16-bit quantity in every binding (§5.2, §6.21); the fifth word is the full 32-bit XRGB8888
colour. The active viewport does not offset or clip that rectangle.

## 4. Statuses

| Status | Value | Meaning |
|---|---:|---|
| `DISPLAY_OK` | 0 | the command succeeded |
| `DISPLAY_BAD_ARGUMENT` | -1 | bad block, bad length, bad pointer or bad argument value (including an invalid viewport) |
| `DISPLAY_NOT_READY` | -2 | no key/click is queued, or a line is still being edited |
| `DISPLAY_UNKNOWN_COMMAND` | -3 | the binding does not know the command number |
| `DISPLAY_END_OF_INPUT` | -4 | `READ_LINE`/`GET_KEY` only: the host input source is closed and nothing more will arrive |
| `DISPLAY_GRID_FIXED` | -5 | `SET_GRID` only: the host's fixed grid policy refused a different geometry, and the display is unchanged |

`READ_LINE` and `GET_KEY` return a non-negative result instead of `0`; only `-2` means
"nothing yet" while the source is open, and only `-4` means "nothing ever again". An unknown
command MUST answer `-3` rather than trap, whatever words or block it supplies. `-4` is
additive for every other command: a host that has closed its input still answers `CLEAR`,
`PUT_CHAR` and the rest normally.

## 5. Field and buffer rules

### 5.1 Guest buffers

`PUT_STRING` reads the byte range `address .. address + byte count - 1`. `READ_LINE` writes
`capacity` bytes at its buffer address, and only the returned line bytes belong to the result.
A byte range that the VM cannot address in guest data memory is `-1`, never a fault; a VM
MUST validate the range before touching memory and MUST NOT route the copy through a device
or MMIO accessor. An empty `PUT_STRING` (count 0) succeeds and writes nothing.

The canonical service takes a `DisplayMemory` view from the VM: `valid_range`, `read` and
`write`. A VM implements it over the memory its guest can address; the address map's reserved
windows and null page stay outside it.

### 5.2 16-bit marshalling

A 16-bit target marshals the canonical block as one 16-bit little-endian word per canonical
field. Every word is zero-extended into the 32-bit field it carries, and the guest block
length is the exact byte count of the layout below (twice the word count), validated like the
canonical word count.

| Command | Words | In/out fields, in word order |
|---|---:|---|
| `INFO` | 4 | out: abi version, rows, cols, reserved (0) |
| `CLEAR` | 0 | — |
| `SET_COLOR` | 4 | in: foreground low, foreground high, background low, background high |
| `GET_COLOR` | 4 | out: the same four words |
| `PUT_CHAR` | 1 | in: code |
| `PUT_STRING` | 2 | in: address, byte count |
| `CURSOR` | 3 | in: row, column, visible |
| `READ_LINE` | 2 | in/out: buffer address, capacity |
| `GET_KEY` | 0 | — |
| `GET_CLICK` | 3 | out: row, column, buttons |
| `SET_GRID` | 3 | in: rows, cols, locked |
| `CLEAR_CELLS` | 1 | in: count |
| `CLEAR_TO_EOL` | 0 | — |
| `GET_CURSOR` | 3 | out: row, column, visible |
| `READ_LINE_PREFILL` | 3 | in/out: buffer address, capacity, prefill address (0 = none) |
| `SET_VIEWPORT` | 4 | in: row, col, rows, cols |
| `GET_VIEWPORT` | 4 | out: row, col, rows, cols |
| `RESET_VIEWPORT` | 0 | — |
| `CHANGE_COLOR_BG` | 6 | in: row, col, rows, cols, colour low, colour high |
| `CHANGE_COLOR_FG` | 6 | in: row, col, rows, cols, colour low, colour high |

A field that fits 16 bits — `rows`, `cols`, `code`, `row`, `column`, `col`, `visible`, `locked`,
`count`, `buttons`, and every address, length and capacity — is one 16-bit word: its low 16
bits, zero-extended. A 32-bit colour is two words, low word first. A guest pointer is the
guest's own 16-bit address. The 16-bit layout cannot carry a value above `0xFFFF`, so a
16-bit VM's wrapper rejects such a C argument with `-1` before marshalling. A 32-bit binding
carries the full value in the canonical block: an address above `0xFFFF` is an ordinary
32-bit guest address there, while the fields that are 16-bit quantities on every VM follow
the paragraph below.

The 16-bit-quantity fields in every binding, not only in the 16-bit one, are `PUT_CHAR`'s
`code`, `READ_LINE`/`READ_LINE_PREFILL`'s `capacity`, and `SET_VIEWPORT`/`GET_VIEWPORT`'s
`row`, `col`, `rows` and `cols`, plus `CHANGE_COLOR_BG`/`CHANGE_COLOR_FG`'s `row`, `col`,
`rows` and `cols`. A `code` or `capacity` below 0 or above `0xFFFF` is
`DISPLAY_BAD_ARGUMENT` on every VM, and each C wrapper rejects it before the hypercall, so a
16-bit VM never truncates it to a word. The four viewport fields are `uint16_t` in the C API,
as are the four range-colour fields, and a canonical viewport or range-colour field word above
`0xFFFF` is `DISPLAY_BAD_ARGUMENT` from the service. A `CLEAR_CELLS` `count` has no upper
bound: the host erases at most the cells left in the cursor's row, so a larger count clips at
the last column of the active viewport rather than failing (§6.13).

## 6. Command semantics

### 6.1 `INFO`

Answers the ABI version and geometry. Version 7 is this document; it makes `CLEAR` home the
cursor to the viewport origin and cancel an active line editor (§6.2), on top of the version-6
viewport-relative `CURSOR` and `GET_CURSOR` (§6.6, §6.15), the version-5
range-colour commands `CHANGE_COLOR_BG` and `CHANGE_COLOR_FG` (§6.21), the version-4 viewport
commands (§6.17–§6.19) and their scope (§6.20). A guest MUST read the version and MUST NOT
assume a layout it does not know. A new command or a changed block layout takes the next
version; new key or cell codes do not.

### 6.2 `CLEAR`

Fills every cell inside the active viewport with the current colours and code 0. Cells outside
the viewport are unchanged. An active line editor is cancelled and its echo is cleared. The
cursor moves to the active viewport's top-left cell (`CURSOR`/`GET_CURSOR` coordinate `(0, 0)`);
its visibility and the input queues are unchanged.
The host library's full-screen `TextDisplay::clear()` is separate from this command (§7).

### 6.3 `SET_COLOR` / `GET_COLOR`

Colours are XRGB8888: the high byte is stored and returned verbatim and is not interpreted, so
there is no alpha blending. The default foreground is `0xFFFFFFFF` (white), the default
background `0xFF000000` (black). The colours apply to text written afterwards, to `CLEAR`, to
scrolling and to the line editor's echo. The viewport changes where output goes, not the
colours: cells inside and outside it use the same colour state.
`CHANGE_COLOR_BG` and `CHANGE_COLOR_FG` (§6.21) recolour existing cells only; they do not
change the current colours used by later text, `CLEAR`, scrolling or the editor echo.

### 6.4 `PUT_CHAR`

Stores one cell at the cursor and advances it inside the active viewport. `0x08` Backspace
moves left one column and never past the viewport's left edge (it never crosses a row);
`0x09` Tab advances to the next multiple of 8 columns counted from the viewport's left edge,
wrapping to the viewport's first column of the next row when it would pass its last column;
`0x0A` Line feed moves to the viewport's first column of the next row (scrolling the viewport
at its bottom); `0x0D` Carriage return moves to the viewport's first column of the current
row. Other codes are stored as cells. A write past the viewport's last column wraps to its
first column of the next row, and a write past its last row scrolls only the viewport's rows
up one; cells outside the viewport never change. The code is a 16-bit quantity in every
binding: a value outside `0x0000`–`0xFFFF` is `-1` and stores nothing, and a 16-bit VM rejects
it rather than truncating it (§5.2).

### 6.5 `PUT_STRING`

Each byte of the range is one 16-bit cell code, written through `PUT_CHAR`'s rules. The bytes
are 8-bit ASCII today; a future version may define UTF-8 without changing the count field.
`PUT_CHAR`'s rules are viewport-local, so each byte wraps, scrolls and applies its control
inside the active viewport.

### 6.6 `CURSOR`

Sets the cursor position and visibility. `row` and `column` are 0-based coordinates on the
active viewport surface: `(0, 0)` is the viewport's top-left screen cell, and the mouse-visible
screen cell is `(viewport.row + row, viewport.col + column)`. They must satisfy
`row < viewport.rows` and `column < viewport.cols`; an out-of-range position, or a visibility
other than 0/1, is `-1` and leaves the cursor and visibility unchanged.

### 6.7 `READ_LINE`

Polled:

1. No line editing, no completed line, input source open: the host arms the line editor at the
   cursor and answers `-2`.
2. A line is being edited: every call answers `-2` and the editor state is unchanged.
3. A line is complete: the next call copies its bytes to the buffer (no terminator), answers
   the length and forgets the line.
4. A completed line longer than the caller's capacity is `-1` and the line stays pending.
5. A capacity of 0 or above `0xFFFF`, or an invalid buffer range, is `-1` without arming or
   consuming anything. The capacity is a 16-bit field in every binding (§5.2).
6. The host input source is closed (§6.11) and no line is complete: the call answers `-4`.
   A non-empty draft the editor held when the source closed is completed first, so it is
   delivered by the `-4` call's predecessor rules (a line, then `-4` from the next call).

The editor caps a line at `capacity - 1` bytes and at the columns left in the active viewport
row. Its echo, caret, wrapping and bottom scroll stay inside the active viewport, and Enter
moves the cursor to the viewport's first column of the next row (§6.10). The guest only ever
receives a completed line. The C wrapper NUL-terminates the buffer when the returned length
leaves room.

### 6.8 `GET_KEY`

Returns the oldest queued key, or `-2` while the input source is open and the queue is empty.
Once the source is closed it returns `-4` after the queued keys are drained. Key codes are
`0x0000-0x7FFE`; the negative range of a 16-bit result is how "no key" and "input closed" are
reported. A host code above `0x7FFE` is out of range and is not queued (`TextDisplay::push_key`
ignores it); it never consumes a poll.

| Key | Code |
|---|---:|
| Backspace | 0x08 |
| Tab | 0x09 |
| Enter | 0x0D |
| Escape | 0x1B |
| Printable ASCII | the ASCII code |
| Left arrow | 0x0102 |
| Right arrow | 0x0103 |

The host front end maps physical keys to these codes; codes in the range may grow without an
ABI version change.

### 6.9 `GET_CLICK`

Returns `0` with row, column and button mask when a click is queued, or `-2` with the block
untouched. Row and column are absolute screen cell coordinates, and a click queued outside the
grid is returned unchanged rather than clamped. The viewport does not clip, offset or filter a
click. Buttons: left 1, right 2, middle 4. There is no wheel event in version 7.

### 6.10 Line editor

The host editor is armed by the first `READ_LINE` that finds no completed line and draws at
the arming cursor inside the active viewport. Printable ASCII inserts at the caret; Backspace
erases before it; Left and Right move it; Enter completes and moves the cursor to the first
column of the active viewport on the next row (scrolling the viewport at its bottom), leaving
the echo visible; Escape cancels, erases the echo and returns the cursor to the arming
position. The echo and caret never leave the viewport row: the line is capped at the columns
left in that row, the echo stops at the viewport's right edge, and a caret at the limit sits
on the last viewport column. While the editor is active it consumes every key, so a key it
ignores is not queued for `GET_KEY`.

### 6.11 Closing the input source

The host MAY close its input source when nothing more will ever be typed: a pipe or scripted
session reaching end of file, or a user pressing the front end's close/EOF gesture. Closing is
host state, not a command; the guest observes it only through `READ_LINE` and `GET_KEY`
answering `-4`.

Closing the source:

- ignores every later key or text event; the host does not reopen it,
- completes an armed editor's non-empty draft as its final line (the echo stays and the cursor
  moves as Enter would) and cancels an empty draft,
- delivers a line that was already complete normally, then `-4` on the next call,
- leaves the viewport, the click queue, the screen, the colours and the cursor alone.

`TextDisplay::close_input()` is the host call. `reset()` reopens the source, like every other
device reset. A front end that never closes keeps the version 1 behaviour: `-2` means "nothing
yet" forever.

### 6.12 `SET_GRID`

Requests a geometry and a lock. The block is `rows, cols, locked`; rows and cols must be
non-zero and fit the host limit, and locked must be 0 or 1. The host applies the request
only if it can satisfy it; otherwise the answer is `-1` and the display is unchanged. A host
whose window policy is fixed refuses a *different* geometry with `-5` and leaves the display
unchanged, while a request that only changes the lock is still applied. The shared host
library enables that policy through `TextDisplay::set_grid_fixed`; a host with a resizable
window leaves it off, so the status appears only on a host that opts in. The lock is advisory
to the host's window policy: a guest can always unlock by sending `locked = 0`. The actual
geometry is read back with `INFO`.

Resizing preserves the overlapping top-left cells, blanks the newly exposed cells with the
current colours, and cancels an active line editor so the echo cannot be left outside the new
cells. The viewport follows the resize: a viewport that covered the full grid becomes the full
new grid; otherwise it becomes the intersection of its old rectangle with the new grid, or the
full new grid when that intersection is empty (§6.20). The cursor keeps its viewport-relative
row and column from just after the editor cancellation, clamped to the resulting viewport.

### 6.13 `CLEAR_CELLS`

Erases up to `count` cells starting at the cursor, in the current row only and clipped at the
active viewport's right edge. A blank is code 0 with the current foreground and background.
The cursor does not move and nothing wraps or scrolls. A count past the viewport's last
column clips at that last cell; count 0 is a no-op. The count has no upper bound, because the
operation never leaves the cursor's row: any value at or above the cells remaining in the
viewport row erases exactly those cells. The canonical block carries a 32-bit count; the C
wrapper rejects a negative `int` with `-1` before the command (§8.1).

### 6.14 `CLEAR_TO_EOL`

Erases from the cursor through the last column of the active viewport in the current row,
with the same blank, clipping and cursor rules as `CLEAR_CELLS`. At the viewport's last
column it clears that one cell.

### 6.15 `GET_CURSOR`

Returns the current row, column and visibility (0/1) in the three block words. Row and column
are 0-based coordinates relative to the active viewport's top-left (`0 <= row < viewport.rows`,
`0 <= column < viewport.cols`); they are never absolute screen cells. The visibility is the
stored device flag, not a claim that the cursor is inside the visible window.

### 6.16 `READ_LINE_PREFILL`

The prefilled form of `READ_LINE`: the block is `buffer address, capacity, prefill
address`. A prefill address of 0 means an empty line. Otherwise the host reads a
NUL-terminated string at the prefill address, bounded by `capacity`, and requires it to be
printable ASCII, shorter than `capacity`, and no wider than the columns left in the active
viewport row. The string is read only on the arming call and becomes the editor's initial
content; the caret starts after its last character. The output buffer is untouched until a
line is delivered and is NUL-terminated like `READ_LINE`. A prefill of length `capacity` (no
room for the terminator), a missing NUL, a non-printable byte, or a prefill wider than the
viewport row is `-1` and does not arm the editor.

### 6.17 `SET_VIEWPORT`

Sets the active viewport. The block is `row, col, rows, cols`: the rectangle of `rows` rows and
`cols` columns whose top-left cell is the absolute screen cell `(row, col)`. The rectangle is
`row .. row + rows - 1` by `col .. col + cols - 1`; all four fields are 0-based screen cells or
extents, never viewport-relative, and each is a 16-bit quantity in every binding (§5.2).

The request is valid only when `rows` and `cols` are non-zero and the whole rectangle lies
inside the current grid: `row + rows <= grid rows` and `col + cols <= grid cols`. An invalid
request answers `-1` and changes nothing: the viewport, grid, cursor, line editor and cells
stay as they were.

A valid request that names the rectangle already active is a no-op and answers `0`; an active
line editor survives. A valid request that changes the rectangle sets the viewport, cancels an
active line editor and keeps the cursor on the same viewport-relative row and column: the
cursor moves with the rectangle and is clamped only when the new rectangle's rows or columns
are too small to contain that relative cell. Apart from erasing the echo of a cancelled line
editor (as Escape does, §6.10), it stores or clears no cells: cells inside and outside the
viewport keep their contents and colours until a later command changes them. The grid geometry
and `INFO` are unchanged; read the active rectangle back with `GET_VIEWPORT`.

### 6.18 `GET_VIEWPORT`

Returns the active viewport in the four block words `row, col, rows, cols`, in absolute 0-based
screen cells. The rectangle is always valid and wholly inside the current grid; its default is
`(0, 0, grid rows, grid cols)`. The command has no inputs, changes nothing, and is not itself
restricted by the viewport, so a guest can always read it back.

### 6.19 `RESET_VIEWPORT`

No block. Restores the full-grid viewport `(0, 0, grid rows, grid cols)`. It clears or
recolours no cell itself; cancelling an active line editor erases that editor's echo, as Escape
does (§6.10). When the viewport already covers the full grid the call is a no-op and an active
line editor survives. Otherwise it is a viewport change: an active line editor is cancelled and
the cursor keeps its viewport-relative row and column, now measured from the full grid's
top-left (and clamped if necessary). It is not the device reset: the grid, colours, cursor
visibility, input queues and any completed line are unchanged.

### 6.20 Viewport scope

A viewport is one absolute rectangle of the grid; the default covers the whole grid, so a guest
that never sends `SET_VIEWPORT` sees the version-3 behaviour. The viewport does not change the
grid geometry or the command set. Its effects are:

- **Clear.** `CLEAR` clears only the active viewport. `CLEAR_CELLS` erases from the cursor to at
  most the viewport's last column in the cursor's row; `CLEAR_TO_EOL` erases through that
  column. `CLEAR` also cancels an active line editor and homes the cursor to the viewport's
  top-left; `CLEAR_CELLS` and `CLEAR_TO_EOL` do neither. Erasing never touches a cell outside
  the viewport.
- **Text output.** `PUT_CHAR` and `PUT_STRING` write, advance, wrap, scroll and apply their
  controls inside the viewport: Backspace stops at its left edge, Tab counts multiples of 8
  from its left edge, and Carriage return and a new row start at its first column. Scrolling
  moves only the viewport's rows; cells outside the viewport never change.
- **Cursor.** Coordinates are relative to the active viewport's top-left: `CURSOR` rejects a
  row at or beyond `viewport.rows` or a column at or beyond `viewport.cols` with `-1` and leaves
  the cursor unchanged; `GET_CURSOR` returns that relative position, which is always inside the
  viewport. Moving, resetting or resizing the viewport preserves the relative cell and clamps
  only when the new surface is smaller. Changing the viewport to a different rectangle still
  cancels an active editor and restores its arming cell first.
- **Line editor.** `READ_LINE` and `READ_LINE_PREFILL` echo and edit only in the viewport row:
  the line is capped by the columns left in that row, the echo stops at the viewport's right
  edge, and Enter moves to the viewport's first column of the next row, scrolling the viewport
  at its bottom. A `SET_VIEWPORT` that changes the rectangle, or a `RESET_VIEWPORT` from a
  smaller one, cancels an active editor and erases its echo; a no-op keeps it.
- **Grid resize.** `SET_GRID` adjusts the viewport as §6.12 states: a full-grid viewport follows
  the new grid, otherwise the viewport becomes the intersection of its rectangle with the new
  grid, or the full new grid when that intersection is empty.
- **Unaffected.** `INFO`, `SET_COLOR`/`GET_COLOR`, `GET_VIEWPORT` and `GET_CLICK` are
  unaffected: colours are shared device state, and `GET_CLICK` still reports absolute screen
  cells without clipping or offsetting them by the viewport. `GET_KEY`, the input queues, the
  input-close rule and the line editor's keys are unchanged. The viewport is not a second grid:
  `INFO` always reports the full grid, not the viewport.
- **Range colour.** `CHANGE_COLOR_BG` and `CHANGE_COLOR_FG` (§6.21) are independent of the
  viewport: they name an absolute grid rectangle, which only the full grid clips; the active
  viewport neither offsets nor limits them.

The viewport is shared state of the one `TextDisplay` a host exposes: one display has one
viewport. On kr232 the terminal page (page 8) and the `SYS 5` display commands are two front
ends over the same `TextDisplay` (§7), so a viewport set through `SET_VIEWPORT` also limits
terminal-page output; the terminal's clear clears only the active viewport and homes the cursor
to its top-left cell, and the terminal cursor follows the viewport-clamped position. A
committed mode change installs a new grid and so restores the full-grid viewport.

### 6.21 `CHANGE_COLOR_BG` / `CHANGE_COLOR_FG`

Recolours a rectangle of existing cells. The five-word block is
`row, col, rows, cols, colour`: the rectangle is the absolute grid rectangle starting at
screen cell `(row, col)` and spanning `rows` rows and `cols` columns. The active viewport is
ignored entirely: these coordinates are absolute 0-based screen cells and are never offset
by or clipped to the viewport. `row`, `col`, `rows` and `cols` are 16-bit quantities in every
binding: a canonical value above `0xFFFF` is `-1`, and the 32-bit colour is stored verbatim
(the high byte is not interpreted, §6.3). `CHANGE_COLOR_BG` changes only each cell's
background; `CHANGE_COLOR_FG` changes only its foreground. Every cell in the clipped
rectangle changes, blank cells included, while each cell keeps its cell code and its other
colour.

The requested rectangle is clipped only to the full grid: rows `row .. row + rows - 1` and
columns `col .. col + cols - 1` are intersected with the grid; parts outside the grid are
ignored and the call still answers `0`. A rectangle wholly outside the grid, or one whose
`rows` or `cols` is 0, is a success no-op. No other cell changes. These commands do not move
the cursor, cancel or change an active line editor, clear any cell, or touch the key or click
queues. They leave the viewport, the grid, the current colours and the completed-line state
unchanged. The host primitives behind them take the same absolute grid rectangle and clip to
the grid; `DisplayService` validates the four 16-bit fields and passes the rectangle straight
through (§7).

## 7. Host library: `krcm::display`

KRCompiler exports the host side as `krc-display` (`krcm::display`), a standard-library-only
static library installed like `krc::debug`:

```cmake
find_package(krc-display CONFIG REQUIRED)
target_link_libraries(my_target PRIVATE krcm::display)
```

```cpp
#include <krcm/display/display_service.h>
#include <krcm/display/surface.h>
#include <krcm/display/text_display.h>
```

| Header | Contents |
|---|---|
| `krcm/display/display_abi.h` | command numbers, statuses, key/button codes, `Viewport`, `Cell`, `Click`, `Info`, defaults |
| `krcm/display/text_display.h` | `TextDisplay`: cells, colours, cursor, viewport (`viewport()`, `viewport_full()`, `set_viewport()`, `reset_viewport()`, `clear_viewport()`), line editor, key/click queues, polled results, `close_input()`, `resize`/`set_grid`, `set_grid_fixed` (the fixed-policy hook behind `DISPLAY_GRID_FIXED`), `clear_cells`/`clear_to_eol`, `change_color_bg`/`change_color_fg` |
| `krcm/display/display_service.h` | `DisplayMemory` (the VM's memory view) and `DisplayService::execute`, which implements the whole command set |
| `krcm/display/surface.h` | `Surface`: XRGB8888 back/front buffers, mode validation, clipping, flip, frame hash, text overlay composition through a consumer-supplied `GlyphSource` |

A VM front end translates its guest hypercall into a canonical block, calls
`DisplayService::execute` with a `DisplayMemory` over its guest address space, and marshals the
result and output words back. That keeps every command's semantics in one place; the VM owns
only the block layout and the memory-map validation. A front end whose window fixes the grid
enables the refusal with `TextDisplay::set_grid_fixed(true)`; `SET_GRID` then answers
`DISPLAY_GRID_FIXED` for a different geometry, while a lock-only request still applies.

The active viewport is one `krcm::display::Viewport{row, col, rows, cols}` owned by the
`TextDisplay`, in absolute 0-based screen cells; its default is the full grid.
`TextDisplay::viewport()` returns it, `viewport_full()` reports whether it covers the whole
grid, `set_viewport()` validates and applies a rectangle (false and nothing changed when it is
invalid; an identical rectangle is a no-op; a changed one cancels an active line editor and
keeps the cursor on its viewport-relative cell, clamping it to the new extents),
`reset_viewport()` restores the full grid, and `clear_viewport()` fills only the viewport,
cancels an active line editor and homes the cursor to the viewport's top-left.
`TextDisplay::clear()` remains the host's full-screen clear and does not change the active
viewport; the `CLEAR` command calls `clear_viewport()`, and `TextDisplay::reset()` restores the
full-grid viewport. `TextDisplay`'s own `set_cursor`/`cursor_row`/`cursor_col` remain absolute
host screen coordinates; `DisplayService` translates the guest-relative `CURSOR`/`GET_CURSOR`
words. `reset_viewport()` and `resize()`/`set_grid()` likewise preserve the relative cursor. In
`display_abi.h` the commands are `Command::SetViewport` (15), `Command::GetViewport` (16) and
`Command::ResetViewport` (17), and `kAbiVersion` is 6 (`INFO` reports it). A front
end that shares one `TextDisplay` between the command surface and a device page shares the
viewport too: on kr232 the terminal page (page 8) is such a front end, so terminal output wraps
and scrolls inside the viewport, the page's clear clears the active viewport and homes the
cursor to its top-left cell, and its cursor reads the viewport-clamped position (§6.20).

`TextDisplay::change_color_bg(row, col, rows, cols, color)` and
`TextDisplay::change_color_fg(...)` are the absolute-coordinate host primitives behind
`CHANGE_COLOR_BG`/`CHANGE_COLOR_FG`: they recolour every cell of the rectangle clipped to the
full grid (blank cells included) and change no code, other colour, cursor, editor, viewport
or queue state. They do not consult the active viewport. `DisplayService` validates the four
16-bit block fields and passes the absolute rectangle straight through (§6.21). In
`display_abi.h` the commands are `Command::ChangeColorBg` (18) and
`Command::ChangeColorFg` (19).

### 7.1 `Surface`

The framebuffer core is used by the shared presenter's text pipeline and by its own API
tests; no VM adopts it as its guest framebuffer yet, and the 16-bit machines stay text-only.
It owns two XRGB8888 buffers, validates a mode before allocating,
clips every drawing call, commits with `flip()`, hashes the committed frame deterministically
(independently of host endianness), and composes a `TextDisplay` through a `GlyphSource`.
The package carries no font: a consumer supplies one. The shared host presenter
(`krcm::presenter`, ADR 0074) is that consumer for the VMs and owns the font asset, its
licence and its provenance; the no-font rule here still holds for `krcm::display` itself.

### 7.2 Cross-VM parity matrix

One behavioural table — [`tests/unit/display_parity_matrix.h`](../tests/unit/display_parity_matrix.h)
— defines the family behaviour a guest binding must deliver, as a list of named cases over a
`display_parity::Binding`: line editor (arming, echo, editing keys, prefill, capacity, Escape),
end of input (`-4`, the draft and completed-line rules, queued keys, validation),
keys (ordering, code identity and the out-of-range drop), clicks (row/column/buttons, ordering, out-of-grid
pass-through), the grid (`INFO`, `SET_GRID` resize and lock, cursor clamping, editor
cancellation, `DISPLAY_GRID_FIXED`, host resize visibility) and — since ABI version 4 — the
  viewport (defaults, `SET_VIEWPORT` round trip and invalid/no-op/changed cases, relative
  `CURSOR`/`GET_CURSOR` and relative-position preservation, viewport-local `CLEAR`, output wrap and scroll, control offsets,
erases, line-editor width and bottom scroll, the unaffected key/click paths, grid-resize
follow and intersection, `RESET_VIEWPORT`, and a block carrying fields above one byte) and —
since ABI version 5 — range colour (`CHANGE_COLOR_BG`/`CHANGE_COLOR_FG`: background and
foreground change only, code and the other colour preserved, blank cells recoloured,
absolute grid coordinates that ignore an active viewport, clipping to the full grid,
zero/outside no-ops, cursor/editor/queue preservation, 16-bit fields above a byte, the
colour split, and above-`0xFFFF` rejection on the wide bindings). The viewport and
range-colour cases marshal their blocks in the binding's
own word width (zero-extended 16-bit words on kr216, 32-bit words on the 32-bit bindings),
so both guest layouts are exercised end to end; kr216's 12-byte range-colour block splits the
32-bit colour into low and high words. Each case asserts the shared `TextDisplay` state and
the binding's statuses, so it is the whole guest-visible contract, not one VM's reading of it.

The same table runs on four bindings. `krcm/tests/unit/test_display_parity.cpp` runs it on the
reference service binding (canonical 32-bit block over a flat guest memory) as the row
`krcm_display_parity`; `kr32` runs it over SYS 60 (`kr32_display_parity`), `kr216` over its
16-bit SYS 5 marshalling (`kr216_display`) and `kr232` over SYS 5 (`kr232_unit`). A change to a
family rule is one edit to the table, and a VM whose front end drifts fails at the case that
names the rule rather than in its own private copy of the test.

Host policy hooks the ABI leaves to the front end are exercised on the shared device: the
matrix turns `TextDisplay::set_grid_fixed` on to check `DISPLAY_GRID_FIXED`, and calls
`TextDisplay::resize` directly to stand in for a platform-window resize. What a presenter does
with the lock and the window is outside this ABI and is tested with the presenter.

## 8. Guest library

```c
#include <krc/display.h>

struct display_grid { uint16_t rows; uint16_t cols; };
struct display_cursor_info { uint16_t row; uint16_t col; uint16_t visible; };
struct display_viewport { uint16_t row; uint16_t col; uint16_t rows; uint16_t cols; };

int display_clear(void);
int display_rows(void);
int display_cols(void);
int display_get_grid(struct display_grid *grid);
int display_set_grid(uint16_t rows, uint16_t cols, int locked);
int display_set_viewport(uint16_t row, uint16_t col, uint16_t rows, uint16_t cols);
int display_get_viewport(struct display_viewport *viewport);
int display_reset_viewport(void);
int display_set_color(uint32_t foreground, uint32_t background);
int display_get_color(uint32_t *foreground, uint32_t *background);
int display_change_color_bg(const struct display_viewport *range, uint32_t color);
int display_change_color_fg(const struct display_viewport *range, uint32_t color);
int display_putc(int code);
int display_puts(const char *text);
int display_cursor(const struct display_cursor_info *cursor);
int display_get_cursor(struct display_cursor_info *cursor);
int display_clear_cells(int count);
int display_clear_to_eol(void);
int display_read_line(char *buffer, int capacity, const char *prefill);
int display_get_key(void);
int display_get_click(int *row, int *col, int *buttons);
```

**§8.1 index.** Each declaration above links to its entry:

- [`display_grid`](#display_grid), [`display_cursor_info`](#display_cursor_info)
- [`display_viewport`](#display_viewport), [`display_clear`](#display_clear)
- [`display_rows`](#display_rows), [`display_cols`](#display_cols)
- [`display_get_grid`](#display_get_grid), [`display_set_grid`](#display_set_grid)
- [`display_set_viewport`](#display_set_viewport), [`display_get_viewport`](#display_get_viewport)
- [`display_reset_viewport`](#display_reset_viewport), [`display_set_color`](#display_set_color)
- [`display_get_color`](#display_get_color), [`display_change_color_bg`](#display_change_color_bg),
  [`display_change_color_fg`](#display_change_color_fg), [`display_putc`](#display_putc)
- [`display_puts`](#display_puts), [`display_cursor`](#display_cursor)
- [`display_get_cursor`](#display_get_cursor), [`display_clear_cells`](#display_clear_cells)
- [`display_clear_to_eol`](#display_clear_to_eol), [`display_read_line`](#display_read_line)
- [`display_get_key`](#display_get_key), [`display_get_click`](#display_get_click)

Every declaration is specified individually in [§8.1](#81-programmer-reference): purpose,
parameters, return values, and the statuses and edge cases that apply.

**Colour names.** The header also defines convenience macros for common XRGB8888 colours:
`DISPLAY_COLOR_BLACK` (`0xFF000000`), `DISPLAY_COLOR_WHITE` (`0xFFFFFFFF`),
`DISPLAY_COLOR_RED` (`0xFFFF0000`), `DISPLAY_COLOR_GREEN` (`0xFF00FF00`),
`DISPLAY_COLOR_BLUE` (`0xFF0000FF`), `DISPLAY_COLOR_YELLOW` (`0xFFFFFF00`),
`DISPLAY_COLOR_CYAN` (`0xFF00FFFF`), `DISPLAY_COLOR_MAGENTA` (`0xFFFF00FF`),
`DISPLAY_COLOR_GREY` (`0xFF808080`) with `DISPLAY_COLOR_GRAY` as an alias,
`DISPLAY_COLOR_LIGHT_GREY` (`0xFFC0C0C0`), `DISPLAY_COLOR_DARK_GREY` (`0xFF404040`),
`DISPLAY_COLOR_ORANGE` (`0xFFFFA500`) and `DISPLAY_COLOR_PURPLE` (`0xFF800080`). They are
convenience names only: any 32-bit value is a valid colour, and the `0xFF` high byte is
stored and returned verbatim but is not interpreted (no alpha), like every other colour.

The header lives in the common sysroot (`krc/sysroot/include/krc/display.h`) and is staged and
installed with the rest of the sysroot. The wrappers are per VM: `kr216`'s live in
`krc/targets/kr216/runtime/display.c` and call the `__krc_display` trampoline in
`krc/targets/kr216/runtime/syscalls.s`; `kr232`'s live in `krc/targets/kr232/runtime/display.c`
over `display_call.s`; `kr32`'s live in `krc/targets/kr32/runtime/display.c` over the SYS 60
trampoline in `display_call.s`, and the staged `kr32/lib` carries `display.kro` beside
`libkrcrt.kro` so a guest links `display_*` with the runtime. A VM with a display adds
its own wrapper file with the same names and statuses.

### 8.1 Programmer reference

This is the per-function reference for the declarations in §8. The normative command semantics
remain in §3–§6; each entry maps one wrapper onto its command and records the C-level contract a
caller needs: units, pointer and NULL rules, capacities, return values, and the statuses that
call can produce. Nothing here changes the ABI.

**Common conventions.**

- **Return value.** Every function returns `int`. `DISPLAY_OK` (0) is success and a negative
  value is one of the statuses in §4. `display_rows`, `display_cols`, `display_get_key` and
  `display_read_line` return a non-negative *result* instead (a count, a key code or a length);
  a non-negative value is never an error.
- **Units and coordinates.** Cell coordinates are 0-based: row 0 is the top row and column 0
  the leftmost column, so `(row, col)` is inside the grid exactly while
  `row < display_rows()` and `col < display_cols()`. Geometry values are counts, not maximum
  indices: a grid with `cols` columns has column indices `0` through `cols - 1`. Block and
  struct fields are `uint16_t`, and §5.2 gives the 16-bit marshalling of each field. The
  viewport is an absolute rectangle of that grid (§6.17). Viewport fields, range-colour
  rectangles and clicks are absolute screen cells. Cursor coordinates (`CURSOR`/
  `GET_CURSOR`, `display_cursor_info`) are 0-based offsets from the viewport's top-left:
  screen cell `(viewport.row + row, viewport.col + col)`. Range colour is absolute:
  `range->row` and `range->col` are absolute grid cells and the active viewport is ignored
  (§6.21). A cell is inside the active viewport while
  `viewport.row <= row < viewport.row + viewport.rows` and
  `viewport.col <= col < viewport.col + viewport.cols`.
- **Cells and strings.** A cell is a 16-bit code; code 0 is blank. Guest strings are 8-bit
  ASCII today (§6.5) and are NUL-terminated at the C boundary; each byte before the NUL
  becomes one cell code. No command returns a cell, because the guest has no screen memory.
- **Pointers.** A required input or output pointer that is `NULL` is `DISPLAY_BAD_ARGUMENT`,
  and the wrapper answers it before the hypercall, so nothing is read or written. The
  required-pointer calls are `display_get_grid`, `display_get_viewport`, `display_cursor`,
  `display_get_cursor`, `display_puts` (its `text`) and `display_read_line` (its `buffer`). A
  pointer the ABI marks
  optional — either output of `display_get_color`, and any of `display_get_click`'s three —
  may be `NULL`; the call still runs its command and answers its normal status, but that
  output is not written.
- **Colours.** XRGB8888, 32 bits. The high byte is stored and returned verbatim and is never
  interpreted, so there is no alpha blending (§6.3). The defaults are white `0xFFFFFFFF` on
  black `0xFF000000`. The `DISPLAY_COLOR_*` macros are convenience names only (§8).
- **Input is polled.** No call blocks waiting for a key, a click or a line. `-2`
  (`DISPLAY_NOT_READY`) means "nothing yet, call again"; `-4` (`DISPLAY_END_OF_INPUT`) means
  "nothing will ever arrive again" (§6.11).
- **Which statuses apply.** `-2` and `-4` apply only to `display_read_line` and
  `display_get_key`; `-5` applies only to `display_set_grid`. Every other call in a complete
  version-5 binding succeeds or returns the `-1` argument failure named in its entry. `-3`
  (`DISPLAY_UNKNOWN_COMMAND`) means the binding does not know the command; a version-3 host
  answers it for the viewport commands, a version-4 host for the range-colour commands, and a
  VM without the display family instead traps or answers a host-defined failure, which a
  guest treats as "no display" (§2 rule 3, §9).

The three data structures come first: `display_grid`, `display_cursor_info` and
`display_viewport`; the functions follow in the order of §8.

#### **`display_grid`**

```c
struct display_grid {
    uint16_t rows;
    uint16_t cols;
};
```

**Purpose.** A grid geometry sample: the current row and column counts. `display_get_grid`
fills both in one `INFO` exchange so they are consistent.

**Fields.**

| Field | Type | Direction | Meaning | Valid range |
|---|---|---|---|---|
| `rows` | `uint16_t` | out | Number of rows in the grid. | `1` to the host limit (§6.12); one 16-bit field (§5.2). |
| `cols` | `uint16_t` | out | Number of columns in the grid. | `1` to the host limit (§6.12); one 16-bit field (§5.2). |

The top-left cell is `(0, 0)` and the bottom-right cell is `(rows - 1, cols - 1)`. The
reference geometry is 80 columns by 30 rows (`INFO`, §3).

**Rules and edge cases.** `display_get_grid` writes both fields only when it returns
`DISPLAY_OK`; on a negative status the struct is untouched. The host owns the grid, so sample it
again after a successful `display_set_grid` or when the front end may have resized the window
(§6.12). `display_get_grid` reports the full grid, never the active viewport; read the viewport
with `display_get_viewport`.

#### **`display_cursor_info`**

```c
struct display_cursor_info {
    uint16_t row;
    uint16_t col;
    uint16_t visible;
};
```

**Purpose.** A cursor position plus visibility: the input of `display_cursor` and the output of
`display_get_cursor`.

**Fields.**

| Field | Type | Direction | Meaning | Valid range |
|---|---|---|---|---|
| `row` | `uint16_t` | in for `display_cursor`, out for `display_get_cursor` | 0-based cursor row relative to the active viewport's top-left. | In: `0` to `viewport.rows - 1`; out: inside the active viewport. |
| `col` | `uint16_t` | in for `display_cursor`, out for `display_get_cursor` | 0-based cursor column relative to the active viewport's top-left. | In: `0` to `viewport.cols - 1`; out: inside the active viewport. |
| `visible` | `uint16_t` | in for `display_cursor`, out for `display_get_cursor` | Visibility: 0 hidden, 1 visible. | 0 or 1. |

**Rules and edge cases.** The command block calls the column `column`; the C struct names it
`col`; they are the same field (§3). `row` and `col` are viewport-relative surface cells, never
absolute screen cells; the setter and the getter both use the active viewport (§6.6, §6.15).
Position and visibility travel together: there is no separate visibility call. `display_cursor` maps an input `visible` other than 0 or 1 to 1, so
through the C API any non-zero value means visible; the raw command rejects a visibility
outside 0/1 with `-1` (§6.6). On output, `visible` is the stored device flag, not a claim that
the cursor lies inside the front end's visible window (§6.15).

#### **`display_viewport`**

```c
struct display_viewport {
    uint16_t row;
    uint16_t col;
    uint16_t rows;
    uint16_t cols;
};
```

**Purpose.** An absolute screen rectangle: the input of `display_set_viewport` and the output
of `display_get_viewport`.

**Fields.**

| Field | Type | Direction | Meaning | Valid range |
|---|---|---|---|---|
| `row` | `uint16_t` | in for `display_set_viewport`, out for `display_get_viewport` | 0-based absolute screen row of the rectangle's top edge. | `0` to `display_rows() - 1`; `row + rows <= display_rows()`. |
| `col` | `uint16_t` | in for `display_set_viewport`, out for `display_get_viewport` | 0-based absolute screen column of the rectangle's left edge. | `0` to `display_cols() - 1`; `col + cols <= display_cols()`. |
| `rows` | `uint16_t` | in for `display_set_viewport`, out for `display_get_viewport` | Height of the rectangle in rows. | `1` to `display_rows() - row`. |
| `cols` | `uint16_t` | in for `display_set_viewport`, out for `display_get_viewport` | Width of the rectangle in columns. | `1` to `display_cols() - col`. |

**Rules and edge cases.** The rectangle covers the cells `row .. row + rows - 1` by
`col .. col + cols - 1` in absolute 0-based screen cells; it is never relative to another
origin. `display_set_viewport` accepts it only when `rows` and `cols` are non-zero and the whole
rectangle lies inside the current grid; otherwise it answers `-1` and nothing changes. The
default viewport is the full grid, `(0, 0, display_rows(), display_cols())`. The fields are
16-bit quantities in every binding (§5.2). Read the grid with `display_get_grid`; a viewport may
be smaller than it. Read the active viewport with `display_get_viewport`.

#### **`display_clear`**

```c
int display_clear(void);
```

**Purpose.** Fills every cell of the active viewport with the current colours and cell code 0
(blank), the visible effect of `CLEAR` (§6.2).

**Parameters.** None (`void`).

**Return value.** `DISPLAY_OK` on success; there is no result value. The call carries no block,
so `-1` has no argument to reject; `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** Only cells inside the active viewport change; cells outside it keep
their contents and colours (§6.2). The cursor, the line editor, the key queue and the click
queue are unchanged. The colours used are those current at the call, not the device defaults
(§6.2). A closed input source does not affect the result (§4).

#### **`display_rows`**

```c
int display_rows(void);
```

**Purpose.** Returns the current row count from one `INFO` sample.

**Parameters.** None (`void`).

**Return value.** The row count on success, a positive `int` (the reference is 30). A negative
value is a status instead: a VM without the display family traps or answers a host-defined
failure, and a guest uses `display_rows() < 0` as its "no display" probe (§9). `-2`, `-4` and
`-5` do not apply.

**Rules and edge cases.** Valid row coordinates are `0` through `display_rows() - 1`. The result
is a sample only: the host owns the grid and can resize it later (§6.12). `display_rows` reports
the grid height, not the active viewport's; read the viewport with `display_get_viewport`. Use
`display_get_grid` when the row and column counts must be consistent.

#### **`display_cols`**

```c
int display_cols(void);
```

**Purpose.** Returns the current column count from one `INFO` sample.

**Parameters.** None (`void`).

**Return value.** The column count on success, a positive `int` (the reference is 80). A
negative value is a status instead: a VM without the display family traps or answers a
host-defined failure, and a guest uses `display_cols() < 0` as its "no display" probe (§9).
`-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** Valid column coordinates are `0` through `display_cols() - 1`. The
result is a sample only: the host owns the grid and can resize it later (§6.12). `display_cols`
reports the grid width, not the active viewport's; read the viewport with
`display_get_viewport`. Use `display_get_grid` when the row and column counts must be
consistent.

#### **`display_get_grid`**

```c
int display_get_grid(struct display_grid *grid);
```

**Purpose.** Copies the current geometry into `*grid` from one `INFO` exchange.

**Parameters.**

- `grid` — `struct display_grid *`, out. Must point to writable storage; `NULL` is
  `DISPLAY_BAD_ARGUMENT` (`-1`). Both fields are written on success.

**Return value.** `DISPLAY_OK` with `grid->rows` and `grid->cols` written; `-1` when `grid` is
`NULL`; another negative status when the `INFO` exchange fails (a VM without the display
family). `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** The struct is untouched on a negative return. Both counts describe a
non-empty grid, never the smaller active viewport; read the viewport with
`display_get_viewport`. Sample the geometry before using cell coordinates, and again after a
successful `display_set_grid`.

#### **`display_set_grid`**

```c
int display_set_grid(uint16_t rows, uint16_t cols, int locked);
```

**Purpose.** Requests a grid geometry and a lock, the `SET_GRID` command (§6.12). The host
applies the request only if it can satisfy it.

**Parameters.**

- `rows` — `uint16_t`, in. Row count to request. Must be non-zero and fit the host limit; `0`
  is `-1`.
- `cols` — `uint16_t`, in. Column count to request. Same bounds as `rows`.
- `locked` — `int`, in. `0` requests an unlocked grid and any non-zero value requests the lock;
  the wrapper marshals non-zero as `1`. The lock is advisory to the host's window policy, and a
  guest can always unlock by passing `0` (§6.12).

**Return value.** `DISPLAY_OK` when the host applied the request. `-1` when a count is zero or
above the host limit, or when the host cannot satisfy an otherwise valid geometry; the display
is then unchanged. `-5` (`DISPLAY_GRID_FIXED`) when a fixed window policy refuses a different
geometry; the display is then unchanged, while a request that only changes the lock is still
applied. No in-tree VM fixes its grid, so `-5` appears only on a host that enables the policy
(§6.12). `-2` and `-4` do not apply.

**Rules and edge cases.** Read the resulting geometry back with `display_get_grid`; the host
owns the grid. Resizing preserves the overlapping top-left cells, blanks newly exposed cells
with the current colours, brings the cursor inside the new grid, and cancels an active line
editor (§6.12). The viewport follows the resize: one that covered the full grid becomes the
full new grid; otherwise it becomes the intersection of its rectangle with the new grid, or
the full new grid when that intersection is empty. Read the result with
`display_get_viewport`; the cursor is clamped into the resulting viewport. The lock does not
prevent a later `display_set_grid`; only the host's window policy acts on it.

Example:

```c
if (display_set_grid(40, 100, 1) == DISPLAY_GRID_FIXED) {
    /* the front end has a fixed window: keep the current geometry */
}
```

#### **`display_set_viewport`**

```c
int display_set_viewport(uint16_t row, uint16_t col, uint16_t rows, uint16_t cols);
```

**Purpose.** Sets the active viewport to an absolute screen rectangle, the `SET_VIEWPORT`
command (§6.17).

**Parameters.**

- `row` — `uint16_t`, in. 0-based absolute screen row of the rectangle's top edge. Must be
  inside the grid and satisfy `row + rows <= display_rows()`; otherwise `-1`.
- `col` — `uint16_t`, in. 0-based absolute screen column of the left edge. Must be inside the
  grid and satisfy `col + cols <= display_cols()`; otherwise `-1`.
- `rows` — `uint16_t`, in. Height of the rectangle. Must be non-zero and at most
  `display_rows() - row`; `0` or an overhang is `-1`.
- `cols` — `uint16_t`, in. Width of the rectangle. Must be non-zero and at most
  `display_cols() - col`; `0` or an overhang is `-1`.

**Return value.** `DISPLAY_OK` when the active viewport is the requested rectangle, including
the no-op case where it already was. `-1` (`DISPLAY_BAD_ARGUMENT`) for a zero extent or a
rectangle that is not wholly inside the current grid; the viewport, cursor, editor and cells
are then unchanged. `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** Re-applying the rectangle that is already active is a no-op: an
active line editor survives and the cursor does not move. Changing to a different valid
rectangle cancels an active line editor and clamps the cursor into the new rectangle (§6.17).
Apart from erasing the echo of a cancelled line editor, no cell is cleared or recoloured; cells
inside and outside the viewport keep their contents and colours. The grid geometry and the
colours are unchanged. Coordinates are absolute screen cells, never viewport-relative; read
the rectangle back with `display_get_viewport`.

Example:

```c
/* A 10-row, 40-column rectangle at absolute screen cell (10, 5), on the default 80x30 grid. */
if (display_set_viewport(10, 5, 10, 40) == DISPLAY_OK) {
    display_clear();   /* clears only the 10x40 rectangle */
}
```

#### **`display_get_viewport`**

```c
int display_get_viewport(struct display_viewport *viewport);
```

**Purpose.** Reads the active viewport, the `GET_VIEWPORT` command (§6.18).

**Parameters.**

- `viewport` — `struct display_viewport *`, out. Must point to writable storage; `NULL` is
  `DISPLAY_BAD_ARGUMENT` (`-1`). All four fields are written on success.

**Return value.** `DISPLAY_OK` with `viewport->row`, `col`, `rows` and `cols` written; `-1` when
`viewport` is `NULL`; another negative status when the `GET_VIEWPORT` exchange fails (a VM
without the display family). `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** The struct is untouched on a negative return. The returned rectangle
is always non-empty and wholly inside the current grid; the default is the full grid. It is
absolute and unaffected by the viewport's own clipping: a guest can always read the viewport
back. Sample it after `display_set_grid` because the grid resize adjusts the viewport (§6.12).

#### **`display_reset_viewport`**

```c
int display_reset_viewport(void);
```

**Purpose.** Restores the full-grid viewport, the `RESET_VIEWPORT` command (§6.19).

**Parameters.** None (`void`).

**Return value.** `DISPLAY_OK`. The call carries no argument, so `-1` does not apply; `-2`, `-4`
and `-5` do not apply.

**Rules and edge cases.** The viewport becomes `(0, 0, display_rows(), display_cols())`. It
clears or recolours no cell itself; cancelling an active line editor erases that editor's echo.
A viewport that already covers the full grid is a no-op and an active line editor survives;
otherwise an active line editor is cancelled and the cursor is clamped into the full grid,
which leaves its position unchanged. It is not the device reset: the grid, colours, input
queues and any completed line are unchanged (§6.19).

#### **`display_set_color`**

```c
int display_set_color(uint32_t foreground, uint32_t background);
```

**Purpose.** Sets the foreground and background used by later text, `CLEAR`, scrolling and the
line editor's echo (§6.3).

**Parameters.**

- `foreground` — `uint32_t`, in. XRGB8888 colour in `0x00000000`–`0xFFFFFFFF`, stored verbatim.
  The high byte is not interpreted, and no colour value is rejected.
- `background` — `uint32_t`, in. Same rules.

**Return value.** `DISPLAY_OK`; there is no result value. No argument can be invalid, so `-1`
does not apply here; `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** The colours affect cells written afterwards, later `CLEAR` calls,
scrolling and the line editor's echo; existing cells keep the colours they were written with
until they are overwritten (§6.3). Colours are shared device state: the viewport does not
change them or restrict where they apply. `display_clear` does not restore the device defaults.

#### **`display_get_color`**

```c
int display_get_color(uint32_t *foreground, uint32_t *background);
```

**Purpose.** Returns the current text colours, the `GET_COLOR` command (§6.3).

**Parameters.**

- `foreground` — `uint32_t *`, out. Receives the current foreground. May be `NULL`, in which
  case that output is not written and the call still succeeds.
- `background` — `uint32_t *`, out. Receives the current background; `NULL` behaves as for
  `foreground`.

**Return value.** `DISPLAY_OK` with each non-`NULL` output written; another negative status
when the `GET_COLOR` exchange fails (a VM without the display family). A `NULL` output pointer
is not an error; `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** The values are the last ones set by `display_set_color`, with the
high byte verbatim, or the device defaults (`0xFFFFFFFF` foreground, `0xFF000000` background)
if the guest has not set any.

#### **`display_change_color_bg`**

```c
int display_change_color_bg(const struct display_viewport *range, uint32_t color);
```

**Purpose.** Sets the background of every cell in the absolute grid rectangle `range`, the
`CHANGE_COLOR_BG` command (§6.21).

**Parameters.**

- `range` — `const struct display_viewport *`, in. The absolute grid rectangle
  `range->row`, `range->col`, `range->rows`, `range->cols`: 0-based screen cells and extents.
  `NULL` is `DISPLAY_BAD_ARGUMENT`. The active viewport is ignored; only the full grid clips
  the rectangle, and `range->rows` or `range->cols` equal to `0` is a success no-op.
- `color` — `uint32_t`, in. XRGB8888 background, stored verbatim; the high byte is not
  interpreted and no value is rejected.

**Return value.** `DISPLAY_OK` after the clipped rectangle's backgrounds are set, including
when the rectangle lies wholly outside the grid or has zero rows or columns. `-1`
(`DISPLAY_BAD_ARGUMENT`) for a `NULL` `range`, a malformed block, or a raw canonical `row`,
`col`, `rows` or `cols` above `0xFFFF` (the `uint16_t` fields cannot express that); nothing
changes. Another negative status when the exchange fails (a VM without the display family).
`-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** All four coordinates are 16-bit quantities in every binding (§5.2),
and only background changes: each covered cell keeps its cell code and foreground. Blank
cells are recoloured too. The active viewport does not affect the rectangle: cells are
clipped only by the full grid, and a cell inside the viewport but outside the absolute
rectangle is untouched. The command does not move the cursor, cancel or alter a line editor,
clear cells, or touch the key and click queues, the viewport, the grid or the current colours
(§6.21). The host primitive `TextDisplay::change_color_bg` takes the same absolute rectangle
and clips to the grid; `DisplayService` validates the fields and passes it straight through.

#### **`display_change_color_fg`**

```c
int display_change_color_fg(const struct display_viewport *range, uint32_t color);
```

**Purpose.** Sets the foreground of every cell in the absolute grid rectangle `range`, the
`CHANGE_COLOR_FG` command (§6.21).

**Parameters.** `range` is the same absolute grid rectangle as `display_change_color_bg`, with
the same `NULL`, clipping and zero-extent rules; `color` is the XRGB8888 foreground stored
verbatim.

**Return value.** `DISPLAY_OK` on success, including outside-grid and zero-extent no-ops;
`-1` for a `NULL` `range`, a malformed block, or raw `row`/`col`/`rows`/`cols` above `0xFFFF`;
another negative status when the exchange fails. `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** Only foreground changes: each covered cell keeps its code and
background, blank cells included. The cursor, line editor, cells outside the clipped
full-grid rectangle, viewport, grid, current colours and input queues are unchanged; the
active viewport does not offset or limit the range (§6.21).

#### **`display_putc`**

```c
int display_putc(int code);
```

**Purpose.** Stores one cell at the cursor and advances it inside the active viewport, the
`PUT_CHAR` command (§6.4).

**Parameters.**

- `code` — `int`, in. Cell code in `0x0000`–`0xFFFF` (§5.2). `0x08` Backspace, `0x09` Tab,
  `0x0A` Line feed and `0x0D` Carriage return are controls and are not stored; every other
  value in the range is stored as one 16-bit cell. A value below 0 or above `0xFFFF` is
  rejected by every binding; the 16-bit wrapper checks it before marshalling rather than
  truncating it to a word (§5.2).

**Return value.** `DISPLAY_OK` after the cell is stored or the control applied. `-1` when the
code is outside `0x0000`–`0xFFFF`, on every VM; the cursor and the cells are unchanged. `-2`,
`-4` and `-5` do not apply.

**Rules and edge cases.** The controls move the cursor rather than store a cell, all inside the
active viewport: Backspace moves left one column and never past the viewport's left edge, Tab
moves to the next multiple of 8 columns counted from the viewport's left edge and wraps to its
first column of the next row if it would pass its last column, Line feed moves to the viewport's
first column of the next row and scrolls the viewport at its bottom, and Carriage return moves to
the viewport's first column of the current row (§6.4). Other codes advance the cursor, wrapping
at the viewport's last column and scrolling the viewport at its last row; the cell keeps the
current colours, and cells outside the viewport never change. `display_putc` is not affected by
an active line editor.

#### **`display_puts`**

```c
int display_puts(const char *text);
```

**Purpose.** Writes a NUL-terminated string one cell at a time, the `PUT_STRING` command
(§6.5).

**Parameters.**

- `text` — `const char *`, in. A NUL-terminated byte string in guest data memory. `NULL` is
  `-1`. Every byte before the NUL becomes one cell code; the bytes are 8-bit ASCII today, and
  the NUL itself is not written. An empty string is valid and writes nothing. The whole byte
  range must be addressable in guest data memory (§5.1); a range the VM cannot address is
  `-1`.

**Return value.** `DISPLAY_OK` after every byte is written. `-1` for `NULL` or an
unaddressable range; `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** The wrapper measures the string before the call, and the host
validates the whole range before touching memory, so a rejected range has no partial effect
(§5.1). Each byte follows `display_putc`'s rules, so an embedded `0x08`, `0x09`, `0x0A` or
`0x0D` acts as the matching control rather than being stored (§6.5, §6.4). Wrapping, scrolling
and the controls are `PUT_CHAR`'s viewport-local rules. A 16-bit VM's byte count is one 16-bit
word (§5.2), so the measured length must fit it.

Example:

```c
display_puts("hello\n");
```

#### **`display_cursor`**

```c
int display_cursor(const struct display_cursor_info *cursor);
```

**Purpose.** Moves the cursor and sets its visibility from one struct, the `CURSOR` command
(§6.6).

**Parameters.**

- `cursor` — `const struct display_cursor_info *`, in. Must point to readable guest data;
  `NULL` is `-1`. `row` and `col` must be absolute screen cells inside the active viewport
  (`viewport.row` to `viewport.row + viewport.rows - 1`, and likewise for columns), and
  `visible` must be 0 or 1 (§6.6, §8).

**Return value.** `DISPLAY_OK` when the cursor moved. `-1` for `NULL`, a position outside the
active viewport, or an invalid visibility, and the cursor is unchanged. `-2`, `-4` and `-5` do
not apply.

**Rules and edge cases.** An out-of-viewport position is rejected, not clamped (§6.6).
Coordinates are absolute screen cells; the viewport is not an origin offset. The wrapper maps
an input `visible` other than 0 or 1 to 1 before the call, so through the C API any non-zero
value shows the cursor, and the raw command's `-1` for a visibility outside 0/1 cannot be
produced through this function. Read the result back with `display_get_cursor`.

#### **`display_get_cursor`**

```c
int display_get_cursor(struct display_cursor_info *cursor);
```

**Purpose.** Reads the cursor position and visibility, the `GET_CURSOR` command (§6.15).

**Parameters.**

- `cursor` — `struct display_cursor_info *`, out. Must point to writable storage; `NULL` is
  `-1`. All three fields are written on success.

**Return value.** `DISPLAY_OK` with the fields written; `-1` when `cursor` is `NULL`; another
negative status when the `GET_CURSOR` exchange fails. The struct is untouched on a negative
return. `-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** `row` and `col` are absolute screen cells and always inside the active
viewport. `visible` is the stored device flag, not a claim that the cursor is inside the front
end's visible window (§6.15).

#### **`display_clear_cells`**

```c
int display_clear_cells(int count);
```

**Purpose.** Erases up to `count` cells starting at the cursor, in the current row only, the
`CLEAR_CELLS` command (§6.13).

**Parameters.**

- `count` — `int`, in. `0` or a positive count; `0` is a no-op. Any positive count is valid:
  a count past the viewport's last column clips at its last cell, so there is no upper bound
  and no count is rejected for being large. A negative count is `-1`. A 16-bit VM marshals the
  count as one 16-bit word (§5.2).

**Return value.** `DISPLAY_OK`; `-1` for a negative count only; `-2`, `-4` and `-5` do not
apply.

**Rules and edge cases.** A blank is cell code 0 with the current foreground and background.
The cursor does not move and nothing wraps or scrolls; erasing stops at the active viewport's
last column in the cursor's row, and cells outside that row or outside the viewport are never
touched (§6.13).

#### **`display_clear_to_eol`**

```c
int display_clear_to_eol(void);
```

**Purpose.** Erases from the cursor through the last column of the active viewport in the
current row, the `CLEAR_TO_EOL` command (§6.14).

**Parameters.** None (`void`).

**Return value.** `DISPLAY_OK`; the call carries no argument, so `-1` does not apply, and
`-2`, `-4` and `-5` do not apply.

**Rules and edge cases.** The blank, clipping and cursor rules are `display_clear_cells`'s: the
cursor does not move, nothing wraps or scrolls, and at the viewport's last column this clears
that one cell (§6.14).

#### **`display_read_line`**

```c
int display_read_line(char *buffer, int capacity, const char *prefill);
```

**Purpose.** Polls the host line editor and, when a line is complete, copies it into `buffer`.
It is the `READ_LINE` command when `prefill` is `NULL` and the `READ_LINE_PREFILL` command
otherwise (§6.7, §6.16). The wrapper always sends the prefilled form, with a zero prefill
address for `NULL`.

**Parameters.**

- `buffer` — `char *`, out. Writable guest data range of `capacity` bytes. The line is copied
  only when one is delivered; the buffer is untouched on `-2`, on `-4`, and on every `-1`
  (§6.16). `NULL` or an unaddressable range is `-1`.
- `capacity` — `int`, in. Must be at least 1 and at most `0xFFFF`; a capacity outside that
  range is `-1` before anything is armed or consumed. The editor caps a line at
  `capacity - 1` bytes and at the columns left in the active viewport row (§6.7, §6.10); a
  capacity of 1 therefore leaves room only for an empty line. A 16-bit VM marshals the capacity
  as one 16-bit word (§5.2), and every binding applies the same bound.
- `prefill` — `const char *`, in, optional. `NULL` means an empty line. Otherwise a
  NUL-terminated printable-ASCII string in guest data memory, read only on the arming call and
  used as the editor's initial content with the caret after its last character. It must be
  shorter than `capacity` and no wider than the columns left in the active viewport row; a
  missing NUL, a non-printable byte, or a string that is too long or too wide is `-1` and does
  not arm the editor (§6.16).

**Return value.**

- A non-negative **length**: a completed line was copied to `buffer`. The device writes no
  terminator; the C wrapper writes a NUL at `buffer[length]` when `length < capacity`, so the
  buffer is a C string whenever the line leaves room. A line that exactly fills `capacity` has
  no room for the terminator.
- `-2` (`DISPLAY_NOT_READY`): no completed line and the input source is open. The first such
  call arms the editor at the cursor; later calls keep returning `-2` while the line is being
  edited and leave the editor unchanged.
- `-4` (`DISPLAY_END_OF_INPUT`): the input source is closed and no line is complete. A
  non-empty draft that the editor held when the source closed is completed and delivered by the
  preceding rule first.
- `-1` (`DISPLAY_BAD_ARGUMENT`): `capacity` below 1 or above `0xFFFF`, a `NULL` or
  unaddressable buffer, a completed line longer than `capacity` (the line stays pending), or an
  invalid prefill. No call that returns `-1` arms the editor or consumes a line.

**Rules and edge cases.** The call is polled and never waits. The guest receives only completed
lines: typing is echoed by the host inside the active viewport, Enter completes and moves the
cursor to the viewport's first column of the next row (scrolling the viewport at its bottom),
Escape cancels so the next call arms a new editor and answers `-2` again, and an active editor
consumes every key, so a key it ignores is not queued for `display_get_key` (§6.10). The
editor's line is capped by the columns left in the viewport row and its echo stops at the
viewport's right edge (§6.7). The output buffer is untouched until a line is delivered (§6.16).

Example:

```c
char line[80];
const int n = display_read_line(line, (int)sizeof line, NULL);
if (n >= 0) {
    /* n bytes were copied into line */
} else if (n == DISPLAY_NOT_READY) {
    /* polling: no line yet */
} else if (n == DISPLAY_END_OF_INPUT) {
    /* the input source is closed */
}
```

#### **`display_get_key`**

```c
int display_get_key(void);
```

**Purpose.** Pops the oldest queued key, the `GET_KEY` command (§6.8).

**Parameters.** None (`void`).

**Return value.**

- A non-negative **key code** in `0x0000`–`0x7FFE`. Printable ASCII keys carry their ASCII
  code; the extended codes are Backspace `0x08`, Tab `0x09`, Enter `0x0D`, Escape `0x1B`, Left
  arrow `0x0102` and Right arrow `0x0103`. Codes in the range may grow without an ABI version
  change (§6.8).
- `-2` (`DISPLAY_NOT_READY`): the queue is empty and the input source is open.
- `-4` (`DISPLAY_END_OF_INPUT`): the input source is closed and the queue is drained.

`-1` and `-5` do not apply; `-3` only for a binding that does not know the command.

**Rules and edge cases.** Polled; the oldest queued key is returned first. While a line editor
is active it consumes every key, so keys typed into the editor are not queued here (§6.10).
Clicks are a separate queue (`display_get_click`), and closing the input source does not affect
that queue (§6.11). The viewport does not affect the key queue, its codes or the input-close
rule.

#### **`display_get_click`**

```c
int display_get_click(int *row, int *col, int *buttons);
```

**Purpose.** Polls the click queue, the `GET_CLICK` command (§6.9).

**Parameters.**

- `row` — `int *`, out. Receives the 0-based absolute screen row of the click. May be `NULL`,
  in which case that output is not written.
- `col` — `int *`, out. Receives the 0-based absolute screen column; `NULL` behaves as for
  `row`.
- `buttons` — `int *`, out. Receives the button mask: left `1`, right `2`, middle `4`, ORed
  together. May be `NULL`.

**Return value.**

- `DISPLAY_OK`: a click was queued and every non-`NULL` output was written.
- `-2` (`DISPLAY_NOT_READY`): the queue is empty; the outputs are untouched. Unlike
  `display_read_line` and `display_get_key`, this call keeps answering `-2` after the input
  source closes, because the click queue is a separate device (§4, §6.11).

`-4` and `-5` do not apply: the click queue is not closed by `-4`, and the function has no
guest buffer to reject. `-1` is not produced for an argument because each output pointer may be
`NULL`; `-3` only for a binding that does not know the command.

**Rules and edge cases.** `row` and `col` are absolute screen cell coordinates (§6.9); the
viewport does not clip, offset or filter a click, and a front-end click queued outside the grid
is returned unchanged rather than clamped (§7.2). The mask uses the three button bits; the
wheel is not part of the ABI. A queued click is removed when it is returned, oldest first.
`display_get_click` is not affected by an active line editor, a closed input source or the
viewport.

## 9. Capability and compatibility

Version 7 changes `CLEAR` semantics and is not backward compatible with a version-6 guest that
expects `CLEAR` to leave the cursor and line editor alone:

- **Old guest, new host.** A program that never calls the display is unaffected. A version-6
  guest sees `7` from `INFO`; non-`CLEAR` commands behave as they did in version 6, but a guest
  that expects `CLEAR` to preserve the cursor or an active line editor must be updated.
  A guest that uses `CURSOR`/`GET_CURSOR` with an active non-full viewport must already follow
  the version-6 viewport-relative rule. A guest that reads input
  and only knows version 1 sees `-4` where version 1 documented only `-2`; it must treat any negative
  `READ_LINE`/`GET_KEY` answer as "no input" or check the `INFO` version before reading.
- **New guest, old host.** A version-6 host answers `6` from `INFO`; `CLEAR` there leaves the
  cursor and line editor alone, and `CURSOR`/`GET_CURSOR` are already viewport-relative. A
  version-5 host answers `5` and uses absolute cursor coordinates; a version-4 host answers
  `-3` for range-colour commands; a version-3 host answers `-3` for viewport commands as well.
  A guest reads `INFO` and relies on `CLEAR` homing/cancellation only when the version is at
  least 7, viewport-relative cursors only when at least 6, range-colour commands only when at
  least 5, and the viewport family only when at least 4. A VM without the display family leaves its hypercall reserved, so a guest
  probes with `INFO`/`display_rows()` and treats a failure as "no display".
- **Version field.** `INFO` word 0 is the ABI version, 7 for this document. A guest compares
  it before using a command or layout it does not know. A host that never closes its input
  source answers exactly as version 1 did apart from the version number.

## 10. Version history

| Version | Date | Change |
|---|---|---|
| 0.1 | 2026-11-27 | First draft: common command set, canonical block, 16-bit marshalling, host and guest library, capability rule. |
| 1.0 | 2026-11-27 | Version 1 frozen with the kr216 reference binding: SYS 5, statuses `0/-1/-2/-3`, polled `READ_LINE`/`GET_KEY`. |
| 2.0 | 2026-11-27 | Adds `DISPLAY_END_OF_INPUT (-4)` and the input-closed rule (§6.11) so a host can close stdin; `INFO` reports version 2. |
| 3.0 | 2026-12-02 | Adds `SET_GRID`, `CLEAR_CELLS`, `CLEAR_TO_EOL`, `GET_CURSOR` and `READ_LINE_PREFILL`, and `DISPLAY_GRID_FIXED (-5)`; `INFO` reports version 3 (ADR 0078). The 16-bit marshalling table (§5.2) covers every version-3 command, the fixed-grid refusal is implemented by the shared host library's policy hook, and the C-level bounds for cell codes, line capacities and clear counts are uniform on all three VMs. |
| 4.0 | 2026-12-21 | Adds `SET_VIEWPORT (15)`, `GET_VIEWPORT (16)` and `RESET_VIEWPORT (17)` and the absolute text-output viewport: viewport-local text, wrap, scroll, erase, cursor validation and line-editor width; `INFO` reports version 4 (ADR 0084). The default full-grid viewport keeps the version-3 behaviour, and the viewport is shared state of the `TextDisplay`, including the kr232 terminal page. |
| 5.0 | 2026-12-23 | Adds `CHANGE_COLOR_BG (18)` and `CHANGE_COLOR_FG (19)`: an absolute grid rectangle of cells is recoloured in one colour channel only, including blanks, preserving cell codes and the other colour, with no effect on the cursor, line editor, viewport, current colours or input queues; the active viewport is ignored and only the full grid clips. The guest API takes a `const struct display_viewport *range` (`NULL` is bad argument). `INFO` reports version 5 (ADR 0085). The 16-bit layout is 12 bytes with the colour split into low/high words. |
| 6.0 | 2026-12-26 | Makes `CURSOR` and `GET_CURSOR` coordinates relative to the active viewport rather than absolute screen cells; the cursor keeps its relative row/column when the viewport moves, resets or the grid resizes, clamping only to the new rectangle. Viewport and range-colour rectangles and click coordinates remain absolute. `INFO` reports version 6 (ADR 0089). |
| 7.0 | 2026-12-26 | `CLEAR` continues to clear only the active viewport but now cancels an active line editor and homes the cursor to the viewport's top-left `(0, 0)` cell; visibility and input queues stay unchanged. `INFO` reports version 7 (ADR 0090). |
