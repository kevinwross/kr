# 0067 — KDBG v1.2: an indirect variable location for by-value aggregate parameters

- Status: accepted, owner decision 2026-11-29
- Date: 2026-11-29
- Decision: KDBG minor `2` adds bridge letter `I` and record `VariableIndirect`
  (tag `19`): a variable whose frame slot holds the **address** of the object,
  with the object's type and size. The compiler emits it for a by-value record
  parameter passed as a hidden pointer, so a debugger shows the live object
  without a mutable frame copy of the record.
- Scope: the `.kdbg` debug payload, the textual `.debug_info` bridge, the KR32,
  KR16, KR216 and KR232 backends, the linker's bridge parser, the shared KDBG
  writer/reader, `krc --dump-symbols`, and `docs/symbols.md`. This is **debug
  data only**: KRO, the object header and `ABI_VERSION` do not change.
- Extends: [ADR 0009](0009-kdbg-v1-freeze.md) (KDBG v1) and the v1.1 additions
  it already describes, additively. Coordinates with
  [ADR 0066](0066-by-value-aggregate-argument-ownership.md), which is unchanged.

## Context

ADR 0066 makes the caller build a by-value record parameter once and the callee
use that object in place through a hidden pointer; the callee keeps no copy of the
record, because a copy would be a second object and would break the one-copy /
one-destructor pairing.

KDBG v1.1 has one way to describe a local or parameter: a `Variable` record whose
`offset` is added to the frame base and whose `type`/`size` are read there. A
debugger has no way to say "the frame slot holds the address of the object". With
ADR 0066's lowering the hidden-pointer parameter therefore stopped producing a
variable row at all, and `krdbg`'s committed KR232 symbol tests caught it: the
aggregate parameter `v` disappeared from the Variables view.

Three fixes were considered:

1. Give the callee a frame copy of the record (the pre-ADR-0066 debug home). It
   reinstates the second object and a raw copy per argument, and a debugger would
   show a copy that the callee does not actually own.
2. Move the single construction into the callee and copy-construct there. It
   restores a direct frame variable but changes ADR 0066 and drops the guaranteed
   C++17 prvalue elision.
3. Describe the indirection in KDBG. This keeps ADR 0066 as approved and lets the
   debugger read the live object through the pointer byte-for-byte.

## Decision

### The record

KDBG minor becomes `2`. A new record joins the `.kdbg_var` section:

| Section | Type | Tag | Record | Payload (little-endian) |
|---|---|---|---|---|
| `.kdbg_var` | 5 | 19 | `VariableIndirect` | function `u32`, name `u32`, frame offset `u32`, type `u32`, size `u32` |

The payload is byte-for-byte the shape of `Variable` (tag 5). The frame offset is
the same signed 32-bit frame displacement a `Variable` record uses, with the same
per-target adapter convention: the consumer computes `frame_base + (int32)offset`
exactly as it does for a direct variable.

**Semantics.** `frame_base + (int32)offset` is a slot holding the **address** of
the object. The consumer:

1. reads `pointer_width` bytes at that address, little-endian (the width is the
   image header's `pointer_width`, `2` or `4` today);
2. treats the value as the object's address;
3. reads `size` bytes of `type` at the object's address and shows them.

`type` and `size` describe the object, never the pointer. The matching `W`
record gives the variable kind `param` and the function scope; the variable's
source location comes from its function's `F`/`L` records — KDBG has no
per-variable line record, and none is added.

**Zero pointer.** A zero pointer means the slot has not been written yet: a stop
between the function entry label and the prologue's argument spill (the entry
breakpoint an ADR 0061 definition line binds to), or a corrupted frame. The
consumer shows the variable as unavailable (`?`) and must not read address zero.
A valid call never passes a null parameter object, so the producer never emits a
record intending null.

### The bridge letter

The textual `.debug_info` bridge gains letter `I`, with the same field order as
`V`:

```
I <function> <name> <frame-offset> <type> <size>
```

`function` follows the target's existing `V`/`W` convention: the symbol on KR32,
KR16 and KR232, the display name on KR216. The KR232 assembler gains the
directive

```
.debug_var_indirect <function> <name> <offset> <type> <size>
```

which becomes the `I` record exactly as `.debug_var` becomes `V`. The other three
backends build their bridge text directly, so only their emission changes.

### Which parameters get one

The IR sends a by-value record parameter as a hidden pointer (`ptr<record>`), and
every backend's prologue spills that pointer into the parameter's argument home
slot. For each such parameter the backend emits one `I` record naming the
parameter, the **record element** as `type` (with its members in the type table),
the record size, and the argument slot as the offset, plus the `W` record with
kind `param`. Scalar parameters and named locals keep their direct `V` records;
nothing else is recorded for the record parameter, so a debugger lists exactly
one row and it is live.

### Versioning and compatibility

- The header minor is `2` when the payload contains at least one
  `VariableIndirect` record and remains `1` otherwise, so a consumer that
  requires only v1.1 records is not told "newer KDBG" for an image with none of
  the new records. The writer applies this rule even when the caller left the
  default.
- The record is a new tag with the same length-framed envelope as every record,
  so a v1 or v1.1 reader **skips** it: it lists no row for that parameter, which
  is a visible omission, not a misread. Reading the slot as if it held the record
  was the failure mode this design exists to prevent, and a flag on an existing
  record (for example a `W` bit) would have let an old reader misread; that is
  why the new fact is a new tag.
- A reader that is asked to require the feature on a v1.1 payload reports
  "KDBG 1.1 payload predates the indirect-variable records; newer KDBG
  required". A reader asked about a payload whose minor is newer than it
  implements reports "newer KDBG" and never guesses.
- A v1.2 reader accepts v1 and v1.1 payloads unchanged; every existing tag keeps
  its number and payload.
- The KDBG major stays `1`. The bridge is an intermediate format and is not a
  shipped contract; `krc --dump-symbols` and the KDBG payload are.

## Consequences

- `krc` emits an `I` record and its `W` for each hidden-pointer record parameter on
  all four targets. `krc --dump-symbols` prints `variable-indirect` and its JSON
  adds `indirectVariables`; `--dump-symbols` on a plain C program is unchanged.
- The KDBG consumer (the krdbg workstream) must translate
  `KdbgImage::indirect_variables` into a variable whose location is indirect and
  dereference it; until it does, a debugger built against an older `krc::debug`
  library omits those parameters rather than showing wrong data. That is the
  handoff this ADR records.
- `krc::debug::KdbgFeature::IndirectVariables` and the new image vector are the
  producer-side API; `require_kdbg_feature` reports "newer KDBG" instead of
  guessing when a consumer that needs them meets their absence.
- Determinism is untouched: indirect records are appended after the direct
  variables in link order, and the same input produces the same payload.
- No KRO, object-header or ABI change: `.kdbg` is a debug section and
  `.debug_info` a bridge section consumed at link time. `ABI_VERSION` does not
  move and an object built by this compiler links with an older `krld`; only the
  debug payload is richer.

## Alternatives considered

- **A callee frame copy of the record (the pre-ADR-0066 debug home).** Rejected:
  it reinstates a second object and a raw copy for every by-value aggregate
  argument, which is the cost ADR 0066 removed, and the view would be a copy the
  callee does not own (stale after a mutation).
- **Callee copy-construction.** Rejected: it would change ADR 0066's approved
  caller-constructs rule and cost the C++17 prvalue elision.
- **A flag in the existing `W` record.** Rejected: `W` is optional v1.1 metadata.
  A v1.1 reader would decode the `V` row as a direct variable and read the
  pointer's bytes as the record — exactly the "never misread" failure.
- **A location expression (DWARF-style opcodes).** Rejected for now: KDBG v1 is
  record-based and its freeze checklist keeps location expressions post-v1; one
  indirect kind is the smallest fact this problem needs, and a future location
  expression can supersede it.
- **Bump `ABI_VERSION`.** Rejected: the object's ABI, layout and calling
  convention do not change; only debug data gains a record.
