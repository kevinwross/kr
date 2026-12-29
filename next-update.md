# Next update list

Parked changes agreed after the HTTP debug API landed. Items record their own
status once implemented. Add new items at the end; keep decisions here rather
than in chat.

## 1. Compact line mode for `GET /v1/io`

Status: implemented 2026-12-28.

The current per-character event stream is exact but too large for routine agent
reading: one 358-byte stdout snapshot became 716 events / 64 KB because stdout and
display each emit one event per character. Make the default I/O view line-oriented
and keep the exact stream as an explicit verbose mode.

### Contract

- `mode=lines` is the default for `GET /v1/io`; `mode=events` returns the current
  per-character event stream unchanged. `mode` is the canonical API term;
  `verbose=1` may be accepted as a convenience alias for `mode=events`.
- A line chunk runs up to and including `\n`, or up to 128 bytes when no newline is
  reached first, whichever is shorter. Empty lines produce a `"\n"` record. A line
  longer than 128 bytes produces consecutive chunks, with `\n` included in the
  chunk that contains it.
- A trailing fragment without `\n` is emitted when the available stream/read
  window ends there. Cursors, `tailBytes`, and range boundaries can start or stop
  inside a line; return the exact byte-bounded fragment rather than rounding to a
  line boundary. Byte offsets remain the cursor/range contract.
- `maxBytesPerStream` and `maxTotalBytes` keep their byte meaning and can split a
  line further. `next` is the byte offset after the bytes actually returned;
  `hasMore` and `truncated` keep their existing reporting behavior.
- Each line record has `channels` as an array (even when one channel), `text`, its
  first byte's `instructions` and `pc`, and the first underlying `seq`. A
  single-channel record uses `["stdout"]`, for example; the line's replay anchor
  is the first byte's instruction/PC. If exact end attribution is wanted, add
  `lastInstructions`/`lastPc`; otherwise document that per-byte attribution
  requires verbose mode.
- Collapse channels only when they are the same real mirrored output: primarily
  `stdout` + `display` and `stderr` + `display`, and only when their text,
  `instructions`, and `pc` agree. Record the merged `channels` as an array such
  as `["stdout", "display"]`. Do not merge coincidental equal text from unrelated
  streams. If only one of the channels was requested, return the single-channel
  record.
- If the requested channels have different cursor positions or the line chunks
  do not align by text and attribution, fall back to separate records instead of
  forcing a merge.

For the existing WhackAMole line-208 snapshot this turns 716 events into 32
merged line records, all with `["stdout", "display"]`.

## 2. Line-record end attribution

Status: implemented 2026-12-29.

Decision: add `lastInstructions` and `lastPc` to every line-mode record. A
compact line can span several instructions, so its existing first-byte fields
do not say where the line (or an error line) finished; requiring `mode=events`
for that made the default view lose useful end context.

- Existing line fields are unchanged: `instructions`/`pc` remain the first
  returned byte's attribution, and `seq` remains the first underlying event's
  sequence. The two new fields are additive and always present in line mode,
  including single-attribution lines where they echo the first-byte fields.
- "Last" means the last byte actually included in `text` for this response,
  after cursor/tail/range slicing, line chunking and `maxBytes*` caps. A newline
  is the last byte when included. Event records do not gain these fields.
- Mirror lines merge only when their text and complete per-byte attribution
  agree; a difference in the middle or at the end keeps the channels separate.
  `mode=events` remains the exact per-byte view.
