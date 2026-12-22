# KR32 finding re-verification (2026-12-22)

Verified: 2026-12-22T15:06:00-08:00
Scope: KR32-01 … KR32-14 from [`vm-kr32.md`](vm-kr32.md) (review baseline `85f607e`,
2026-12-10) re-checked against HEAD `1cdb6b0aad6373c1991e728701f74961ca8228e6`
(156 commits later). Read-only verification: no source, build, or existing report
files were modified; no builds or tests were run.

## Verdicts

| ID | Sev | Verdict | Current location |
|----|-----|---------|------------------|
| KR32-01 | High | STILL VALID (line drift) | `src/vm/host.cpp:259`, `:287` |
| KR32-02 | Medium | STILL VALID (identical) | `src/core/machine.cpp:268-309`, `:311-325` |
| KR32-03 | Medium | STILL VALID (identical) | `src/container/container.cpp:33-43`, `:289-296`, `:316` |
| KR32-04 | Medium | STILL VALID (identical) | `src/container/container.cpp:388-413` |
| KR32-05 | Medium | STILL VALID (identical) | `src/core/devices.cpp:1015`, `:1233-1252`, `:1288-1318` |
| KR32-06 | Medium | STILL VALID (identical) | `src/app.cpp:191-201`, `:202-205`, `:237-245` |
| KR32-07 | Medium | STILL VALID (identical) | `src/vm_run.cpp:512-514` |
| KR32-08 | Medium | STILL VALID (identical) | `src/core/devices.cpp:124-146`; `src/core/machine.cpp:346-354` |
| KR32-09 | Medium | STILL VALID (identical) | `src/core/machine.cpp:597-657`, `:659-681`, `:759-772` |
| KR32-10 | Low | STILL VALID (identical) | `src/core/machine.cpp:1089-1094`, `:1156-1168` |
| KR32-11 | Low | STILL VALID (identical*) | `src/vm_run.cpp:37-43`, `:61`, `:109-118`, `:161`, `:420-436` |
| KR32-12 | Low | STILL VALID (line drift) | `src/vm/host.cpp:491-508`, `:392-403`; `src/debug/debug.cpp:417-436` |
| KR32-13 | Low | STILL VALID (identical*) | `src/commands.cpp:34`; `src/container/container.cpp:229` |
| KR32-14 | Low | STILL VALID (line drift) | `src/adapter/kr32_adapter.cpp:1505`, `:1806`, `:1871`, `:2011` |

Tally: **14 STILL VALID** (11 at identical lines, 3 with line drift), **0 fixed,
0 partial, 0 no-longer-applicable**. Scoreboard unchanged: 0 Critical, 1 High,
8 Medium, 5 Low.

\* File unchanged since baseline; a few original citations were approximate ranges
(see per-finding notes).

## Why the files behave this way

`git diff --stat 85f607e..HEAD` shows zero diff for the six files that carry most
findings: `src/core/machine.cpp`, `src/core/devices.cpp`,
`src/container/container.cpp`, `src/commands.cpp`, `src/vm_run.cpp`,
`src/core/encoding.cpp`. Findings citing those are verbatim-valid. The changed
kr32 sources are `src/adapter/kr32_adapter.cpp` (+887), `src/vm/host.cpp` (+42),
`src/debug/debug.cpp` (+6), `src/dis/disassembler.cpp` (operand formatting only),
`src/app.cpp` (+1, unrelated `options.target_locked = true;` at ~:271), plus
headers, docs, guest code and tests.

## Per-finding evidence (current HEAD)

**KR32-01 (High) — guest-controlled `std::vector<char> buffer(count)`.**
`Host::read` now at `host.cpp:249-271`, `Host::write` at `:273-304`; the
unvalidated `std::vector<char> buffer(count)` is at **`:259` and `:287`** (was
`:228`/`:256`). The `range_overflows` helper added for the bulk syscalls is still
used only at `:769`/`:783` (MemCopy/MemFill), never on the Read/Write paths.
Line drift only; defect identical.

**KR32-02 (Med) — byte/halfword MMIO full-word RMW side effects.** machine.cpp
unchanged. `read_physical8` (`:268-287`) and `write_physical8` (`:289-309`) dispatch
device accesses as full-word `devices_->read32/write32` RMW (`:272`, `:293-298`);
`read/write_physical16` (`:311-325`) stack byte accesses, so one halfword device
write performs two full-word RMWs. Original cited `:268-309`/`:346-354`; still exact.

**KR32-03 (Med) — container reader reserves before validating.** container.cpp
unchanged. Unchecked `get16`/`get32` at `:33-43` (original citation exact);
`table_size` guard at `:289-296` computes `count*entry_size` in `size_t` (wraps on
32-bit hosts); `image.sections.reserve(section_count)` at `:316` before the
validating loop (`:317-341`); same pattern for symbols (`:343`) and relocations
(`:364`).

**KR32-04 (Med) — `load_into` does not validate section addresses.** Unchanged;
`load_into` at `:388-413` (original cited `:389-413`, off by one) still passes each
Alloc section's own `address` to `machine.zero_memory`/`machine.load_image`
(`:400`, `:407`) with no base/RAM-window/ROM check.

**KR32-05 (Med) — graphics uint32 overflow, signed-overflow UB, wrapped text
origins.** devices.cpp unchanged. `SetSurface` `stride < width * 4U` at `:1015`
(also `:1191` for the source surface); `draw_line` at `:1233` with
`std::abs(x1 - x0)`/`std::abs(y1 - y0)` at `:1251-1252`; `draw_text` origin
`x + index * kTerminalCellWidth` at `:1318`. All three guest-triggerable issues
present as described.

**KR32-06 (Med) — invalid CLI enums silently accepted.** app.cpp's only change is
`options.target_locked = true;` (~`:271`), after all cited regions. `--display`
unknown → `Window` at `:198-200`; `--display-source` matches only `"framebuffer"`
at `:202-205` (`text` silently ignored, contract requires status 125); `--dump`
unknown kinds silently skipped at `:237-245`. Identical lines.

**KR32-07 (Med) — exit code masked to 8 bits.** vm_run.cpp unchanged;
`exit_code() & 0xFFU` / `reg(0) & 0xFFU` at **`:512-514`**, verbatim the reported
code. Contract §5 "verbatim" and the kr232 whole-word test still unmet.

**KR32-08 (Med) — DMA address wrap; physical writes bypass reservation
invalidation.** devices.cpp unchanged: `start_dma` (`:124-146`) transfers
`address_ + index` (`:134`, `:137`) with no wrap check. machine.cpp unchanged:
`write_physical32` device path (`:346-349`) returns before the RAM-path
reservation invalidation at `:301-302`, so an LL/SC reservation can survive a
physical write to the reserved word.

**KR32-09 (Med) — byte-wise page-crossing stores; zero-length ranges at unmapped
addresses; ignored copy failures.** machine.cpp unchanged. `write_virtual16`
(`:597-624`) splits at `:616-618`; `write_virtual32` (`:626-657`) at `:645-651` —
first bytes commit before the second page is validated. `validate_virtual_range`
returns `true` for `count == 0` at `:662-664` regardless of mapping. `copy_memory`
fallback ignores every per-byte result (`(void)read8`/`(void)write8`, `:759-771`)
and returns `true` at `:772`.

**KR32-10 (Low) — trap delivery duplicate locals; IRQ bit cleared before
delivery.** machine.cpp unchanged. `deliver`: `old_sp`/`old_flags` at `:1089-1090`
and `saved_sp`/`saved_flags` at `:1093-1094` — identical values, both still present.
`step`: `irq_ &= ~(1U << line)` at `:1162` precedes `deliver(...)` at `:1164`; a
failed delivery still escalates to double-fault with the IRQ lost. Original line
citations exact.

**KR32-11 (Low) — vm_run.cpp hygiene.** vm_run.cpp unchanged. (a) file-scope
`DebugInstruments g_debug` — struct at `:127-161` (original cited `:148-151`,
approximate); (b) dead `#if 0 platform_file_dialog()` at `:37-43` (exact);
(c) `(void)base;` at `:61` (exact); (d) TLS template copy with results discarded at
`:109-118` — `(void)machine.write8(tcb + 32U + index, ...)` at `:113-115`, no
size cap, >992-byte templates silently overrun the TCB window; (e) `trace_leave`
at `:420-436` (original cited `:425-437`, approximate) with hard-coded `0x76` at
`:422` and image range `[0x00020000, 0x00040000)` at `:425`.

**KR32-12 (Low) — syscall error-handling rough edges; divergent dispatchers.**
host.cpp +42 lines shifted the Arg case to `:491-508` (was `:449-466`); both
`(void)machine.write8` results discarded at `:503` and `:505`. `Open` still maps any
failure to `kErrorIo` (`ok ? descriptor : kErrorIo`, `:401`). The debugger copy
diverges identically: `debug.cpp` `install_syscall_handler` Arg at `:417-436`,
unchecked `(void)current.write8` at `:429`/`:433`, magic `0xFFFF'FFFCU` at `:422`
(was `:411-430`). Two divergent copies remain; line drift only.

**KR32-13 (Low) — `dis` hard-codes base 0x10000; writer truncates section indices.**
commands.cpp unchanged: `options.base = 0x0001'0000;` at `:34` (original cited the
`:27-37` function range, exact). container.cpp unchanged: the writer emits
`put16(bytes, entry + 12, symbol.section)` at `:229`. Note the truncation is
inherent — `Symbol::section` is `std::uint16_t` (`include/kr32/container/container.h:63`),
so the original citation's explicit `static_cast<uint16_t>` does not literally
appear, but the substance (>65535 sections unrepresentable, no diagnostic) is
unchanged. The reader-side guard at `:356` and writer-side guard at `:137` compare
against counts that can already exceed the 16-bit field.

**KR32-14 (Low) — retired embedded-OS surface still compiled in.** All residue
present; adapter line drift from the +887 rewrite: `load_os` now at
`kr32_adapter.cpp:1505` (was `:696`), `load_os_machine` at `:1806` (was
`:966-1028`), `load_os_bytes` at `:1871` (was `:1030`), `os_mode_` member at
`:2011` (was `:1156-1163`), with `os_mode_` referenced at 14 further sites
(`:1040, 1351, 1395, 1412, 1424, 1444, 1461, 1507, 1590, 1598, 1663, 1801, 1866,
1874`) versus the 10 branches originally cited. `debug.cpp` `Session::load_os`
`:278` and `Session::load_raw` `:306` unchanged (the +6 insertion is at `:404`,
after them). Still present: `include/kr32/os/defaults.h`,
`include/kr32/os/embedded_os.h`, `tools/embed_os/main.cpp`,
`tests/fixtures/os-bios.s`, `tests/fixtures/os-kernel.s`, and
`tests/unit/test_ui.cpp` which still includes `embedded_os.h` (`:6`) and drives
`load_embedded_os` at `:480-514` (exact match to original citation).

## Observations on new code (not findings — recorded for the workstream owner)

1. **Adapter COM page has no producer anymore.** SYS 33 (putchar) was redirected
   from `com_output_.push_back(...)` to `display_.put((std::uint16_t)(reg(0) &
   0xFF))`; the stated rationale is that the debug serial COM page is separate and
   must not carry printf output. But `com_output_` now has **no writer at all** —
   the only remaining references are the COM read path (`kr32_adapter.cpp:1435-1439`)
   and the member declaration (`:2019`) — so debugger COM-page reads can only return
   the empty sentinel. Whether the COM page is intentionally retired or this is a
   wiring gap is an adapter-owner question; flagged as an observation only.
2. **`Sleep` syscall blocks the VM thread synchronously, uncapped.** `host.cpp`
   installs `case syscall::Sleep` (`:479-484`) calling `sleep_milliseconds(reg(0))`
   (`:75-88+`): a guest can block the process for up to 2^32−1 ms (~49.7 days) with
   no step-budget or cap, and no `--max-steps`-style bound applies inside the sleep.
   The debugger takes the opposite approach (`krdbg::SleepGate`, request-only,
   non-blocking), and the new `tests/unit/test_host_sleep.cpp` (+229 lines) covers
   the host path. Family-uniformity question for kr216/kr232 Sleep semantics —
   observation only, not a review finding.
3. **Adapter register-group reorder.** The duplicate `RegisterDef{"fp", …Fp}` was
   removed from the CORE group and R7 is now labelled `FP` (role `Fp`) in the
   REGISTERS group — display indices shifted. No defect observed; noted because it
   changes debugger register-table output.
4. **New debugger member-provenance feature.** The +712-line insertion
   (`kr32_adapter.cpp` ~`:254-965`: `MemberProvenance`, `MemberState`, `member_*`
   functions) is driven by the debug payload and is unrelated to any KR32 finding;
   it does not touch the OS paths, syscall handlers, or memory model.
5. **Report-index numbering discrepancy.** `MASTER-CODE-REVIEW.md`'s index numbers
   do not always match the section report (e.g. the master index's KR32-08 vs the
   section report's KR32-08, DMA wrap). [`vm-kr32.md`](vm-kr32.md) is treated as
   canonical here; the index should be reconciled separately.

## Method notes

- Baseline comparison: `git diff --stat 85f607e..HEAD -- vm/kr32/` (36 files);
  the six zero-diff files above were re-read directly to confirm the cited
  constructs still exist at the cited lines.
- All line numbers in this document are at HEAD `1cdb6b0a` unless marked "was".
- No new findings were invented; items 1-5 above are observations on code added
  after the review baseline, recorded without severity.