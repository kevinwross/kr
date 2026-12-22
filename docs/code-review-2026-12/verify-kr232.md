# Verification — code-review findings KR232-01 … KR232-10

| | |
|---|---|
| Date | 2026-12-22T15:02:26-08:00 |
| Verifier | agent `verify-kr232` (delegated by `lead`) |
| Original report | [`vm-kr232.md`](vm-kr232.md), written 2026-12-10 against commit `85f607e` |
| Re-verified against | HEAD `1cdb6b0aad6373c1991e728701f74961ca8228e6` (branch `main`; 156 commits since the review, 25 touching `vm/kr232/`) |
| Method | Read-only: source reads plus `git diff 85f607e..HEAD`. No builds, no tests run. |

`vm/kr232/` changed by +5560/−372 across 39 files since the review. Unchanged
files relevant here: `frame.cpp`, `display.cpp`, `display.h`, `memory.cpp`,
`host_fs.cpp`, `commands.cpp`, `entry.cpp`, `version.cpp`,
`input_encoding.cpp`.

## Verdicts

| Finding | Sev | Verdict | Line drift | Status change |
|---|---|---|---|---|
| KR232-01 UPLOAD bounds | Critical | **STILL VALID** | yes — case :273–302 → :273–309; check → :286–288; write → :300–305 | none |
| KR232-02 COPY_RECT_STRIDED | High | **STILL VALID** | none — :241–272, :246, :252, :255–262 identical | none |
| KR232-03 COPY_RECT self-copy | Medium | **STILL VALID** | code none (:167–184); spec :346 → :365 | none |
| KR232-04 uncaught bad_alloc | Medium | **STILL VALID** | none — :172, :252 identical | none |
| KR232-05 compact op 22 | Low | **STILL VALID** | yes — :92–113 → :99–120 | none |
| KR232-06 dead reset fallback | Low | **STILL VALID** | yes — :174–177 → :206–209 | none |
| KR232-07 stale page comment | Low | **STILL VALID** | none — :42, table :43–53 | none |
| KR232-08 `--display=headless` | Low | **STILL VALID** | none — all cited lines identical | none |
| KR232-09 unreachable else | Low | **STILL VALID** | none — app.cpp :179–181, :189–191 identical | none |
| KR232-10 test gaps | Low | **STILL VALID** | block shifted by the new test insertion; gaps unchanged | none |

**Counts: 10 STILL VALID · 0 FIXED · 0 PARTIAL · 0 NO LONGER APPLICABLE.**
No finding changed status. Three findings (01, 05, 06) drifted in line number;
the other seven sit on identical line numbers.

## Evidence

### KR232-01 — UPLOAD bounds (Critical) — STILL VALID

Case 10 is now `devices.cpp:273–309`. Both defects are present verbatim:

1. **32-bit stride check** — `devices.cpp:286`: `source_stride < w * 4u`.
   `w * 4u` is `uint32_t` and still wraps for `w ≥ 0x40000000`, so the
   `source_stride ≥ w*4` guarantee is still vacuous for wrapped `w`.
2. **Unchecked per-pixel write** — `devices.cpp:300–301`:
   `at = target_base + y * surface.stride + x * 4u`; `x * 4u` is still never
   validated against `surface.stride` or `kApertureSize`, and the byte writes at
   :302–305 go directly into `memory[at + byte]` with no bounds check. The only
   span check (:287–288, `target_base + h * surface.stride ≤ kApertureSize`)
   bounds the row span, not `x*4`. The loop still stops only when `ram.read32`
   leaves guest RAM (:296–299). With `kRamSize = 256 MiB` (`memory.h:53`) and
   `kApertureSize = 32 MiB` (`devices.h:96`), the original arithmetic holds:
   ~224 MiB of out-of-bounds writes before the read fails.

**The surface-relative change (commit `3750cb0`, the only code change to case 10
since the review) neither mitigates nor worsens either defect.** It replaced the
absolute `destination` with `target_base = surface.offset + destination`
(:284–285). That shifts the base address only: the guest still controls all five
arguments and the target surface, the per-pixel offset is still unvalidated, and
for the default front surface (offset 0, `devices.h:235`) with `destination = 0`
the geometry is identical to the old absolute semantics. The default back surface
(offset `0x1E0000`, `devices.h:236) makes the row-span check marginally stricter,
which does not affect the exploit path. The fix corrects a *semantics* bug
(UPLOAD landing in the front buffer instead of the back); it does not touch the
memory-safety defect. The sibling path, COPY_RECT_STRIDED (case 9), was not
touched at all. The suggested-action requirements from the original report
(64-bit `w*4`, per-pixel span validation, negative tests) all remain unmet.

### KR232-02 — COPY_RECT_STRIDED (High) — STILL VALID, no drift

Case 9 (`devices.cpp:241–272`) is byte-identical to the reviewed version — the
case-10 diff hunk starts at old line 276, after it. The 32-bit
`source_stride < w * 4u` check (:246), the unbounded
`pixels(w * h, 0)` allocation (:252), and the per-pixel unchecked
`memory[at]` reads (:255–262, source address never validated against
`kApertureSize`) are all unchanged. Destination writes still go through the
bounds-checked `put()` (:268; check at :122–124), as the original report noted.

### KR232-03 — COPY_RECT self-copy (Medium) — STILL VALID

Case 4 (`devices.cpp:167–184`) is unchanged: `g_args_[0]` (the source offset) is
still never read, and the write-back loop (:178–181) writes to
`g_args_[1] + x, g_args_[2] + y` — the source coordinates — so the copy is a
self-copy no-op. The spec still documents the unused argument:
`kr232-devices.md:365` (was :346; the document grew by 34 lines) still reads
`| 4 | COPY_RECT | source offset, x, y, w, h | copy within the target |`. No test
covers op 4 (see KR232-10).

### KR232-04 — uncaught bad_alloc (Medium) — STILL VALID

Allocation sites unchanged: `devices.cpp:172` (case 4) and `:252` (case 9), both
`pixels(w * h, 0)` with `w * h` up to ~2^64 elements. There is still no
`bad_alloc` handling on the device-write/step path: a search of `vm/kr232/src`
finds exactly one `try`/`catch` pair, at `vm_run.cpp:290–297`, and it wraps only
the `DisplayHost` construction — not `Machine::step` / `Devices::run_graphics`.
An allocation failure in either graphics case still terminates the VM.

Clarification requested by the lead: there is no file named `framehash.cpp`; the
frame-hash code is `vm/kr232/src/frame.cpp`, which is **unchanged** since
`85f607e` and is not a location for any of the ten findings. (The master index
`MASTER-CODE-REVIEW.md` carries different titles under KR232-03/04 than the
section report; the section report is authoritative for this verification.)

### KR232-05 — compact op 22 disassembled as Plain (Low) — STILL VALID, line drift

`compact_bracket` moved from :92–113 to `decoder.cpp:99–120` (the decoder diff
since the review only reformatted register/displacement/operand text to signed
hex; the function itself is untouched). The `PostIncrement` group still lists
only 19, 20, 21, 23 (:106–110); op 22 still falls to `default: return
Bracket::Plain` (:117–118). The executor still treats op 22 as post-increment:
`kCompactMem` index 8 (= op 22) is `{true, true, 1, 1}` at
`machine.cpp:172–177` (the original report's "index 15" was a miscount — the
array has 15 entries, indices 0–14 — but the substance holds). The ISA still
defines op 22 as `LDBS Ra, [Rb]+` (`kr232-isa.md:302`). The disassembly/execution
mismatch persists.

### KR232-06 — dead fallback in Machine::reset (Low) — STILL VALID, line drift

The branch moved from :174–177 to `machine.cpp:206–209`: `entry` is initialised
to `kResetWord + 4`, then the failure branch of `memory_.read32(kResetWord,
entry)` reassigns the same value. The +89-line machine.cpp diff (SYS 64 sleep,
24-byte trap frame at `kTrapFrameCell`, R12 replacing EFP) does not touch it;
the only addition inside `reset()` is `(void)memory_.write32(kTrapFrameCell, 0);`
at :211, after the PC assignment.

### KR232-07 — stale "eight populated pages" comment (Low) — STILL VALID, no drift

`devices.cpp:42` still reads "The eight populated pages…" while `kPageIds`
(:43–53) still holds nine entries (0, 1, 2, 3, 5, 6, 7, 8, 10 — BLT1 included).
The devices.cpp diff does not reach this region.

### KR232-08 — `--display=headless` diagnostic vs. schema (Low) — STILL VALID, no drift

All cited lines are unchanged: `display.cpp:80–82` still throws "use
`--display=headless`" (display.cpp is not in the diff at all); `display.h:31–32`
still says "`--display=null`/`headless` selects it"; the CLI schema still rejects
`headless` — `kDisplayValues = {"auto", "window", "null"}` at
`krcm/src/surface2/spec.cpp:30`, used for `--display` at :142. A guest/operator
following the diagnostic gets "unknown value" from the schema instead.

### KR232-09 — unreachable else branches in configure_vm (Low) — STILL VALID, no drift

`app.cpp:179–181` (`--display` else → Window) and :189–191 (`--display-source`
else → Auto) are byte-identical; the only app.cpp change since the review is
`options.target_locked = true;` at :251, in the debugger-options block after
`configure_vm`. Both options remain schema-constrained
(`spec.cpp:142`, :145–149), so the else branches are still unreachable from
valid CLI input.

### KR232-10 — test gaps (Low) — STILL VALID

All three cited gaps remain open:

1. **No COPY_RECT / COPY_RECT_STRIDED tests** — `test_devices.cpp` contains no
   `submit(devices, 4, …)` or `submit(devices, 9, …)` anywhere; the graphics
   block (fill_rect :322, upload :381) is unchanged apart from the insertion
   below.
2. **No JMP Rb=R0 test** — `test_decode.cpp:150–156`
   (`a_compact_unary_operand_must_name_r0`, the NEG case) is still the only R0
   rule test; nothing exercises JMP's interaction with the rule.
3. **No post-increment bracket-text test** — the new `test_decode.cpp` additions
   (+47 lines) are signed-hex displacement tests and IRET trap-frame updates; no
   assertion covers the disassembled text of ops 19–23.

New since the review: `upload_zero_destination_targets_the_current_back_surface`
(`test_devices.cpp:394–406`, from `3750cb0`) — a happy-path test of the new
surface-relative UPLOAD semantics. It exercises none of the three gaps (no
bounds, no wrapped-`w`, no sticky-ERROR assertion), so the finding stands as
written.

## Notes

- The original report's "Newly observed" section (vm-kr232.md:337–340) records
  that the graphics-validation cluster (KR232-01…04) and KR232-05 have no
  `gaps.md` entry. That is still true; nothing in the 156 commits added one.
- No finding was fixed, partially fixed, or invalidated by the 156 commits. The
  only code change to any cited location is the case-10 UPLOAD rework
  (`3750cb0`), which is orthogonal to the KR232-01 defect as shown above.