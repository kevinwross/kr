# Code review: vm/kr216

Date: 2026-12-10T11:26:22-08:00
Reviewer: review-kr216 (read-only review; no builds run)

Scope: `vm/kr216/src/` (including `src/adapter/`), `vm/kr216/include/kr216/`,
`vm/kr216/tools/kr216-bench/`, `vm/kr216/src216/` (confirmed guest C code, not a stale
duplicate of `src/`), with `vm/kr216/tests/` skimmed for coverage. Normative references:
`vm/kr216/kr216-isa.md` and the authoritative surface-2 spec
`krcm/src/surface2/spec.cpp`. Items already listed in `gaps.md` are referenced, not
re-reported. The legacy `krcm/include/krcm/vmcli/spec.h` surface (including its stale
"kr216 has none" comment for --trace/--stats at spec.h:493) is krcm territory and out of
scope; kr216 legitimately implements --trace/--stats per surface-2 spec.cpp:96–110.

## Overall impression

The kr216 VM host is in good shape: image parsing is defensively written (CRC, bounds,
string-table checks), the floating-point unit and trap machinery match the ISA closely,
error paths are consistent, and the test suite is broad (16 test binaries covering
decode length maps, traps, FP, frames, display, fuzzing, and an end-to-end guest file-I/O
run). Exit-code mapping, option diagnostics, font-scale defaults, and --watch-page
semantics are uniform with kr32 through shared krcm code. The most serious issues are the
MMIO conformance gaps already recorded in the kr216-impl.md:406 audit (reset-resume PC,
register aliasing, timer reads) — all independently confirmed still present — plus one
new finding: the image loader does not validate nobits section sizes, so a crafted image
can overflow the bounds check and hang the host in a ~4-billion-iteration load loop.
Instruction-execution helpers in machine.cpp ranges not read line-by-line (340–535,
714–885, 999–1240) were spot-checked via the trap-window and range-validation code paths
and the test suite. Ten findings, below the 15 cap: 1 High, 3 Medium, 6 Low.

## Findings

### KR216-01 — High — Write to reset register 0xFF22 resumes at the wrong PC

Location: `vm/kr216/src/machine.cpp:49–68` (reset), step loop in the same file
Severity: High

`Machine::reset()` loads the reset vector but clears the PC-tracking flag:

```cpp
pc_set_ = false;                                  // machine.cpp:55
state_.r[14] = read_memory_word(0x0100);           // machine.cpp:63
state_.r[15] = 0xFEF0;                             // machine.cpp:64
```

The execution loop tracks the PC in `current_pc_` and, because `pc_set_` is false after
reset, writes `current_pc_ + instruction_length` back over `r[14]` — so a guest that
writes 0xFF22 (ISA §14: write → reset, PC = word at 0x0100) restarts with fresh
registers/stack but continues at the instruction after the 0xFF22 write. The guest
cannot detect this: no trap, no error. This breaks a documented machine operation that a
reboot path would legitimately use. Already recorded in the kr216-impl.md:406 audit
("0xFF22 resumes at the wrong PC"); independently confirmed still present, no fix entry
since.

Suggested action: fix per the audit's approval gate — after a device-initiated reset,
re-seed `current_pc_` from the reset vector (or set `pc_set_` consistently) so execution
resumes at 0x0100's word; add a test that writes 0xFF22 and asserts PC == reset vector.

### KR216-02 — Medium — MMIO odd/unlisted addresses alias instead of trapping; 16-bit accesses are split

Location: `vm/kr216/src/machine.cpp:248–327` (MMIO read/write dispatch)
Severity: Medium

The dispatch masks with `reg = address & 0xFFFE`, so odd addresses and unlisted even
addresses in the I/O window silently alias to the nearest even register instead of
trapping. ISA §14 (kr216-isa.md): "An access in 0xFF00–0xFF7F to an address not listed
here raises an address-error trap (vector 4)." Confirmed behaviors: a read of 0xFF03
aliases to IN and consumes a console input byte; a write to 0xFF21 aliases to 0xFF20 and
halts the machine; a write to 0xFF23 aliases to 0xFF22 and resets it; a 16-bit store to
OUT (0xFF00) is split into byte accesses and the odd byte (0xFF01, aliasing back to OUT)
emits NUL instead of the high byte. Related to the recorded audit item "16-bit MMIO is
split into byte accesses" (kr216-impl.md:406); the aliasing itself is confirmed present.
Legitimate programs are unaffected (they use listed registers), but errant guest code
gets silent side effects — halts, resets, lost input — instead of a clean trap, which
matters on a teaching machine.

Suggested action: trap (vector 4) on any access in 0xFF00–0xFF7F whose address is not a
listed register per ISA §14, and decide the documented semantics for 16-bit MMIO accesses
(the audit gate covers this); add machine_test cases for 0xFF03/0xFF21/0xFF23 and a word
store to 0xFF00.

### KR216-03 — Medium — Image loader does not validate nobits section size; bounds check overflows and load loop runs ~4 billion iterations

Location: `vm/kr216/src/image.cpp:131` (bounds check), `vm/kr216/src/image.cpp:167–178` (load)
Severity: Medium

```cpp
const std::uint32_t end = start + section.size;   // image.cpp:131
```

For progbits sections the payload is bounds-checked against the file with uint64
arithmetic (safe). For nobits sections `size` is never validated against anything, and
`start + section.size` is computed in uint32: a crafted header with e.g. size 0xFFFFFFFF
wraps `end` to 0x1FF, which passes the usable-window check. `load()` then iterates
`section.size` (~4.3e9) times writing wrapped uint16 addresses — a hang (denial of
service) on a malformed image, with writes landing at wrapped addresses inside the
64 KiB memory. The VM runs student/CI-supplied images, so the parser should reject this
cleanly. No existing test covers it (`image_test.cpp` has only "nobits section is
zeroed" at line 150).

Suggested action: validate nobits size before the window check (e.g. reject any nobits
section whose size exceeds the addressable window, or compute `end` in uint64 and require
`end <= kLastUsable`), and add an image_test case with a huge-nobits header.

### KR216-04 — Medium — SYS write/read/debug_write commit a partial transfer before trapping instead of returning a negative R2

Location: `vm/kr216/src/machine.cpp:545–654` (do_sys, calls 1/2/4); same family in
`vm/kr216/src/host_fs.cpp` read path
Severity: Medium

ISA §13 (kr216-isa.md:726): "A failed call returns a negative value in R2." The write
(1), read (2), and debug_write (4) handlers validate the guest buffer byte-by-byte during
the transfer; on hitting an invalid address they have already committed the valid prefix
to the console/file and then raise an AddressError trap without setting R2 negative. A
guest trap handler that retries the call duplicates the committed prefix. SYS 6 (memory
hypercall) shows the correct pattern in the same function — it validates the whole range
before mutating anything (`machine.cpp:608–633`: "guest_range_valid's own contract").
Error-path-only impact; valid-buffer calls are unaffected.

Suggested action: pre-validate the full guest range for calls 1/2/4 (as SYS 6 does) and
return the ISA's negative value in R2 on failure, or document the trap behavior as an
intended deviation in kr216-isa.md; add a traps_test case asserting R2 on a bad-buffer
write.

### KR216-05 — Low — Timer counter increments unconditionally; 0xFF14 enable bit ignored

Location: `vm/kr216/src/machine.cpp:885–917` (step loop)
Severity: Low

The step loop does `++timer_counter_` every instruction regardless of the control
register. ISA §14: 0xFF14 bit 0 enables the timer (bit 1 enables its interrupt). A guest
that clears the enable bit still gets compare interrupts/counter effects. Not in the
kr216-impl.md:406 audit list as far as recorded; observed in this review.

Suggested action: gate `++timer_counter_` on control bit 0 (and confirm bit 1 gates the
interrupt request); add a modes/machine test.

### KR216-06 — Low — Timer compare/control reads return stored values; ISA says reads return 0

Location: `vm/kr216/src/machine.cpp:270–271`
Severity: Low

ISA §14 (kr216-isa.md:815): "Reads of OUT, the timer control and compare, or the
halt/reset registers return 0." The dispatch returns the stored compare/control values
instead. Recorded in the kr216-impl.md:406 audit ("timer reads ... differ from the ISA");
confirmed still present.

Suggested action: return 0 for reads of 0xFF10/0xFF12/0xFF14/0xFF20/0xFF22 per §14 (or
amend the ISA if storing is the intended design), with a test.

### KR216-07 — Low — Unreachable "headless" --display alias; dead fallbacks differ across the family

Location: `vm/kr216/src/app.cpp:189–195`
Severity: Low

```cpp
if (display.value == "null" || display.value == "headless") {
```

The surface-2 enum for --display is `{"auto","window","null"}`
(`krcm/src/surface2/spec.cpp:30`) and is enforced before VM code runs: `krcm::app` calls
`surface2::parse(*vm, args)` (`krcm/src/app/app.cpp:128`), which rejects other values with
"invalid value for '--display' ... expected one of" (`krcm/src/surface2/parse.cpp:241`).
So the `== "headless"` alias and the `else → Auto` fallback (app.cpp:194) are both
unreachable. Harmless, but misleading, and the family's dead code is inconsistent:
kr32's equivalent unreachable fallback maps unknown → Window
(`vm/kr32/src/app.cpp:198–200`) while kr216's maps unknown → Auto.

Suggested action: drop the "headless" comparison and align (or drop) the dead fallback in
both VMs so the live paths are the only ones readers see.

### KR216-08 — Low — Stale "surface 1 grammar (ADR 0074)" comment

Location: `vm/kr216/src/vm_run.cpp:5`
Severity: Low

```cpp
// test harness checks. The command line is the family's `krvm surface 1` grammar (ADR 0074,
```

The CLI is now surface 2, specified authoritatively in `krcm/src/surface2/spec.cpp`; the
comment names the legacy surface. Documentation drift only. (The ADR 0074 reference in
`display_session.h:17` is about the presenter design and is not stale.)

Suggested action: update the comment to reference the surface-2 spec.

### KR216-09 — Low — load_symbols uses strtoul without ERANGE or address-space validation

Location: `vm/kr216/src/vm_run.cpp:107,112`
Severity: Low

`std::strtoul(numbers, &parsed, 0)` / `strtoul(end_text, &parsed, 0)` never check errno
for ERANGE, and parsed values are not validated against the 16-bit kr216 address space;
an out-of-range symbol file silently clamps and produces misleading symbol bounds in the
trap dump. Minor diagnostic-quality issue.

Suggested action: check errno/ERANGE and reject values > 0xFFFF with a diagnostic.

### KR216-10 — Low — src216/README.md references the frozen krcompiler tree

Location: `vm/kr216/src216/README.md:27,47`
Severity: Low

The README directs readers to `../../krcompiler/targets/kr216/` and
`../../krcompiler/examples/tictactoe.cpp`. Per root AGENTS.md the five superseded
repositories are frozen reference and "this tree neither builds nor reads them"; the
in-tree equivalents live under `krc/`. Stale documentation.

Suggested action: repoint the README at the in-tree runtime/examples paths.

## Checked, no issues found

- `image.cpp` progbits path: header/CRC/bounds checks thorough; payload validated with
  uint64 `offset + size <= file size`; `string_at` is memchr-bounded; overlap check
  correct. (Only the nobits size path is defective — KR216-03.)
- `encoding.cpp`: `classify()` first-byte map and `minimum_length` table match ISA §3.1,
  including F2 as reserved.
- `decode.cpp`: short/register/compact/normal/generic/FP decode tables spot-checked
  against the ISA; `mask_is_legal` (lines 102–106) and the F0-class table (lines 435–474)
  are coherent; the case 25/26 entries at lines 262–271 and 453–458 are live table
  entries, not dead code.
- `disasm.cpp`: operand formatting, signed/hex rendering, Bcc/Setcc special-casing —
  clean.
- `machine.cpp` FPU (`execute_fp`, lines 1258–1388): F2i/F2u truncation with isfinite and
  range checks raising IllegalOperand; Fcmp flag semantics; Fpush/Fpop 8-byte stack
  operations; I2f sign extension — all correct.
- `machine.cpp` range validation: `guest_range_valid` (lines 700–705) uses uint32
  arithmetic (no wrap) and enforces the 0x0100–0xFEFF data window; trap-window checks at
  lines 138–151 match ISA §2.3; SYS 6 validates length==12 and range before mutation
  (lines 608–633).
- `vm_run.cpp` trap reporting: interrupted-SP cascade handling (lines 664–672) is correct;
  the trailing `return status(StopKind::Trap)` at line 707 is a defensive unreachable
  return after an exhaustive switch — idiomatic, not a defect.
- `host_fs.cpp`: open mode build with create/truncate fallback; `read_guest_string` caps
  at 0x1000; write() checks quota before buffering. The seek position truncation to
  uint16 (line 238) is ISA-inherent (R2 is 16-bit per §13.1) — not reported as a bug.
- `trace.cpp`: tail ring buffer, SP-lost heuristic, leave/RET detection — clean.
- `display_session.cpp`: presenter lifecycle sound; `window_policy_` is always set when
  `valid()` is true; pump() null-safety holds.
- `src/adapter/kr216_adapter.cpp` (945 lines): `valid_debug_range` (122–127) correctly
  excludes the null page and reserved window; `disassemble` (512–563) bounds byte reads
  at 0x10000; `unwind_with` caps the frame chain at 64; `Kr216ComPort` consumes each
  output byte exactly once and mirrors RX_READY honestly; R11 writes masked with
  kFlagMask (0x3F). Clean.
- `tools/kr216-bench/main.cpp`: decode fallback advances 1 byte on failure; density gate
  and exit codes sane. Clean.
- Exit codes uniform via shared krcm: `krcm/src/app/app.cpp:77–87` maps Clean → guest
  exit code, Budget → 124, Trap → 126, HostError → 125; the commands.h "status 125"
  comment is accurate (an earlier suspicion was disproved).
- `--watch-page` masking is uniform, not silent truncation: kr216 `& 0xF000u`
  (`app.cpp:144`) equals kr32 `& ~0xFFFu` (`vm/kr32/src/app.cpp:142`) at each address
  width — both compute the 4 KiB page base.
- `--display-font-scale`: default `kDefaultFontScale = 130`
  (`krcm/include/krcm/presenter/content.h:81`) matches the surface-2 spec default "130"
  (spec.cpp:155); range 50–200 validated (app.cpp:200–207).
- `src216/` is guest C code compiled by `krc --target=kr216` (README explains the split)
  — not a stale duplicate of `src/`. Only issue: stale paths (KR216-10).
- `entry.cpp`: trivial TU, `main()` delegated to `krcm::app_entry` — clean.

## Test coverage gaps observed

- No test for odd/unlisted MMIO addresses (the aliasing in KR216-02 is untested;
  machine_test covers listed registers only).
- No test for reset via a 0xFF22 write (KR216-01).
- `image_test.cpp` lacks a huge-nobits / overflow-size case (KR216-03).
- No test for the timer enable bit (KR216-05) or the ISA's timer-read-zeros semantics
  (KR216-06).
- Otherwise coverage is broad and current: 16 test binaries (app, canonical, disasm,
  display, fp, frames, fuzz, host_fs, image, length_map, machine, modes, presenter,
  trace_stats, traps, vector) plus `guest_file_io.c` end-to-end via
  `RunGuestFileIo.cmake`.

## gaps.md items

Per instructions, items already listed in `gaps.md` are not re-reported. G-021 (deferred
guest stdio / filesystem syscalls beyond §13.1's 35–39, and the missing C stdio layer)
remains visibly open and consistent with the implementation: `host_fs.cpp` implements
exactly open/close/read/write/seek, with unlink/rename/stat absent as documented. No new
gaps.md-worthy items were observed beyond the findings above.