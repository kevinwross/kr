# 0072 — A constant data array is the byte image of its own type

- Status: accepted (this batch)
- Date: 2026-11-30
- Decision: `ConstantDataArray` carries the target-width byte image of any
  pointer-free type, not only an array of integers. Its type is the type of the
  object the bytes fill, and the verifier checks that `bytes.size()` equals that
  type's data-section size and that the type holds no pointer.
- Supersedes: nothing; it extends [0004](0004-ir-data-array-and-declarations.md),
  which introduced `ConstantDataArray` for an `i8` array and left an
  aggregate-constant representation to a later ADR.

## Context

A file-scope floating-point constant was represented by a `ConstantFloat`
initializer, but every backend's global-data emission handled only a data array,
an address array, an integer constant, and a zero fill. A `ConstantFloat`
therefore fell through to the zero fill, so `double gd = 4.5;` reached the object
as `.zero 8` and `.word 0` on every target, and a program reading the global got
zero. The IR also had no way to say "these bytes are a record" or "these bytes
are one `f64`", so a floating or aggregate constant could not be emitted as
data at all: an array of integers had a byte image, a record did not.

ADR 0004 explicitly allowed a future aggregate constant to reuse
`ConstantDataArray`. Reusing it is smaller than adding a second byte-image
constant: every backend already emits a data array's bytes verbatim, and the IR
printer already prints its bytes, so only the verifier's type rule has to
change. A separate `ConstantByteImage` value kind would have duplicated those
three code paths and added an exhaustive-switch decision to every value
consumer.

## Decision

- `ConstantDataArray`'s `type` is the type of the object whose data-section
  image the bytes are. It is no longer restricted to `[N x i8]` or an array of
  integer elements. The bytes are written to the object's storage in target byte
  order, exactly as every backend already emits them.
- The verifier computes the type's data-section size and alignment with the same
  rule the IRGen and backends use — a scalar takes its width, a pointer the
  module's pointer width, an array its element size times its count, a record its
  fields with each rounded to its own alignment and the object rounded to the
  strictest field alignment — and rejects the constant unless
  `bytes.size() == size`.
- The verifier rejects a data array whose type names a pointer anywhere: a
  pointer in memory is a relocated word, and a byte image carries no relocation.
  A pointer constant keeps the address-array representation.
- IRGen emits this form for a floating-point scalar, a floating-point array, and
  a record containing floating-point constants when every element of the
  initializer is a constant. An initializer with a non-constant element keeps
  the run-time `__krc_init_globals` store it had.
- The textual dump keeps printing the bytes, so the representation stays
  readable and deterministic.

## Consequences

- A floating-point or aggregate constant now lives in the object's data, with
  its IEEE bit pattern for the target width, instead of being zero-filled and
  written by a run-time store. A reader of another translation unit sees the
  value without waiting for `__krc_init_globals`, and an image's data section
  describes the whole initial state.
- No object, symbol, ABI or target-descriptor change: the bytes and their layout
  are what the existing `.byte`/`.data` emission already produced for an integer
  array. The IR-in-memory contract changes, which is why this ADR exists; D-005
  and D-006 in `plan.md` Appendix A are unchanged.
- A wrong-length or pointer-bearing data array is rejected by the verifier
  instead of being emitted as truncated or unrelocated bytes.
- Because the byte count is derived from the type, a target whose `float` is
  wider than 32 bits (KR232 stores `float` as binary64) gets its own width
  without a target check in the data emitter.

## Alternatives considered

- **Teach each backend to emit a `ConstantFloat` initializer.** It would fix a
  scalar literal and nothing else: a record member or an array element has no
  `ConstantFloat` initializer to emit, so aggregates would keep the run-time
  store, and the fix would be repeated in four backends.
- **A new `ConstantByteImage` value kind.** Cleaner in isolation, but it adds a
  value kind whose only difference from `ConstantDataArray` is its type rule,
  duplicating the print and per-backend emission paths and opening a new
  exhaustive-switch case in every future consumer.
- **Emit a hidden `.str`-like byte global and point the float global at it.**
  The float global must have storage of its own type at its own symbol; an
  indirection would change the object's shape and the symbol's meaning.
