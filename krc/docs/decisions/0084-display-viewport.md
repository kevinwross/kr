# 0084 — Display ABI version 4: absolute viewport

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-21 |
| Scope | `<krc/display.h>`, `krcm::display` (`display_abi.h`, `TextDisplay`, `DisplayService`), the kr216/kr32/kr232 guest runtimes and VM front ends, and the kr232 terminal page |
| Supersedes | — |

## Context

The shared text display has a host-owned grid, a cursor, a line editor and polled input. A
version-3 guest writes to, clears, scrolls and erases the whole grid, and the cursor is checked
against the grid. Forms, split panes and other layout-sensitive programs need to confine their
own output to one rectangle without disturbing the rest of the screen: scrolling one region
must not move cells elsewhere, clearing a region must not blank the whole screen, and cursor
checks and the line editor's width must follow the region rather than the grid.

The kr232 terminal page is already a register front end over the same shared `TextDisplay`.
Whatever defines text-output scope must therefore also apply to that page, not only to the
`SYS 5` command surface.

## Decision

The display ABI moves to version 4 and adds three commands:

| Command | # | Canonical block |
|---|---:|---|
| `SET_VIEWPORT` | 15 | row, col, rows, cols |
| `GET_VIEWPORT` | 16 | row, col, rows, cols (out) |
| `RESET_VIEWPORT` | 17 | — |

A viewport is one **absolute** rectangle of the grid in 0-based screen cells: `row .. row +
rows - 1` by `col .. col + cols - 1`. Its default is the full grid `(0, 0, rows, cols)`. It is
valid only when `rows` and `cols` are non-zero and the rectangle lies wholly inside the current
grid; an invalid request answers `DISPLAY_BAD_ARGUMENT` (-1) and changes nothing.
`RESET_VIEWPORT` restores the full grid. The four fields are 16-bit quantities in every
binding: the kr216 16-bit layout is 8 bytes for `SET_VIEWPORT`/`GET_VIEWPORT` and 0 bytes for
`RESET_VIEWPORT`.

The guest C API adds:

```c
struct display_viewport { uint16_t row; uint16_t col; uint16_t rows; uint16_t cols; };

int display_set_viewport(uint16_t row, uint16_t col, uint16_t rows, uint16_t cols);
int display_get_viewport(struct display_viewport *viewport);
int display_reset_viewport(void);
```

The host library adds `krcm::display::Viewport{row, col, rows, cols}` and
`TextDisplay::viewport()`, `TextDisplay::viewport_full()`, `TextDisplay::set_viewport()`,
`TextDisplay::reset_viewport()` and `TextDisplay::clear_viewport()`; `DisplayService`
implements commands 15–17 and `CLEAR` calls `clear_viewport()`. `TextDisplay::clear()` stays
the host's full-screen clear, and `TextDisplay::reset()` restores the full-grid viewport.

The viewport changes the scope of the existing screen-facing commands:

- `SET_VIEWPORT` with the rectangle already active is a no-op; a different valid rectangle
  cancels an active line editor and clamps the cursor into it. Apart from erasing the echo of a
  cancelled line editor, no cells are cleared or recoloured.
- `RESET_VIEWPORT` restores the full-grid viewport; on an already-full viewport it is a no-op
  that keeps an active editor, and on a smaller one it cancels the editor like a changed
  `SET_VIEWPORT`.
- `CLEAR` clears only the active viewport. `CLEAR_CELLS` and `CLEAR_TO_EOL` clip at the
  viewport's right edge in the cursor's row.
- `PUT_CHAR` and `PUT_STRING` advance, wrap, scroll, tab, backspace, line feed and carriage
  return inside the viewport; tab stops and column zero are relative to its left edge, and
  scrolling moves only its rows.
- `CURSOR` rejects a position outside the viewport with -1; `GET_CURSOR` reports absolute
  screen cells, always inside the viewport.
- `READ_LINE`/`READ_LINE_PREFILL` limit the line and the echo to the columns left in the
  viewport row; Enter moves to the viewport's first column of the next row, scrolling the
  viewport at its bottom.
- `SET_GRID` adjusts the viewport: a full-grid viewport follows the new grid; otherwise the
  viewport becomes the intersection of its rectangle with the new grid, or the full new grid
  when that intersection is empty. The cursor is clamped into the result.
- `INFO`, `SET_COLOR`/`GET_COLOR`, `GET_CLICK`, `GET_KEY` and the input queues are unaffected.
  `GET_CLICK` keeps absolute screen coordinates and is not clipped or offset by the viewport.

The viewport belongs to the `TextDisplay`, so every front end over that display shares it. On
kr232 the terminal page (page 8) and the `SYS 5` command surface are two front ends over one
`TextDisplay`: terminal output wraps and scrolls inside the viewport, its clear (`COMMAND = 1`
and `0x0C`) clears the active viewport and homes the cursor to its top-left cell, and the
terminal cursor is the viewport-clamped absolute position. A committed mode change installs a
new grid, so the viewport returns to the full grid.

## Consequences

- Version-4 hosts and guests remain compatible with version 3: the default viewport is the
  full grid, so every version-3 command behaves as before and only `INFO` reports 4. A
  version-3 host answers `-3` (`DISPLAY_UNKNOWN_COMMAND`) for commands 15–17, so a guest reads
  `INFO` before using the family.
- The header, all three guest runtimes, the shared host library and the kr232 terminal page
  share one implementation of the rules; a VM binding adds only the canonical-block field
  layout and the three wrappers. The kr32OS kernel's display vector table and the kr216/kr232
  `SYS 5` marshalling gain exact word counts 4, 4 and 0.
- A viewport change clears no cell other than the echo of a cancelled line editor; cells outside
  the viewport keep their contents and colours until a command that targets them changes them.
- On kr232 the terminal page's clear commands (`COMMAND = 1`, `0x0C`, and the clear step of
  `COMMAND = 2`) clear only the active viewport and home the cursor to its top-left cell; only
  a committed mode change installs a new grid and restores the full-grid viewport.
- No ISA encoding, object format, symbol format or target-descriptor change is involved.

## Alternatives considered

- **Per-command origin or relative coordinates.** A viewport-relative origin on every command
  would make `GET_CURSOR` and `GET_CLICK` ambiguous, require offsetting cell coordinates, and
  break the absolute screen coordinates guests already use. Absolute rectangles keep every
  coordinate on the screen's own axis.
- **Host-side clipping only.** Clipping output to a rectangle without state cannot express
  viewport-local scrolling, erase or line-editor width; those need the rectangle as device
  state.
- **A separate per-VM or per-page viewport.** Duplicating the rectangle per front end would let
  the `SYS 5` surface and the kr232 terminal page disagree about one screen. Owning it on the
  shared `TextDisplay` keeps one source of truth.
- **A full windowing or multiple-viewport model.** Several simultaneous rectangles, z-order or
  per-command viewport selection is a much larger device model; one active rectangle covers
  forms and split panes without that cost.
