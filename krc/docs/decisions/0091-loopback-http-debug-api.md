# 0091 — Loopback HTTP debug API and common guest stdio

Status: Accepted
Date: 2026-12-28T16:44:00-08:00

## Context

DAP over stdio is the debugger's IDE protocol and is deliberately a single
stdio conversation. An AI agent or harness wants an independent, loopback
JSON interface it can drive without a DAP implementation. At the same time the
three VMs had drifted in guest standard I/O: KR32's FILE `stdout`/`stderr`
descriptors were not serviced by the host file table, KR232's `printf`/`putchar`
bypassed its FILE path, and KR216's standard streams were null display handles.
There was no non-destructive output history for a model to inspect, and the
debugger UI could not safely share a non-thread-safe `DebugSession` with a
second controller.

## Decision

1. Add an opt-in in-process HTTP front end beside DAP:
   `kr32/kr216/kr232 dbg --http <port>` and `krdbg_demo --http <port>`.
   It binds only `127.0.0.1`, requires a bearer token
   (`KRDBG_HTTP_TOKEN` or a generated token), prints one machine-readable ready
   line, and uses one serialized session owner. `--dap` and `--http` are
   mutually exclusive. DAP stdio is unchanged.
2. Normalize guest standard I/O across all three VMs. `stdin`, `stdout` and
   `stderr` are real streams with descriptors 0/1/2. `printf` equals
   `fprintf(stdout, ...)`; `puts`/`putchar`/`putc(stdout)`/`fwrite(stdout)`
   use the stdout stream. The default stdout and stderr destination is the
   text display. Direct `display_putc`/`display_puts` calls go to the display
   device and never to the standard streams.
3. Guest-level redirection of stdout/stderr changes its destination. The
   logical stdout/stderr stream observer still sees the bytes; the display
   sees them only while that stream is display-bound.
4. Normal `vm` CLI runs mirror display-bound guest stdout to host stdout and
   display-bound guest stderr to host stderr. Host shell redirection or pipes
   redirect those mirrors. Guest-level redirection away from display
   suppresses the corresponding mirror. `dbg`, DAP and HTTP never host-mirror
   guest stdio. Direct display calls never reach the host mirrors.
5. Add an always-on session I/O tee with channels `stdout`, `stderr`,
   `display`, `console`, `stdin`, `console-in`. Each channel keeps a 1 MiB
   ring, assigns global ordering `seq` and per-channel byte offsets, and
   records the session-relative instruction count and PC at emission.
   `GET /v1/io` offers per-channel cursors, `tailBytes`, and single-channel
   `rangeStart`/`rangeStop` views with a default 4096-byte per-stream limit,
   16384-byte total, and 65536-byte hard total. Truncation, dropped bytes and
   next cursors are explicit. Default-routed stdout appears on both `stdout`
   and `display`; this duplication is intentional.
6. The HTTP API exposes load/state/step/run/breakpoints/inspection/evaluate/
   disassemble/memory/source/display/framebuffer/input/pointer and
   skills/schema endpoints. `run` supports `maxInstructions`, a server-side
   `timeoutMs`, and absolute `untilInstruction`. A timeout is a normal HTTP
   200 stop with `stop.kind:"timeout"`; the guest remains stopped and
   resumable. HTTP is synchronous: another request waits behind an active run.
   There is no asynchronous pause in this milestone.
7. In HTTP mode the full debugger UI is not shown. When graphics are
   available, passive output-only display and/or framebuffer viewer windows
   open, with `HTTP MODE ACTIVE - output only` in the title. They do not
   forward input or resize the guest grid. Closing a viewer leaves the HTTP
   session running; `--no-viewer` suppresses it.
8. Pointer input is initially limited to `space:"text-cell"`. The text ABI is
   a `(row, col, button mask)` click queue; HTTP `down`/`up` map to those
   records and `click` is the GUI's down+up pair. There is no text hover/move
   event. Framebuffer pointer input remains unavailable until a target
   exposes a guest pointer device/injection path.

## Consequences

- The guest runtimes change observably. KR216's standard streams become real
  and `freopen`/stderr behavior joins the family; KR32/KR232 standard FILE
  paths and `perror` work. Runtime objects, committed debugger fixtures,
  parity hashes and affected tests/goldens must be refreshed with the change.
- Normal `vm` runs now have consistent stdout/stderr mirrors. That changes
  captured CLI output for KR232/KR216 and must be reflected in docs/tests;
  `--dump display` can repeat text that was already mirrored.
- The 1 MiB-per-channel ring and 4 KiB/16 KiB response limits bound memory and
  model context. They are not a lossless log: evictions are reported.
- HTTP is loopback and bearer-token protected, not remote-public or TLS. Every
  request still has a single session owner; the viewer is a passive snapshot
  consumer, not a second controller.
- KR216's 64 KiB address space is the main runtime risk; stream support must
  avoid new static buffers where possible and is covered by size-sensitive
  fixtures.
