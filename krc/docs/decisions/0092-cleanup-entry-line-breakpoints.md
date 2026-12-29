# 0092 — Normal cleanup entry line breakpoints

Status: Accepted
Date: 2026-12-29T02:19:59-08:00

## Context

A line breakpoint on a C++ `return` chooses the first line-table record for
that source line in each function. A function with a non-trivial local emits
several line records for `return`: the normal return cleanup entry and
exception-cleanup landing pads. The landing pads are emitted before the normal
path in address order, so the debugger selected an exception-only address that
ordinary execution never reaches. A closing brace with live locals had no line
record at all: the normal scope-exit destructor call inherited the previous
statement's line, where the same one-record-per-function rule hid it behind the
statement's own entry. Breakpoints on `return` and `}` therefore could not stop
before destructors ran.

Choosing another address by source-line order or address proximity was rejected:
legitimate multi-record statements such as a loop header have ordinary records
at several addresses, and exception landing-pad ordering is an implementation
detail. Arming every record would make a line step stop again within the same
source line unless stepping gained a new suppression rule. Dropping cleanup
source records entirely would lose line attribution for exception-unwinding
stack views.

## Decision

1. `ir::DebugLocation` gains `breakable` (default true). IRGen marks all
   instructions emitted from `emit_cleanup_pads` as non-breakable while leaving
   normal statements and normal return/scope-exit cleanup breakable.
2. The parser retains a compound statement's closing `}` in `AstNode`.
   `emit_compound` attributes the first normal scope-exit cleanup instruction
   for live locals to that closing-brace line. A normal `return` keeps its
   normal cleanup entry on the return line.
3. The bridge `L` record gains an optional fifth field:
   `L <label> <source> <line> <column> <breakable>`. Omitted means breakable.
   KR32 and KR216 emit it for generated records; the KR232 assembler accepts
   `.debug_line <path> <line> [breakable]` and forwards its state. Existing
   hand-written records without the field remain valid.
4. KDBG `Line` and `Line64` records may carry an optional trailing flags `u32`
   after `column`; bit 0 set means non-breakable. The writer includes the word
   only when a payload has a non-breakable row and declares minor `3` when it
   does. Readers default the flag to breakable for older payloads; older
   readers' existing prefix checks ignore the trailing word in v1.3 payloads.
5. The debugger carries `breakable` into `LineInfo` and skips non-breakable rows
   before its existing first-breakable-record-per-function selection. The rows
   remain in the line table for `find_line` and stack display. Linker GC
   coalescing keys a line run by `(source, line, breakable)` so a cleanup row
   cannot hide a normal row.

## Consequences

- A breakpoint on `return 0;` in `main` stops at the normal cleanup entry
  (`0x54b6` in the WhackAMole fixture) before any destructor runs.
- A breakpoint on a closing `}` with live locals resolves to its normal
  scope-exit cleanup entry; a brace with no destructors remains unresolved.
- Exception-unwinding cleanup no longer becomes a user line breakpoint, but
  still labels stack views.
- Without non-breakable rows the KDBG encoder output and minor version are
  unchanged. With them the minor is `3`; no executable byte, ABI, or object
  section layout changes.
