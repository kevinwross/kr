# Verification — code-review findings KR216-01 … KR216-10

| | |
|---|---|
| Date | 2026-12-22T14:59:54-08:00 |
| Verifier | agent `verify-kr216` (delegated by `lead`) |
| Original report | [`vm-kr216.md`](vm-kr216.md), written 2026-12-10 against commit `85f607e` |
| Re-verified against | HEAD `1cdb6b0aad6373c1991e728701f74961ca8228e6` (branch `main`; 156 commits since the review, 17 touching `vm/kr216/`) |
| Method | Read-only: source reads plus `git diff 85f607e..HEAD` and `git show 85f607e:<file>` for byte-identity checks. No builds, no tests run. |

`vm/kr216/` changed by +3333/−93 across 18 files since the review; the bulk is
documentation (`docs/KR216ProgrammersReference.md`, +2752) and the heap / SYS-64
sleep / display-viewport work (`machine.cpp` +69, `machine_test.cpp` +100,
`machine.h` +8, `kr216-isa.md` +20, `kr216-impl.md` +15, `src216/README.md` ±8,
`app.cpp` +1, `disasm.cpp` ±39, adapter ±39, plus build/test wiring). Files
relevant to the findings that did **not** change: `src/image.cpp`,
`src/vm_run.cpp`, `src/host_fs.cpp`, `tests/image_test.cpp`,
`tests/traps_test.cpp`. The only new tests (`test_sleep()` in `machine_test.cpp`)
exercise SYS 64, not any finding.

Numbering note: this file follows the section report's numbering.
`MASTER-CODE-REVIEW.md`:133–142 renumbers the three Low findings (master
08/09/10 = section 09/10/08) and cites `vm/kr216/src/app/vm_run.cpp` for both
vm_run.cpp findings — a path that does not exist; the actual file is
`vm/kr216/src/vm_run.cpp`.

## Verdicts

| Finding | Sev | Verdict | Line drift | Status change |
|---|---|---|---|---|
| KR216-01 0xFF22 reset write wrong PC | High | **STILL VALID** | yes — reset :49–68 → :81–100; writeback :910 → :979 | none |
| KR216-02 MMIO aliasing; 16-bit split | Medium | **STILL VALID** | yes — dispatch :248–327 → :280–359; split :208–212 | none |
| KR216-03 nobits size unvalidated | Medium | **STILL VALID** | none — image.cpp unchanged (:131, :169–173) | none |
| KR216-04 SYS 1/2/4 partial transfers | Medium | **STILL VALID** | yes — do_sys :545–654 → :577–704; calls → :584–595, :596–611, :633–643 | none |
| KR216-05 timer enable bit ignored | Medium | **STILL VALID** | yes — step loop :885–917 → :948–986; counter :983 | none |
| KR216-06 timer reads vs ISA zeros | Low | **STILL VALID** | yes — :270–271 → :301–303; ISA :815 → :830 | none |
| KR216-07 unreachable "headless" alias | Low | **STILL VALID** | none — app.cpp:189–195 identical | none |
| KR216-08 stale surface-1 comment | Low | **STILL VALID** | none — vm_run.cpp:5–6 identical | none |
| KR216-09 strtoul without ERANGE | Low | **STILL VALID** | none — vm_run.cpp:107, :112 identical | none |
| KR216-10 README stale krcompiler paths | Low | **STILL VALID** | partial — :27 identical; :47 → :51 | none |

**Counts: 10 STILL VALID · 0 FIXED · 0 PARTIAL · 0 NO LONGER APPLICABLE.**
No finding changed status. Six findings (01, 02, 04, 05, 06, 10) drifted in line
number only — the cited code is unchanged; four (03, 07, 08, 09) sit on identical
line numbers.

## Evidence

### KR216-01 — 0xFF22 reset write resumes at the wrong PC (High) — STILL VALID

`reset()` is now `machine.cpp`:81–100, byte-identical to 85f607e (no diff hunks in
the region; confirmed via `git show`). It still zeroes `current_pc_`/`current_length_`
(:85–86) and clears `pc_set_` (:87) before loading the reset vector
`state_.r[14] = read_memory_word(0x0100)` (:95) — exactly the code the report quoted
at old :55/:63/:64. The kSystemReset write still calls `reset()` (:328–330). When the
call returns, `execute_one`'s writeback `if (!pc_set_) state_.r[14] = current_pc_ +
current_length_` (:979, old :910) runs with both trackers zeroed, overwriting the
freshly loaded reset vector with 0 — the next fetch begins at 0x0000, which
`read8_impl` rejects (null page, :176), so the machine takes an address-error trap
instead of resuming at word 0x0100. (The report's phrasing "continues at the
instruction after the 0xFF22 write" describes the same defect — stale PC tracking
overwriting r[14]; the code-accurate outcome at HEAD is a 0 writeback and a trap at
PC 0.) The documented ISA §14 operation (kr216-isa.md:825) is still broken silently.
No regression test was added; the report's coverage gap stands.

### KR216-02 — MMIO odd/unlisted addresses alias; 16-bit accesses split (Medium) — STILL VALID

The MMIO dispatch is byte-identical to 85f607e. `read_io8_impl`/`write_io8_impl`
still mask with `& 0xFFFE` (:343, :350), so odd addresses alias to the even register
below: reading 0xFF03 aliases console IN and consumes an input byte (:286–293),
writing 0xFF21 halts the machine (:325–327), and 0xFF23 resets it (:328–330).
`write16_impl` still splits word stores into two `write8_impl` calls (:208–212), so
a 16-bit store to OUT (0xFF00) emits the low byte and then writes the odd alias
0xFF01, which RMWs the same OUT register and emits a NUL (`write_io8_impl` :349–359
→ `write_io16_impl` console_put :316–318). The ISA requirement the report quotes is
unchanged: kr216-isa.md:813–814 ("An access in `0xFF00`–`0xFF7F` to an address not
listed here raises an address-error trap (vector 4)"), register table :816–828.
Precision note: unlisted *even* addresses actually hit the default case and trap
(:309–310, :334–335) — that half of the finding's description was already imprecise
at 85f607e; the odd-address aliasing and the byte-splitting, which are the operative
defects, are unchanged.

### KR216-03 — nobits section size unvalidated (Medium) — STILL VALID

`src/image.cpp` is not in the 85f607e..HEAD diff; the cited lines are identical.
:131 still computes `end = start + section.size` in uint32, which wraps past 0x10000
for a crafted size, defeating the bounds check for such a section. The nobits
zero-fill loop (:169–173) still runs `section.size` iterations (up to 2^32−1) with
only a uint16 cast truncating each `write_memory` address, so a crafted image still
hangs the host in a ~4-billion-iteration load; the nobits payload is still excluded
from the file-size check (`if (!section.nobits())` at :114 guards it).
`tests/image_test.cpp` is unchanged — still no overflow-size case.

### KR216-04 — SYS 1/2/4 commit partial transfers before trapping (Medium) — STILL VALID

`do_sys` is now :577–704 (was :545–654). All three handlers are textually unchanged
and still commit before a fault: SYS 1 (:584–595) console_puts each byte (:591) until
`read8` faults and returns false (:590), with `reg_write(2, written)` (:593) skipped
on the failure path; SYS 2 (:596–611) `write8`s guest memory (:605) until it faults;
SYS 4 (:633–643) appends to `debug_output_` (:639) until `read8` faults. None
validates the guest range first, and none returns a negative R2. The ISA §13 contract
is unchanged (kr216-isa.md:727: "A failed call returns a negative value in R2"), and
`host_fs.cpp` — the report's "same family" read path — is also unchanged. The
suggested fix pattern already exists in the same switch: SYS 6 (:647–696) validates
its block and ranges with `guest_range_valid` (:657, :681–682) before touching guest
memory — but calls 1/2/4 never got that discipline. `tests/traps_test.cpp` unchanged;
no partial-transfer test added.

### KR216-05 — timer enable bit 0xFF14 ignored (Medium) — STILL VALID

The step loop is now `execute_one` :948–986 (was :885–917). `++timer_counter_` (:983)
is still gated only by `reason_ == StopReason::Running` (:982) — never by the control
register. `timer_control_` is still only zeroed in reset (:92), stored on a 0xFF14
write (:324), and returned on a read (:303); nothing consults it to gate the counter
or raise an interrupt. ISA §14 still documents the bit (kr216-isa.md:823: "control:
bit 0 enable, bit 1 interrupt enable"). The new machine_test.cpp lines (+100) are a
`test_sleep()` for SYS 64; no timer-enable test was added.

### KR216-06 — timer reads return stored values vs ISA "return 0" (Low) — STILL VALID

`read_io16_impl`'s timer cases are unchanged (old :270–271 → now :301–303):
kTimerCounter returns `timer_counter_` (:301), kTimerCompare returns `timer_compare_`
(:302), kTimerControl returns `timer_control_` (:303). ISA §14 still requires zeros
for the control and compare reads (kr216-isa.md:830, old :815: "Reads of `OUT`, the
timer control and compare, or the halt/reset registers return 0"). OUT, halt and
reset reads already return 0 (:282–284, :304–305), so the deviation is confined to
the timer registers, exactly as reported. No test added.

### KR216-07 — unreachable "headless" --display alias (Low) — STILL VALID

`src/app.cpp` gained one unrelated line (`options.target_locked = true;` at :245,
debugger embed options). app.cpp:189–195 is identical: `display.value == "headless"`
still maps to `DisplayMode::Headless` (:189–190) with no diagnostic, and the else
branch still maps any other value to `DisplayMode::Auto` (:193–195). The
family-inconsistency the report describes stands.

### KR216-08 — stale "surface 1 grammar (ADR 0074)" comment (Low) — STILL VALID

`src/vm_run.cpp` is not in the diff. The comment at :5–6 still reads "The command
line is the family's `krvm surface 1` grammar (ADR 0074, (superseded by ADR
0081](docs/adr/0081-unified-cli-surface-2.md); (surface 2)." — verbatim what the
report quoted: stale and self-contradictory, as described.

### KR216-09 — strtoul without ERANGE check (Low) — STILL VALID

`src/vm_run.cpp` is not in the diff. Both `std::strtoul` calls are identical: :107
(start) and :112 (end) — no `errno`/`ERANGE` check, and the results truncate to
uint16 at :117–118. A symbol file with an out-of-range address still produces a
silently wrapped symbol range.

### KR216-10 — src216/README.md stale krcompiler paths (Low) — STILL VALID

`src216/README.md` changed by ±8 lines, but only in the build-section paragraph
(old :33–40 → new :33–44); both krcompiler references survive: :27 is unchanged
("`../../krcompiler/targets/kr216/` (D32)") and the tictactoe reference moved :47 →
:51 ("`../../krcompiler/examples/tictactoe.cpp`"). Per AGENTS.md the krcompiler
repository is frozen reference-only and this tree neither builds nor reads it, so
both paths remain stale as reported.

## Cross-checks

- **No fix entries**: `kr216-impl.md` +15 lines are changelog entries dated
  2026-12-13…15 (shared heap, SYS 64 sleep, display viewports, catalog workflow);
  the kr216-impl.md:406 audit the report cites is untouched.
- **machine.h +8** is the SYS 64 debugger seam (`SleepHandler`,
  `set_sleep_handler`, `sleep_handler_` member) plus `<utility>` — no change to
  reset/MMIO/PC-tracking declarations.
- The remaining churn (README.md, kr216-display.md, disasm.cpp, adapter,
  BuildGuestProgram.cmake, RunGuestFileIo.cmake, display_test.cpp,
  src216/display.c, examples) touches no finding location.
- **Master-index discrepancy**: `MASTER-CODE-REVIEW.md`:133–142 numbers the strtoul
  finding KR216-08, the README finding KR216-09, and the comment finding KR216-10 —
  a rotation of the section report's 08/09/10 — and cites the nonexistent path
  `vm/kr216/src/app/vm_run.cpp` for both vm_run.cpp findings. This file follows the
  section report's numbering per the task.