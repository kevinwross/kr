# 0078 — Display ABI version 3: grid policy, cursor query and cell erase

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-02 |
| Scope | `<krc/display.h>`, `krcm::display` (`display_abi.h`, `TextDisplay`, `DisplayService`), the kr216 and kr232 guest runtimes and front ends |
| Supersedes | — |

## Context

The shared text display has a host-owned 80×30 grid, polled input and a cursor. Forms and
other layout-sensitive guest programs need four things the version-2 command set does not
provide:

1. a way to read rows and columns as one consistent sample;
2. a way to request a grid and say whether the host may change it;
3. a way to erase cells without printing spaces (which moves the cursor and can wrap);
4. a way to read the cursor, whose position the host line editor can move independently of
   the guest.

The debugger also needs a target-side way to make a window resize change the terminal grid
in a later change; that is not part of this decision except that the grid command must exist.

## Decision

The display ABI moves to version 3 and adds four commands:

| Command | # | Canonical block |
|---|---:|---|
| `SET_GRID` | 10 | rows, cols, locked |
| `CLEAR_CELLS` | 11 | count |
| `CLEAR_TO_EOL` | 12 | — |
| `GET_CURSOR` | 13 | row, column, visible (out) |
| `READ_LINE_PREFILL` | 14 | buffer, capacity, prefill (0 = none) |

The C API follows:

```c
struct display_grid { uint16_t rows; uint16_t cols; };
struct display_cursor_info { uint16_t row; uint16_t col; uint16_t visible; };

int display_get_grid(struct display_grid *grid);
int display_set_grid(uint16_t rows, uint16_t cols, int locked);
int display_cursor(const struct display_cursor_info *cursor);
int display_get_cursor(struct display_cursor_info *cursor);
int display_clear_cells(int count);
int display_clear_to_eol(void);
int display_read_line(char *buffer, int capacity, const char *prefill);
```

`INFO` keeps its four words and remains the capability probe. `SET_GRID` reports
`DISPLAY_GRID_FIXED` (-5) when a host policy refuses it. `CLEAR_CELLS` and
`CLEAR_TO_EOL` erase with code 0 in the current colours, without moving the cursor,
wrapping or scrolling. `READ_LINE_PREFILL` seeds the line editor from a separate
NUL-terminated printable-ASCII prefill pointer; the prefill is read only when the editor is
armed, the caret starts after it, and it must leave room for the output terminator and fit
the current row. The old two-word `READ_LINE` remains for empty-line input.

The scalar `display_cursor(int row, int col, int visible)` is replaced by the struct form.
The in-tree callers are test and example programs only; there are no external clients.

## Consequences

- The guest observes a host-initiated grid change only by polling `INFO`/`display_get_grid`;
  there is no resize interrupt, generation counter or synthetic key. Programs that do not
  care are unaffected.
- Resizing preserves overlapping cells, blanks newly exposed cells, clamps the cursor and
  cancels an active line editor.
- The lock is advisory to the host window policy. A guest can always unlock it, and reset
  clears it; the debugger keeps an explicit override.
- A VM front end must marshal the new 16-bit/32-bit block layouts and return the
  `GET_CURSOR` words. No ISA encoding or object format changes.
- The kr216 and kr232 runtimes provide the wrappers; the common host library implements the
  semantics once.
