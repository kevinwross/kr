# 0082 — `i1` occupies one storage byte in the IR

- Status: accepted (this batch)
- Date: 2026-12-15
- Decision: the IR storage-size convention sizes `i1` as one byte, matching the
  backends' bool storage; a constant data image may therefore be a `_Bool`, a
  bool array, a bool record or a mixed float/bool aggregate.
- Supersedes: nothing; it corrects the data-section size rule [0072](0072-typed-data-array-images.md)
  restated from the reference layout.

## Context

`i1` is the boolean type and every backend lays a bool out in one byte: the
KR32 `size_of`, the KR216 `type_size` and the KR232 `type_bytes` all give
`i1` a byte of storage and one byte of alignment, and IRGen's `ir_size_of`
already strides a bool array by one byte and places a bool record field at its
next byte. The verifier's data-section size computation in `src/ir/ir.cpp`
instead divided `bits` by eight, so it sized `i1` as **zero** bytes.

A `ConstantDataArray` whose type held a bool could therefore never pass the
verifier: its bytes were `bytes.size() == 1` per bool while the verifier
expected the array, record or union to be zero bytes across that field. IRGen
worked around this by routing every bool-containing object through run-time
initialisation (`type_holds_bool`). That path writes the value in
`__krc_init_globals`, which only the translation unit defining `main` calls:
a bool array or bool record in any other translation unit read as zero, and a
mixed float/bool aggregate could not use the byte-image path [0072](0072-typed-data-array-images.md)
introduced for constant data. The workaround also left `_Bool` globals
initialised from a fractional floating constant (`_Bool b = 0.5;`) false,
because the scalar fold truncated the float to an integer before testing it.

## Decision

- An `i1` is a one-byte object. The IR storage rule rounds a scalar's bit width
  up to bytes, so `i1` is `(1 + 7) / 8 == 1`; alignment is one as it already
  was. An array of `N` bools is `N` bytes, a record field of `i1` takes one byte
  and a union containing `i1` is at least as large as the other members.
- The verifier's data-array length check uses that rule. A data image of any
  pointer-free type, including a bool scalar, bool array, bool record or mixed
  float/bool aggregate, is valid when `bytes.size()` equals the type's storage
  size.
- IRGen emits bool-containing constant aggregates (arrays, records, unions and
  mixed float/bool aggregates) through the ordinary data-image path and removes
  the `type_holds_bool` workaround. A scalar `_Bool` constant keeps the existing
  scalar constant form (`ConstantInt` of type `i1`) that the file-scope path
  already used, including a block-scope static widened from a fractional float.
  A bool element, field or union member in an image is written with C's scalar
  conversion to `_Bool` (C11 6.3.1.2): zero and either sign of zero are 0,
  every other value — including NaN and a fractional value in `(-1, 1)` — is 1.
  It is not a narrowing of the initializer's low bit.
- A type that names a pointer anywhere in it stays off the byte-image path,
  because a byte image carries no relocation. A record with a bit-field or a
  user-declared constructor likewise keeps the run-time packing/constructor
  path: the image writes whole fields, which would lose bit-field packing and
  constructor side effects.

## Consequences

- A bool array, bool struct or mixed float/bool global carries its initial
  state in the object's data section, so every translation unit reads it
  without waiting for `__krc_init_globals`. A block-scope static bool aggregate
  likewise needs no guard or run-time store when its initializer is constant.
- No object layout, ABI, symbol, target-descriptor or KDBG change: the backends
  already sized and aligned a bool as one byte, so the array strides, field
  offsets, object sizes and `G`/`T` debug sizes are the same. Only the bytes
  that fill those objects move from run-time stores to the data image.
- A bool value in an image is canonical: the stored byte is 0 or 1, so a load
  of the object yields a valid `_Bool` representation on every target.
- The IR type grammar, opcodes and value kinds are unchanged. A module written
  before this decision that used a zero-length bool data image was invalid
  under both conventions and is still rejected.

## Alternatives considered

- **Keep the zero-byte convention and the IRGen workaround.** Rejected: bool
  aggregates in a non-`main` translation unit were never initialised, the
  data-image path could not represent them, and the scalar bool fold had to
  carry its own truth rule for fractional floats.
- **Make the backends size `i1` as zero.** Rejected: a bool array would have
  no stride, a bool field would overlap the next field, and object layout,
  KDBG sizes and the C data model (where `sizeof(_Bool)` is 1) would all
  disagree with the storage.
- **Bit-pack `i1` aggregates in IR.** Rejected: it changes layout and ABI for
  bool records and arrays and contradicts every backend's existing one-byte
  bool convention; the C objects are byte-addressable.
