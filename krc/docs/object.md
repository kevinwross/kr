# KRO object and executable container

**Status:** Frozen v1.0 (2026-11-09, [ADR 0005](decisions/0005-kro-object-format-freeze.md)).
**Magic:** `KRO\0`. **Kind:** relocatable object, executable, or archive member.
All integer fields are little-endian.

## Header (120 bytes)

| Offset | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 4 | Magic | `KRO\0` |
| 4 | 1 | Version major | 1 |
| 5 | 1 | Version minor | 0 |
| 6 | 2 | Kind | 0 object, 1 executable, 2 archive member |
| 8 | 2 | Header size | 120 |
| 10 | 2 | Flags | bit 0 symbols, 1 debug, 2 stripped, 3 relocatable |
| 12 | 4 | Target ID | target descriptor ID |
| 16 | 4 | ABI version | 1 |
| 20 | 1 | Pointer width | 16, 32, or 64 |
| 21 | 1 | Endianness | 0 little, 1 big |
| 22 | 2 | Reserved | zero |
| 24 | 4 | Section count | |
| 28 | 4 | Symbol count | |
| 32 | 4 | Relocation count | |
| 36 | 8 | String table offset | absolute file offset |
| 44 | 8 | String table size | bytes |
| 52 | 8 | Debug table offset | zero when absent |
| 60 | 8 | Debug table size | zero when absent |
| 68 | 8 | Entry address | zero for objects |
| 76 | 8 | Image base | zero for objects |
| 84 | 8 | File size | bytes |
| 92 | 16 | Build ID | deterministic 128-bit value |
| 108 | 4 | CRC32 | file with this field zeroed |
| 112 | 8 | Reserved | zero |

## Table order

`header`, section records, symbol records, relocation records, string table,
then section payloads in section-index order. Tables begin immediately after
the previous table; payloads are aligned to 8 bytes. A section with no payload
(`bss`) has offset zero.

## Section record (64 bytes)

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | Name string offset |
| 4 | 2 | Type |
| 6 | 2 | Flags |
| 8 | 8 | Address |
| 16 | 8 | Payload offset |
| 24 | 8 | Size |
| 32 | 4 | Alignment |
| 36 | 4 | Link |
| 40 | 4 | Info |
| 44 | 4 | Entry size |
| 48 | 16 | Reserved |

Types: `none=0`, `text=1`, `rodata=2`, `data=3`, `bss=4`, `init_array=5`,
`fini_array=6`, `tls=7`, `debug=8`, `note=9`, `other=255`.
Flags: alloc `0x1`, write `0x2`, execute `0x4`, TLS `0x8`, merge `0x10`,
strings `0x20`, discardable `0x40`.

The alignment field is the strictest alignment the section's contents require.
On KR32, KR216 and KR232 the backend emits every global with an `.align` equal
to the global's declaration alignment — its natural type alignment, raised by
`alignas` — and the assembler records the largest data-section `.align` (never
less than four bytes on KR32) in that section's record.
The linker aligns each merged output section's base to the strictest alignment
among the objects that contribute to it, so a global's in-section padding reaches
an address with the same alignment in the image; the section record is the field
that makes that possible, and an emitter that writes only the interior padding
leaves a `double` at an address four past an unaligned section base. KR16's data
sections are aligned to its two-byte word.

## Symbol record (40 bytes)

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | Name string offset |
| 4 | 1 | Binding |
| 5 | 1 | Type |
| 6 | 1 | Visibility |
| 7 | 1 | Flags |
| 8 | 4 | Section index |
| 12 | 4 | Reserved |
| 16 | 8 | Value |
| 24 | 8 | Size |
| 32 | 8 | Reserved |

Binding: local `0`, global `1`, weak `2`.
Type: notype `0`, object `1`, function `2`, section `3`, file `4`, TLS `5`.
Visibility: default `0`, hidden `1`, protected `2`.

## Relocation record (32 bytes)

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | Section index |
| 4 | 2 | Type |
| 6 | 1 | Width in bytes |
| 7 | 1 | Flags |
| 8 | 8 | Offset |
| 16 | 4 | Symbol index |
| 20 | 4 | Reserved |
| 24 | 8 | Addend |

Relocation types: absolute 8/16/32/64 = `0..3`, PC-relative 8/16/32/64 =
`4..7`, KR32 absolute-32 = `8`. Unsupported type/width pairs are errors.
A PC-relative relocation is a signed displacement and must fit the signed range
of its width (`-128..127`, `-32768..32767`, or `-2147483648..2147483647`).
Overflow is an error, never a truncation.

## String table

A leading NUL byte, then NUL-terminated names in first-use order. Name offsets
are byte offsets into this table.

## Build ID and CRC

The build ID is two FNV-1a 64-bit hashes written little-endian. The first covers
each section's name, 64-bit size, and payload bytes, then each symbol's name, value,
and binding. The second covers that same material followed by each relocation's
offset, addend, and type. The CRC32 uses the standard IEEE polynomial over the
complete file with offset 108 zeroed.

## Validation and determinism

- Validate magic, version, header size, target ID, ABI version, pointer width,
  endianness, table bounds, string offsets, and counts.
- Symbols are written deterministically: globals by name, locals by
  section/offset, strings in first-use order.
- No timestamps or absolute host paths in the object.

## Executable images

The linker builds a common linked model, then a per-target image writer emits
the VM's loadable image (KR32, KR16, KR216, KR232). The writer receives sections, entry point,
symbols/debug, and layout, and rejects unsupported placements or address ranges.
Debug sections are not part of the load image: the linker gives them address
zero and excludes them from the image end, so `__heap_start` names the byte after
the loaded image rather than after debug data. That matters on KR16, whose whole
address space is 64 KiB and whose merged `.debug_info` exceeds it.
A `.bss` section is NOBITS: the section table carries its size, it has no file
payload, and the loader zero-fills the range. `__heap_start` is aligned to 8 on
KR32, to 4 on KR232 and to the 2-byte word on KR216. The allocator rounds its
first block up to its own request alignment (8 on KR32 and KR232, 2 on KR216), so
on KR232 the up-to-four padding bytes after a 4-byte-aligned `__heap_start` are
not part of the managed heap.

KR16, KR216, KR232 and KR32 objects can carry named executable sections
(`.text.<name>`), from the assembler's `.section` directive or the backend's
per-function emission. The linker keeps each name as its own output section,
lays text sections out together in name order after `.text`, and with
`--gc-sections` drops a section that no reachable section relocates to.
Survivors keep their assigned addresses; an image built without GC and without
named sections is byte-identical to one from before the directive existed. The
KR232 and KR32 backends emit one `.text.<symbol>` per function and `.cpp_except`
records stay paired with their functions through the linker's GC pruning; `.data`
is still one section per object on both. A KR32 object drops its empty base
`.text` once it has named text sections, so a compiled unit carries no empty
section; a hand-written `.text`-only object keeps the base section. KR32's
per-function sections change no-GC image layout and file bytes (functions are
laid out in section-name order and each section has a header) even though the
loaded byte count is unchanged; section GC on KR32 remains opt-in.

A `.kr16` carries the `.kdbg` payload beside its text and string table as an
unallocated debug section; the payload records the image base at KDBG header
offset 56 (docs/symbols.md).

## kr216 executable images

The kr216 loadable image is the `K216` container specified by
[ADR 0054](decisions/0054-kr216-image-container.md): a 64-byte little-endian header carrying
the magic, container version, kind, flags, entry, **target ID 4**, **ABI version 1**, image
base, section-table and string-table offsets, file size and an optional CRC32; then 32-byte
section records and a string table, in the same shape as `.kr16`. Sections are `progbits` or
`nobits`, flagged `alloc`/`write`/`exec`/`debug`, and carry absolute 16-bit addresses in the
64 KiB space. `.text` is executable, `.rodata` and `.data` are allocated, `.bss` is nobits,
and the KDBG payload travels in an unallocated `.kdbg` section selected by flag bit 0 of the
header.

The loader validates the header fields, the table and payload bounds, the target and ABI
version, and rejects overlapping allocated sections before copying anything. It writes the
entry into the word at `0x0100` — the ISA's reset vector — so the container and the reset
rule agree, and it does not load the debug section into memory.

## kr232 executable images

The `.kr232` container is specified by
[ADR 0058](decisions/0058-kr232-image-container.md): a 64-byte little-endian
header with the magic `K232`, container version 1, kind 2, flags (bit 0 = debug
present), the entry, **ABI version 3**, **target ID 5**, the image base (`0` for a
kernel image, `0x08000000` for a user one), the section-table and string-table
offsets, the file size, and a CRC32 at offset 48. Payloads follow the header,
then 32-byte section records (name offset, type `1` progbits or `8` nobits, flags,
32-bit address, file offset, size, alignment), then the string table.
The ADR 0058 record wrote ABI version 1; [abi-kr232.md](abi-kr232.md) records the
current **3** (v1 used R12 as the hardware trap-frame pointer, v2 used R8 as address
scratch), the writer emits 3, and the loader rejects any other value.

A kernel image carries a 4-byte `.reset` section at `0x0100` holding the entry
address; the writer adds it when the caller did not. A user image does not have
one.

## Archives

`krld` and `krc image` accept Unix `ar` archives (`!<arch>\n`, 60-byte member
headers, GNU long names) whose members are ordinary KRO objects. Both expand every
member eagerly, whether or not a symbol it defines is referenced, so an archive is
always linked whole; `--whole-archive` is accepted by both commands as a
compatibility no-op, there is no `--no-whole-archive`, and there is no lazy member
extraction or archiver in the tree. With `--gc-sections` the linker then drops
unreachable members and sections, so an unused archive member costs debug/file
bytes but not loaded bytes; without GC it is included as before. The KRO kind
`ArchiveMember` (2) is defined but no producer writes it: an archive is the `ar`
container, not a KRO kind. The measured lazy-extraction case and the decision to
keep archives eager are in `docs/runtime-splitting-p4.md` §4; the measured effect
and the section-GC alternative are in `docs/runtime-splitting-feasibility.md`.

`krld` and `krc image` also share their layout and size-report surface: both read
`--layout=FILE` as `NAME ADDRESS` placements, both print the same `--print-size`
lines, and both parse `--base`/layout addresses with the same decimal-or-`0x`
grammar. For the same inputs, image bytes, layout addresses and size reports
match.

## Heap redesign update (2026-12-17; ADR 0083)

The shared heap (`krc/targets/common/runtime/heap.inc`) now keeps an unordered
doubly-linked free list plus a physical-predecessor pointer in each allocated
block: `free` is **O(1)** with immediate coalescing and top absorption, `malloc`
remains lowest-address first-fit **O(n)** over free blocks, and `realloc` grows
into the top/free successor or shrinks in place (otherwise allocate-copy-free).
Moving compaction is not performed: live block addresses may be held anywhere in
C, so immediate coalescing, top reclamation and in-place realloc are the safe
design; external fragmentation can still refuse a request. The block layout,
alignment, first-fit outcomes, `_heapwalk` fields and `_heapwalk`'s
non-validating walk are unchanged. KR232 kernel images reserve a 64 KiB stack
guard band (`__heap_end = __stack_limit = 0x07FF0000`, `__stack_top =
0x08000000`); KR232 user images now include an allocator over
`__heap_start..__heap_end = 0x0FFF0000` with `__stack_top = 0x10000000`.
