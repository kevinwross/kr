# HTTP debug API

The KR debugger has an in-process loopback HTTP JSON front end. It is an
alternative to the DAP stdio server, not DAP over HTTP. The debugger UI does
not open; an optional passive viewer shows only the guest display and
framebuffer.

## Start

```text
kr232 dbg --http 23200 image.kr232
kr32  dbg --http 0 --no-viewer image.kr32
krdbg_demo --http 0 --no-viewer --kr232 image.kr232
```

`--http <port>` binds `127.0.0.1:<port>`; port `0` asks the OS for a free
port. Every request needs the bearer token. Set `KRDBG_HTTP_TOKEN` to supply
one, otherwise the server generates one. The first stdout line is the
machine-readable ready line:

```text
KRDBG_HTTP_READY {"url":"http://127.0.0.1:23200","token":"..."}
```

Diagnostics go to stderr. `--dap` and `--http` are mutually exclusive.
`--http-allow-writes` enables `POST /v1/memory/write`; without it writes return
403. `--no-viewer` suppresses the passive viewer. The existing one-shot
`--headless` flag is unrelated.

Requests are serialized on one debug-session owner. A request that arrives
while `run` is active waits for the run to finish. There is no live HTTP state
polling or asynchronous pause in this version.

## Requests

Bodies are JSON objects. Addresses and 64-bit values are `0x` hex strings;
ordinary counters are JSON numbers. Errors have this shape:

```json
{"error":{"code":"bad_request","message":"..."}}
```

### `GET /v1/info`

Returns the target, loaded flag, API/skill/schema versions, capabilities,
viewer status and limits. It does not require a loaded program.

### `POST /v1/load`

`{ "image"?, "source"?, "project"?, "target"?, "sourceRoot"?, "stopAtEntry"? }`
loads through the normal debugger loader. Loading stops at main by default;
`stopAtEntry:true` keeps the entry stop.

### `GET /v1/state`

The settled state:

- `stop.kind`: `loaded`, `step`, `breakpoint`, `halted`, `fault`, `budget`,
  `timeout`, `until_instruction`, `interrupted`, `unresolved`, `restarted`;
- `stop.message`, optional `stop.elapsedMs`, and `stop.instructions`;
- `pc`, `source` (absolute `path` when resolved, `recordedPath`, `name`,
  `line`), `halted`, `breakpoints`, `epoch`;
- `stats.instructions` since the last load/restart and `stats.runSeconds`;
- `io`: per-channel `totalBytes`, `droppedBytes`, `earliestOffset` and
  `retainedBytes`.

On `stop.kind:"fault"`, top-level `pc` and `source` identify the instruction
that raised the trap, not the handler the machine moved to. A `fault` object
contains `pc`, `reason` (for example `"address error"` or
`"illegal instruction"`), `source` and, when the machine reports one,
`address`. Post-trap register values remain visible under `/v1/registers`.

### Execution

`POST /v1/step` accepts
`{ "mode": "instruction"|"instruction_over"|"instruction_out"|"line_in"|"line_over"|"line_out", "count"?: 1 }`.

`POST /v1/run` accepts:

- `maxInstructions` — default 10,000,000; maximum 100,000,000;
- `timeoutMs` — server-side wall-clock limit, default 10,000; maximum 60,000;
- `untilInstruction` — absolute session-relative instruction count. It must
  not be before the current count.

The first limit reached stops. `timeout` returns HTTP 200 with
`stop.kind:"timeout"`; the guest is frozen at an instruction boundary and can
be stepped or run again. A breakpoint/halt/fault reached first wins.
`untilInstruction` stops before executing the next instruction once the count
is reached. A client HTTP timeout should exceed the chosen `timeoutMs`.

### Breakpoints

- `GET /v1/breakpoints` lists `{id, enabled, hasLine, file?, line?, address?,
  addresses}`.
- `POST /v1/breakpoints` adds one: `{ "address": "0x1234" }` or
  `{ "file": "known-source-path", "line": 12 }`. If `file` is omitted, the
  current source file is used.
- `DELETE /v1/breakpoints?id=3` (or JSON `{ "id": 3 }`) removes one.

### Inspection

- `GET /v1/stack?limit=64` — frames with absolute source path and line. After
  a fault, frame 0 and its locals use the faulting instruction's context;
  `fault.pc` is the pre-handler PC.
- `GET /v1/locals?frame=0`, `GET /v1/globals` — name/type/value/size,
  children flag and display location.
- `GET /v1/registers` — group/id/label/bits/type/value/raw.
- `POST /v1/evaluate` — `{ "expression": "...", "frame"?: 0 }`. Evaluates
  integer literals, register names, and local/global variable or dotted
  member names. It is not a general C expression parser.
- `GET /v1/disassemble?address=0x...&count=16` — bounded instruction rows.
- `POST /v1/memory/read` — `{ "address": "0x...", "length": 64 }`, length
  1–4096; returns `hex`.
- `POST /v1/memory/write` — `{ "address": "0x...", "hex": "..." }` (or
  `"bytes":[...]`), length 1–4096. Requires `--http-allow-writes`.
- `POST /v1/restart` — restarts the loaded program, resets statistics and
  begins a new I/O epoch.

### Source

`GET /v1/source?path=<absolute path>&from=1&to=200` returns line-numbered
range content (no numbers in the text) for a source known to the loaded
program. Paths outside known sources are rejected. Source text is normalized
to LF in the response.

### Display and framebuffer

`GET /v1/display` returns `rows`, `cols`, `cursor`, and a `text` array of
screen rows. `GET /v1/framebuffer` returns committed framebuffer metadata and
`pixelsBase64` where the target has a framebuffer view (currently KR232).

### Input and pointer

`POST /v1/input` with
`{ "stream":"stdin"|"console-in", "text"?: "...", "eof"?: false }` injects
into the same input queues as normal input. `eof` applies to stdin. Console
input accepts only bytes the one-byte IN register can accept.

Stdin text goes through the same text-display line editor as window typing:
include `\n` to submit a line. `eof:true` closes the source and, like a
terminal at end of input, completes a pending partial line (so its terminating
newline is delivered before later reads return EOF).

`POST /v1/input/pointer`:

```json
{"space":"text-cell","action":"click","row":10,"col":20,"button":"left"}
```

`space` is currently `text-cell` only. `action` is `click`, `down`, or `up`;
`button` is `left`, `right`, or `middle`. `row`/`col` are zero-based absolute
screen cells, not viewer pixels and not viewport-relative. `click` is the
GUI's down + release pair. The text ABI has no hover/move event. Framebuffer
pointer input is reserved for a future target-level feature and returns an
unsupported error now.

## I/O tee

The tee is always on in HTTP mode. It is a passive copy: it never changes
guest return values or blocks writes.

Channels:

- `stdout` — logical C standard output, tapped before destination routing
  (`printf`, `puts`, `putchar`, `putc(stdout)`, `fwrite(stdout)`, ...);
- `stderr` — logical C standard error (`fprintf(stderr, ...)`, `perror`);
- `display` — every write reaching the shared text-display device, including
  default-routed stdout/stderr and direct `display_putc`/`display_puts`;
- `console` — serial/COM output (separate from guest stdio);
- `stdin`, `console-in` — bytes accepted into the guest input queues.

Default routing therefore intentionally duplicates `printf` on `stdout` and
`display`, and `fprintf(stderr)` on `stderr` and `display`. Direct display
calls appear only on `display`. Because default `stdout`/`stderr` are
display-bound in normal `vm` runs, those runs mirror stdout to host stdout and
stderr to host stderr; guest-level redirection to a file/pipe removes the
display copy and the corresponding host mirror, while the logical `stdout`
or `stderr` tee still records the bytes. Host shell redirection of
`kr*.exe` redirects the host mirror itself. `dbg`, DAP and HTTP never
host-mirror guest stdio.

### Reading

`GET /v1/io` reads all or a comma-separated `channels=` list. Per-channel byte
offsets are canonical; the `epoch` increments and offsets reset on load or
restart. `mode=lines` is the default and returns readable line records;
`mode=events` (or `verbose=1`) returns the exact per-character event stream.

- **Cursor:** `GET /v1/io?channels=stdout,stderr&cursor.stdout=120&cursor.stderr=7`.
  The client keeps the returned `next` map. Reading `stderr` does not advance
  `stdout` or `display`.
- **Tail:** `GET /v1/io?channels=stdout,stderr&tailBytes=4096`.
- **Range:** `GET /v1/io?channels=stdout&rangeStart=4096&rangeStop=8192` —
  single channel, half-open offsets, stateless.

In line mode the `events` array holds records shaped like
`{"seq":1,"channels":["stdout","display"],"text":"...\n","instructions":39885,"lastInstructions":39890,"pc":"0x25e","lastPc":"0x26a"}`.
`channels` is always an array and lists every channel the record represents.
`instructions` and `pc` are the first byte's attribution: the
session-relative retired-instruction count before the emitting instruction and
its PC, unchanged from the original line-record shape. `lastInstructions` and
`lastPc` are the same attribution recorded for the **last returned byte**.
Both fields are always present in line mode, including when they equal the
first-byte fields. They describe the fragment actually returned after cursors,
ranges, line chunking and response caps: a cut or trailing line's last fields
belong to its last included byte, not to the undrained remainder. A newline is
the last byte when present. Each record carries the first underlying `seq`;
records are ordered by it. There is no single `offset` in a line record because
a merged record can advance several channels; use the top-level `next` cursors.

A line chunk runs through its `\n`, or to 128 bytes if no newline arrives
first, whichever is shorter. Empty lines produce a `"\n"` record. Longer lines
become consecutive chunks, with `\n` on the chunk that contains it. A final
fragment without `\n` is emitted when its available read window ends. Cursors,
`tailBytes`, and range boundaries can start or stop inside a line; they return
exact byte-bounded fragments without rounding to a line boundary.

Mirror channels (`stdout`+`display` or `stderr`+`display`) collapse into one
line record only when their text and every byte's attribution agree. A single
requested channel, a non-mirror coincidence, a differing attribution at any
byte, or unpaired cursors stays as separate single-channel records. Line records
expose the first and last byte attribution; exact attribution for every byte is
available only in `mode=events`.

In event mode each record has `seq`, `channel`, `offset`, `text`,
`instructions`, and `pc`. `instructions` is session-relative and counts
instructions retired before the instruction that emitted the event; replay it
with `restart` → `run {untilInstruction}` → single-step at `pc`. Event records
do not carry `lastInstructions`/`lastPc`; each event already names its own
attribution. Input events carry the current count too.

Each channel keeps a 1 MiB ring. Evicted bytes are reported with
`dropped.*`/`earliestOffset`; a noisy channel cannot evict another. A request
returns at most 4096 bytes per stream and 16384 bytes total by default; set
`maxBytesPerStream`/`maxTotalBytes` to values from 1 through 65536 (the hard
total is 65536). Truncated responses include `truncated`, per-channel
`hasMore`, and updated `next`. Caps can split a line chunk further. A merged
line's text counts once against `maxTotalBytes` but is charged to each
channel's per-stream budget and advances each channel's cursor. The response
`mode` field echoes `lines` or `events`.
`run`, `step` and `state` return only compact I/O watermarks.

## Passive viewer

With `--http` and graphics available (and without `--no-viewer`), a passive
text-grid window and/or framebuffer window opens. Its title contains
`HTTP MODE ACTIVE - output only`. It polls only for close and never forwards
keys, clicks, wheel, or resizes; it never calls guest input or display-resize
methods. Closing a viewer destroys that window only; the HTTP session keeps
running.

## Skills and schema

- `GET /v1/skills` — catalog JSON `{version, skills:[{id,title,summary,href}]}`;
- `GET /v1/skills/debugging` — Markdown quick-start/workflow;
- `GET /v1/skills/io-and-replay` — Markdown channels/limits/replay guide;
- `GET /v1/schema` — OpenAPI 3.1 description of the endpoint surface.

`GET /v1/info` reports the matching version fields.

## Current limits

- no live HTTP progress polling during a run;
- no asynchronous pause/cancel;
- no conditional or hit-count breakpoints;
- no general expression evaluator or array indexing;
- no framebuffer pointer injection;
- pointer input is text-display cell clicks only;
- one session per process; loopback bearer-token auth only.
