# 0085 — Display ABI version 5: range colour

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-23 |
| Scope | `<krc/display.h>`, `krcm::display` (`display_abi.h`, `TextDisplay`, `DisplayService`), the kr216/kr32/kr232 guest runtimes and VM front ends, the kr32OS kernel display table and the display parity matrix |
| Supersedes | — |

## Context

A version-4 guest can set the colours used by later text (`SET_COLOR`) or clear a viewport
with the current colours (`CLEAR`), but it cannot recolour cells that already exist. Menus,
highlights, bars and selection rectangles need to change the background or foreground of a
cell range while leaving the characters and the other colour untouched. Clearing the range
would erase its text; rewriting the text would move the cursor, disturb the line editor and
need the guest to remember every cell it wrote.

## Decision

The display ABI moves to version 5 and adds two commands:

| Command | # | Canonical block |
|---|---:|---|
| `CHANGE_COLOR_BG` | 18 | row, col, rows, cols, colour |
| `CHANGE_COLOR_FG` | 19 | row, col, rows, cols, colour (in) |

The five-word canonical block names an **absolute grid rectangle**: `row` and `col` are
0-based absolute screen cells, and `rows` and `cols` are its extents. The active viewport is
ignored entirely. The rectangle is clipped only to the full grid; parts outside the grid are
ignored and the call still succeeds. Every cell in the clipped rectangle changes, blank
cells included, while each cell keeps its cell code and the other colour.
`CHANGE_COLOR_BG` changes only the background and `CHANGE_COLOR_FG` only the foreground; the
colour is a full 32-bit XRGB8888 word stored verbatim. A zero `rows` or `cols` is a success
no-op, and a rectangle wholly outside the grid is also a success no-op.

`row`, `col`, `rows` and `cols` are 16-bit quantities in every binding: a canonical value
above `0xFFFF` is `DISPLAY_BAD_ARGUMENT` (-1). The colour word is not range-limited. The
kr216 16-bit layout is six words (12 bytes): `row, col, rows, cols, colour low, colour
high`. The 32-bit bindings carry five 32-bit words (20 bytes).

The commands do not move the cursor, cancel or change an active line editor, clear any cell,
or touch the key and click queues. They leave the viewport, grid, current colours and any
completed line unchanged.

The host library adds absolute-coordinate primitives
`TextDisplay::change_color_bg(row, col, rows, cols, color)` and
`TextDisplay::change_color_fg(...)`, clipped to the grid; `DisplayService` validates the
16-bit fields and passes the absolute rectangle straight through. The guest C API takes an
absolute `struct display_viewport` and adds:

```c
int display_change_color_bg(const struct display_viewport *range, uint32_t color);
int display_change_color_fg(const struct display_viewport *range, uint32_t color);
```

A `NULL` `range` is `DISPLAY_BAD_ARGUMENT`. `range->row`, `range->col`, `range->rows` and
`range->cols` are absolute grid coordinates and extents; the active viewport is not read.

The header also defines `DISPLAY_COLOR_*` convenience macros for common XRGB8888 names;
they are names only, and the high byte remains stored but not interpreted.

## Consequences

- Version-5 hosts and guests remain compatible with version 4: the new commands are additive
  and only `INFO` reports 5. A version-4 host answers `-3` (`DISPLAY_UNKNOWN_COMMAND`) for
  commands 18 and 19.
- The kr232 `SYS 5` block array and word guard grow from the hard-coded four words to
  `kCanonicalWords` (five); the kr32 canonical bridge follows the constant automatically.
  The kr216 `SYS 5` marshalling gains the 12-byte block and splits the colour; the kr32OS
  kernel display table gains the two five-word commands.
- The parity matrix gains cases for both colours, preserved codes and other colour, blank
  cells, absolute coordinates with an active viewport that does not affect the range,
  clipping to the full grid, zero/outside no-ops, cursor/editor/queue preservation, 16-bit
  fields above a byte and above-`0xFFFF` rejection on the wide bindings.
- No ISA encoding, object format, symbol format or target-descriptor change is involved.

## Alternatives considered

- **Viewport-relative coordinates.** A coordinate relative to the active viewport would
  change meaning whenever `SET_VIEWPORT` or `SET_GRID` changes the viewport, and would
  prevent a guest from addressing a cell outside that viewport. Absolute grid coordinates
  keep a range stable and independent of the viewport; the host primitives already work in
  absolute cells and clip to the grid.
- **Reject out-of-grid requests.** Clipping matches `CLEAR_CELLS`/`CLEAR_TO_EOL` and lets a
  host or guest size the range without synchronising every grid change. Zero extents are a
  natural no-op rather than an error.
- **Repaint by clearing and rewriting text.** That would change the cell codes, move the
  cursor and disturb the line editor and queues; recolouring the colour fields directly is
  the only operation that leaves all of that state alone.
- **One command with a channel selector.** Two named commands keep the block five words and
  avoid a mode field in every call; the two implementations share one host primitive.
