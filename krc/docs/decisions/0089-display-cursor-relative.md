# 0089 — Display ABI version 6: viewport-relative cursor

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-26 |
| Scope | `<krc/display.h>`, `krcm::display` (`display_abi.h`, `TextDisplay`, `DisplayService`), the kr216/kr32/kr232 guest runtimes and VM front ends, display examples, the display parity matrix and documentation |
| Supersedes | Cursor-coordinate part of ADR 0084; range-colour decision of ADR 0085 is unchanged |

## Context

A viewport is meant to be an independent drawing surface: a guest can place the same
viewport at any absolute screen rectangle and draw on it without changing the coordinates
of its own content. The version-4 viewport already made text output, controls, erasing and
line editing viewport-local, but `CURSOR` and `GET_CURSOR` still used absolute screen cells.
That made a panel that moved to a different rectangle require every cursor coordinate to be
translated manually and made a saved cursor meaningless on a differently placed surface.

## Decision

The display ABI moves to version 6. `CURSOR` (6) and `GET_CURSOR` (13) now use row and column
relative to the active viewport's top-left:

- `CURSOR` accepts `row < viewport.rows` and `col < viewport.cols`; the physical cell is
  `(viewport.row + row, viewport.col + col)`. A row/column outside those extents, or a
  visibility outside 0/1, is `DISPLAY_BAD_ARGUMENT` (-1) and leaves the cursor and its
  visibility unchanged.
- `GET_CURSOR` returns the cursor's relative row/column and the stored visibility flag. The
  returned row/column are always inside the active viewport.
- The cursor keeps its relative row/column when the viewport moves, `RESET_VIEWPORT` changes
  it, or `SET_GRID` resizes the grid and adjusts the viewport. If the resulting viewport is
  smaller, the relative row/column clamp to its last row/column. A changed `SET_VIEWPORT` or
  `RESET_VIEWPORT` still cancels an active line editor and restores its arming cell before
  preserving the relative cursor.
- Viewport fields (`SET_VIEWPORT`/`GET_VIEWPORT`), range-colour rectangles
  (`CHANGE_COLOR_BG`/`CHANGE_COLOR_FG`) and click coordinates remain absolute screen cells,
  as ADR 0084 and ADR 0085 specify.

`TextDisplay` keeps its host cursor state and `set_cursor`/`cursor_row`/`cursor_col` in
absolute screen cells because host consumers (debugger, presenter and the kr232 terminal
page) overlay absolute cells. Its viewport operations (`set_viewport`, `reset_viewport`,
`resize`/`set_grid`) preserve the relative cursor position as above. `DisplayService`
validates and translates the guest's relative `CURSOR` words, and converts `GET_CURSOR`
back to relative values. No new commands or block-layout words are added; the ABI version
bump marks the changed semantics of existing commands.

The guest header exposes `DISPLAY_ABI_VERSION 6`; `INFO` word 0 and
`krcm::display::kAbiVersion` are 6.

## Consequences

- Version 5 guests that use `CURSOR` or `GET_CURSOR` with a non-full viewport must subtract
  or add the viewport origin, or recompile against the version-6 rule. Full-grid viewport
  coordinates are unchanged (origin `(0, 0)`), so guests that never set a viewport see no
  coordinate difference.
- A guest can move a viewport and keep drawing at the same relative cursor cell. A save and
  restore made on the same viewport surface remains valid when that surface changes position;
  restoring a cursor from a different viewport is not meaningful unless the coordinates are
  converted by the guest.
- The parity matrix and guest fixtures exercise relative `CURSOR`/`GET_CURSOR`, moved/shrunk/
  reset/resized viewports, and the physical cell written by relative coordinates. All four
  bindings (reference service, kr216 SYS 5, kr232 SYS 5 and kr32 SYS 60) implement the same
  rule. The in-tree `viewportfun` example and `krwin` save/restore relative cursor cells.
- The range-colour ownership decision from ADR 0085 is unchanged: its rectangle remains
  absolute and ignores the viewport.

## Alternatives considered

- **Keep cursor coordinates absolute.** Rejected: the viewport would remain only a clipping
  rectangle for text output, and moving a surface would still require translating every
  cursor operation.
- **Make range colour viewport-relative again.** Rejected by the owner's earlier revision to
  ADR 0085; range colour is intentionally an absolute-grid operation.
- **Change the semantics without bumping the ABI version.** Rejected: a version-5 guest and
  host would silently disagree about cursor positions, so the break is explicit in `INFO`.
- **Store the host `TextDisplay` cursor in relative coordinates.** Rejected: host consumers
  need absolute cells for overlay rendering and terminal output, and keeping the host API in
  absolute cells confines the translation to `DisplayService` and the viewport operations.
