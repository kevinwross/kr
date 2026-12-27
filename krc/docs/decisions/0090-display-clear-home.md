# 0090 — Display ABI version 7: CLEAR homes the cursor and cancels the editor

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-26 |
| Scope | `<krc/display.h>`, `krcm::display` (`display_abi.h`, `TextDisplay`, `DisplayService`), the kr216/kr32/kr232 guest runtimes, display parity tests and documentation |
| Supersedes | `CLEAR` part of ADR 0084 (viewport scope is unchanged; its cursor/editor behavior changes) |

## Context

`display_clear()` clears the active viewport surface. With a viewport in effect it left the
cursor wherever it was and left an active line editor armed, so a guest that used
`display_clear()` as the start of a fresh screen or panel had to issue a separate cursor
command, and an editor's arming position could refer to a cell the clear had just erased.

## Decision

The display ABI moves to version 7. `CLEAR` (1) and `display_clear()`:

- clear only the active viewport, as before, to code 0 with the current foreground and
  background; cells outside the viewport are untouched;
- cancel an active line editor and erase its echo;
- move the cursor to the active viewport's top-left cell, which is relative coordinate
  `(0, 0)` for `CURSOR`/`GET_CURSOR`;
- leave cursor visibility, the input queues, colours and the viewport rectangle unchanged.

`TextDisplay::clear_viewport()` implements this behavior and is what `DisplayService` calls for
`CLEAR`. `TextDisplay::clear()` remains the host full-screen clear, which leaves the cursor,
editor and viewport alone. `CLEAR_CELLS` and `CLEAR_TO_EOL` do not cancel the editor or move the
cursor.

The guest header reports `DISPLAY_ABI_VERSION 7`; `INFO` word 0 and
`krcm::display::kAbiVersion` are 7.

## Consequences

- A version-6 guest that expected `CLEAR` to preserve the cursor or an active line editor must
  be updated; the same applies to a guest using a stale version-6 header with a version-7 host.
- On a full-grid viewport, a guest that used `CLEAR` and then assumed the previous cursor
  position must issue `CURSOR` explicitly. A guest that used `CLEAR` followed by `CURSOR`
  continues to work because the explicit cursor command follows the clear.
- The terminal page's clear (`TextDisplay::clear_viewport()`) also homes the cursor; its
  existing explicit `set_cursor(0, 0)` remains harmless.
- The parity matrix, service tests and host tests cover clearing a viewport with the cursor
  away from its origin and with an active editor, plus the single changed version field.
- No new command or block layout is added; only `CLEAR` semantics and the version number change.

## Alternatives considered

- **Home the cursor but leave the editor active.** Rejected: the clear erases the editor's echo
  and the cursor would no longer be at the editor's arming cell.
- **Clear the full grid.** Rejected by the owner: the viewport is the drawing surface; clearing
  one panel must not erase cells outside it.
- **Keep ABI version 6.** Rejected: a version-6 guest and host would disagree about the cursor
  and editor after `CLEAR`.
