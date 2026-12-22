# Code review — vm/kr232

Date: 2026-12-10T11:31:22-08:00
Reviewer: review-kr232 (read-only review; no files other than this report were touched, no builds run)

Scope: `vm/kr232/src/` (including `src/adapter/`), `vm/kr232/include/kr232/`,
`vm/kr232/tools/`; `vm/kr232/tests/` skimmed for coverage. Cross-referenced
against `AGENTS.md`, `cli-contract.md` (§4, §9), `gaps.md`, `kr232-isa.md`,
`kr232-devices.md`, and `krcm/src/surface2/spec.cpp`. Items already listed in
`gaps.md` are referenced by G-xxx ID, not re-reported.

## Overall impression

The kr232 core is in good shape: the decoder, memory map, trap framing, user-mode
protection, loader, container parsing, frame hash, filesystem sandbox, and the
debugger adapter are careful, well-commented, and consistent with the ISA and the
family CLI contract; the Rb=R0 rule for unary/JMP compact forms is enforced in the
decoder and covered by a decode test. The weak spot is the GPH1 graphics command
path, where guest-supplied arguments are validated incompletely: UPLOAD performs
heap writes whose per-pixel offsets are never bounds-checked (guest-triggerable
host heap corruption), COPY_RECT_STRIDED's stride check overflows in 32-bit
arithmetic leaving an unchecked out-of-bounds read, and huge width/height products
reach an uncaught `std::bad_alloc`. The remaining findings are small: one
disassembly/execution mismatch for compact opcode 22, one stale comment, one
misleading diagnostic string, some dead fallback code, and a few test-coverage
gaps around the graphics ops and the compact-form rules.

## Findings

### KR232-01 — Critical

- **Severity:** Critical
- **Location:** `vm/kr232/src/devices.cpp:273–302` (UPLOAD, case 10); write at `:293–298`
- **Title:** UPLOAD writes past the 32 MiB aperture — guest-triggerable host heap corruption

**Description.** The only bounds check on the destination is the row-span check at
lines 279–281:

```cpp
if (source_stride % 4u != 0 || source_stride < w * 4u ||
    static_cast<std::uint64_t>(destination) + static_cast<std::uint64_t>(h) * surface.stride >
        kApertureSize) {
```

but the per-pixel write at lines 293–298 uses an independent offset that is never
validated against `surface.stride` or `kApertureSize`:

```cpp
const std::uint64_t at = static_cast<std::uint64_t>(destination) +
                         static_cast<std::uint64_t>(y) * surface.stride + x * 4u;
...
memory[static_cast<std::size_t>(at) + byte] = ...;
```

`memory` is the 32 MiB `vram()` vector. Two independent defects combine:

1. `w * 4u` (line 279) is 32-bit and wraps for `w ≥ 0x40000000`, so the
   `source_stride ≥ w*4` check degenerates. With `w = 0x40000002`, `w*4u == 8` and
   `source_stride = 8` passes.
2. Even with a passing check, `x` runs to `w-1` while the check only bounded
   `destination + h*stride`. Pixels with `x*4 ≥ stride` write past the row end, and
   on later rows past `kApertureSize`.

The loop stops only when `ram.read32` leaves guest RAM (line 289), which for
`address = 0x1000` happens near pixel 0x4000000 of row 0 — by then roughly 256 MiB
have been written into the 32 MiB vector, i.e. ~224 MiB of out-of-bounds host heap
writes. The guest fully controls `surface` (via SET_SURFACE/FLIP geometry) and all
five UPLOAD arguments, so this is reachable from untrusted guest code.

**Suggested action.** Validate the whole destination span before writing: require
`w * 4 <= surface.stride` (in 64-bit), `destination + (h-1)*stride + (w-1)*4 + 4 <=
kApertureSize`, and `w`, `h` within surface bounds; do the `w*4` product in
`uint64_t`. Mirror the same discipline in the other graphics cases. Add negative
tests (oversized `w`, wrapped stride) asserting the sticky ERROR bit and no write.

### KR232-02 — High

- **Severity:** High
- **Location:** `vm/kr232/src/devices.cpp:241–272` (COPY_RECT_STRIDED, case 9); overflow at `:246`, unchecked read at `:255–262`
- **Title:** COPY_RECT_STRIDED stride check overflows in 32-bit; per-pixel aperture reads are unchecked

**Description.** Line 246:

```cpp
if (source_stride % 4u != 0 || source_stride < w * 4u || ...
```

`w * 4u` wraps for `w ≥ 0x40000000`, so the `source_stride ≥ w*4` guarantee that
keeps the read loop inside the validated `source + h*source_stride ≤ kApertureSize`
span can be vacuous. The read at lines 255–262 then indexes `memory` (the 32 MiB
vram vector) directly with no bounds check:

```cpp
const std::uint64_t at = static_cast<std::uint64_t>(source) +
                         static_cast<std::uint64_t>(y) * source_stride + x * 4u;
...
colour |= static_cast<std::uint32_t>(memory[static_cast<std::size_t>(at) + byte]) << (8 * byte);
```

With a wrapped check (e.g. `w = 0x40000100` → `w*4u == 0x400`), `at` runs far past
`kApertureSize`: an out-of-bounds read of host heap (UB; crash or disclosure). In
addition, `pixels(static_cast<std::size_t>(w) * h, 0)` at line 252 will request a
multi-gigabyte allocation for such `w`, and an uncaught `std::bad_alloc` terminates
the VM (see KR232-04). The destination writes go through the bounds-checked `put`
lambda, so only the read side is exposed.

**Suggested action.** Compute `w * 4` in `uint64_t` for the stride check, bound
`w`/`h` against the aperture, and bounds-check `at + 4 <= kApertureSize` before the
read (or reject the command with the sticky ERROR bit, matching SET_SURFACE's
style). Add tests for wrapped `w` and for a source span that would exceed the
aperture.

### KR232-03 — Medium

- **Severity:** Medium
- **Location:** `vm/kr232/src/devices.cpp:167–184` (COPY_RECT, case 4); spec at `vm/kr232/kr232-devices.md:346`
- **Title:** COPY_RECT ignores its "source offset" argument and is a self-copy no-op

**Description.** The device document defines the command as
`| 4 | COPY_RECT | source offset, x, y, w, h | copy within the target |`
(kr232-devices.md:346). The implementation reads `g_args_[1..4]` as
x/y/w/h and uses the *same* coordinates for the read and the write:

```cpp
pixels[...] = get(sx + x, sy + y);          // sx = g_args_[1], sy = g_args_[2]
...
put(g_args_[1] + x, g_args_[2] + y, pixels[...]);
```

`g_args_[0]` (the source offset) is never read, so the operation copies a region
onto itself — a no-op. Any guest program that uses COPY_RECT to move pixels within
the target silently gets nothing. `get`/`put` are bounds-checked, so this is a
semantic bug, not memory unsafety; there is no test for op 4 (see KR232-10).

**Suggested action.** Either implement the documented semantics (source rectangle at
the source offset, destination at x/y, with overlap handled by the scratch buffer —
the buffer already exists for that purpose) or, if self-copy is the intended
behaviour, correct the device document. Add a test that moves a known rect and
asserts both source and destination pixels.

### KR232-04 — Medium

- **Severity:** Medium
- **Location:** `vm/kr232/src/devices.cpp:172` and `:252` (allocation sites); call path from device-write handling in `machine.cpp`
- **Title:** Unvalidated guest width/height reach `std::vector` allocation — uncaught `std::bad_alloc` terminates the VM

**Description.** Cases 4 and 9 allocate `pixels(w * h, 0)` with `w`/`h` taken
verbatim from guest args and bounded only by 32-bit wraparound. A guest command
such as `w = h = 0x10000` (case 4) or `w = 0x40000001, h = 1` (case 9) requests a
4 GiB / 16 GiB allocation. `run_graphics` executes inside device-write handling on
the step path, which has no `bad_alloc` handler, so the exception escapes and
`std::terminate` kills the VM process — a guest-triggerable denial of service, and
on memory-constrained hosts (the ARM64 Pi target) reachable with far smaller
numbers.

**Suggested action.** Validate `w`, `h` (and their product) against the target
surface / aperture bounds before allocating, as SET_SURFACE already does at
lines 223–228; alternatively catch `std::bad_alloc` around the graphics dispatch
and raise the sticky ERROR bit (STATUS bit 0) instead of crashing.

### KR232-05 — Low

- **Severity:** Low
- **Location:** `vm/kr232/src/decoder.cpp:92–113` (`compact_bracket`)
- **Title:** Compact opcode 22 (`ldbs r, [rb]+`) disassembles as a plain load

**Description.** Per ISA §6.1 the post-increment group is ops 19–23 (LD+, ST+,
LDBU+, LDBS+, STB+). `compact_bracket` lists cases 19, 20, 21, 23 but not 22:

```cpp
case 19:
case 20:
case 21:
case 23:
    return Bracket::PostIncrement;
```

Op 22 falls through to `default: return Bracket::Plain`, so `dis` and trace output
print `ldbs r, [rb]` for what the machine executes as `ldbs r, [rb]+` (the executor
table `kCompactMem` at `machine.cpp` index 15 marks op 22 post-increment). The
disassembly and the executed semantics disagree for one opcode. No test asserts the
bracket text for ops 19–23.

**Suggested action.** Add `case 22:` to the `PostIncrement` group and a decode test
covering the text of all five post-increment opcodes.

### KR232-06 — Low

- **Severity:** Low
- **Location:** `vm/kr232/src/machine.cpp:174–177` (`Machine::reset`)
- **Title:** Dead fallback branch re-assigns the value it already holds

**Description.**

```cpp
std::uint32_t entry = kResetWord + 4;
if (memory_.read32(kResetWord, entry) != Access::Ok) {
    entry = kResetWord + 4;  // an unloaded machine starts at the vector table
}
```

The failure branch re-assigns `entry` the value it already has (the read either
succeeded into `entry` or left it untouched at the default), so the branch is dead
code. Harmless, but it reads as if the default were different from the initializer.

**Suggested action.** Either drop the `if` (and keep the comment at the
initializer) or make the intent explicit, e.g. read into a temporary and assign on
success only.

### KR232-07 — Low

- **Severity:** Low
- **Location:** `vm/kr232/src/devices.cpp:42`
- **Title:** Stale comment: "eight populated pages", but the table lists nine

**Description.** Line 42 reads `// The eight populated pages and their ID words
(kr232-devices.md §3–§10).` while `kPageIds` (lines 43–53) has nine entries
(TMR1, BLK1, CON1, FBR1, KBD1, TERM, GPH1, SYS1, BLT1). The comment predates the
ninth page.

**Suggested action.** Update the comment to "nine populated pages" (or drop the
count).

### KR232-08 — Low

- **Severity:** Low
- **Location:** `vm/kr232/src/display.cpp:80–82`; related comment `vm/kr232/src/display.h:31–32`
- **Title:** Diagnostic advises `--display=headless`, which is not a valid option value

**Description.** When a window is requested on a null-only build, the thrown error
says `"use --display=headless"`. The family schema accepts only
`kDisplayValues{"auto","window","null"}` (`krcm/src/surface2/spec.cpp:30`), and
`app.cpp:175–176` maps the CLI value `null` to the internal
`DisplayBackend::Headless`. A user following the advice gets an unknown-value
error. The comment at `display.h:31–32` ("`--display=null`/`headless` selects it")
carries the same conflation of the internal enum name with the CLI value.

**Suggested action.** Change the message to `use --display=null` and reword the
header comment to name only the CLI spelling.

### KR232-09 — Low

- **Severity:** Low
- **Location:** `vm/kr232/src/app.cpp:179–181` and `:189–191` (`configure_vm`)
- **Title:** Unreachable fallback branches for `--display` and `--display-source`

**Description.** The schema validates `--display ∈ {auto, window, null}` and
`--display-source ∈ {auto, framebuffer, text}` before `configure_vm` runs, and all
valid values are handled explicitly, so the trailing `else` branches
(`else { ... Window; }` and `else { ... Auto; }`) can never be taken. Dead code
that suggests a fallback the contract does not allow.

**Suggested action.** Replace the `else` branches with an unreachable marker
(`KR_UNREACHABLE` / `assert`) or return a named host error, so a future schema
change fails loudly instead of being silently absorbed.

### KR232-10 — Low

- **Severity:** Low
- **Location:** `vm/kr232/tests/test_devices.cpp:295–404`; `vm/kr232/tests/test_decode.cpp:150–156`
- **Title:** Test gaps around the graphics copy ops and two decoder rules

**Description.** Skimming the suite found three uncovered behaviours, each of which
is where a finding above lives:

1. `test_devices.cpp` covers FILL_RECT clamping, invalid SET_SURFACE, FLIP, the
   UPLOAD happy path, and a reserved opcode — but never COPY_RECT (op 4) or
   COPY_RECT_STRIDED (op 9), the two ops with the validation problems in
   KR232-01/02/03.
2. The Rb=R0 rule for compact forms is tested only for NEG (`a_compact_unary_operand_must_name_r0`,
   test_decode.cpp:150–156); JMP (op 31) has the same rule and no test.
3. No test asserts the disassembly text of the post-increment bracket forms
   (ops 19–23), which is why KR232-05 went unnoticed.

**Suggested action.** Add the tests listed with KR232-01/02/03/05; the JMP Rb test
is a two-line addition next to the existing NEG case.

## Checked, no issues found

- `machine.cpp`: user-mode protection ranges and trap vector selection (4/8),
  16-byte trap frame layout and IRET restore, kernel-mode gate covering 0x73–0x77
  only (0x78 RDCYCLE / 0x79 SYSCALL correctly reachable in user mode), set_reg
  preservation of R0/R1 and hardware-owned I/K, division-by-zero illegal-operand
  trap, instruction-cache invalidation on code writes, exit-status pass-through.
- `decoder.cpp`: generic/normal form tables, F7/F8/FB extension lengths, F3 fp
  bit handling, branch-form condition extraction and disp9 sign extension, unary
  Rb=R0 rule for NEG/NOT **and JMP** (lines 390–401 — enforcement verified; the
  executor's lack of a redundant check is not a bug because every execution path
  goes through `decode()` and `!decoded.ok` traps to vector 2), reserved-byte
  rejection with `consumed = 0`.
- `memory.cpp`: row tiling arithmetic, 64-bit `contains()`, `validated_ram_size`
  throwing before allocation.
- `loader.cpp`: k232 container header validation (magic, version, kind, target,
  ABI, base ∈ {0, 0x08000000}), section bounds, CRC32, flag bit handling.
- `frame.cpp`: frame-hash bounds.
- `commands.cpp`: vm/dis/size/dbg dispatch and exit-code mapping (budget→124,
  trap→126, host error→125) consistent with cli-contract.
- `host_fs.cpp` / `host_fs.h`: sandbox rules (no absolute paths, no `..`,
  canonical-under-root, write refused under read-only), uint64 quota arithmetic.
- `input_encoding.cpp`: matches the keyboard device document (shift bit, `\n`/`\t`
  passthrough, non-printables skipped).
- `version.cpp`, `entry.cpp`: match the family version string; clean TU.
- `devices.cpp` beyond the graphics cases: SET_CLIP intersection, FILL_RECT
  clamping, DRAW_LINE int64 Bresenham arithmetic, SET_SURFACE validation
  (lines 223–228, sound), FLIP, terminal sync/output, aperture read/write,
  tick, `run_blitter` overlap handling, page-ID table and decode (width/alignment,
  240-page window).
- `display.cpp` / `display.h`: presenter wiring, backend selection, font-scale
  bounds, screenshot/headless resolution (apart from KR232-08).
- `adapter/kr232_adapter.cpp` (full read): memory-map constants, COM-port STATUS
  semantics, register/flag groups with K/I marked non-writable, unwind chain
  (frame-base pairing fix documented), stack window bounds, layout memory regions,
  container-only image loading, kernel+user image pairing and entry handoff in R2.
- `tools/check-vmcli-schema.mjs`: subset JSON-Schema validator fails loudly on
  unknown keywords; `tools/check-isa.mjs`: spec-table linter, sound as far as skimmed.
- `app.cpp` option wiring vs `krcm/src/surface2/spec.cpp`: every §4.4 family
  option kr232 implements is read; `--display`/`--display-source` enums match
  `kDisplayValues` / kr232 source values; `--symbols`, `--dump`, font-scale, and
  fs options all present; `--cycles` is absent from the family schema (grep of
  spec.cpp finds no "cycles"), so kr232 not reading it is consistent.

## gaps.md cross-check

- **G-006** (`--dump disassembly` on kr232): still fixed — implemented at
  `vm/kr232/src/vm_run.cpp:230–236` with the family dump shape, and a CMake test
  row exists. No action.
- **G-007** (stale register entry): the fix text refers to a shared
  `krcm::app::symbol::load_listing` that does not exist anywhere in the tree; both
  kr32 (`debug::load_fault_symbols`) and kr232 (`load_symbols` in vm_run.cpp) use
  private, near-identical parsers. The register entry is stale rather than the code
  regressed; kr232's behaviour matches the family. The kr232 parser lacks kr32's
  `end <= start` rejection and `frame=` parsing, but `label_for` guards with
  `address >= found->end`, so this is benign.
- **G-010** (`--cycles` table alignment): moot for the current surface — `--cycles`
  no longer appears in `krcm/src/surface2/spec.cpp` at all, so there is no kr232
  column to align. The register entry can be closed or re-scoped.
- **Newly observed, not in gaps.md:** the graphics-argument validation cluster
  (KR232-01, KR232-02, KR232-03, KR232-04) has no gap-register entry; none of the
  existing G-xxx items covers GPH1 COPY_RECT/UPLOAD bounds. The disassembly/
  execution mismatch (KR232-05) is likewise unregistered.

## Truncation note

10 findings reported; the 15-finding cap was not reached.