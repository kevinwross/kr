# Master code review — VMs, krdbg, and host display stack

**Compiled:** 2026-12-10T11:52:13-08:00
**Re-verified:** 2026-12-22T15:26:16-08:00 against HEAD `1cdb6b0a` — all 53 findings
still valid; see [Re-verification (2026-12-22)](#re-verification-2026-12-22).
**Mode:** read-only review. No source, build, or test file was modified; the only files
created or updated are this review's reports. No code changes will be made without user
approval.

**Lead triage:** recorded 2026-12-22 — findings are accepted with qualifications, and
some are disputed or await an owner decision. See
[Lead triage and remediation goal](#lead-triage-and-remediation-goal).

**Remediation:** complete at code revision `5c8cdc0` (docs record `d3255d1`) — all
accepted findings landed, clean Windows/Linux x64/ARM64 gates passed, and an
independent read-only audit found no mismatch. See the progress log below.

**Method:** five parallel read-only reviewers (kr32, kr232, kr216, krdbg debugger, krcm
display stack), each cross-referenced against `AGENTS.md`, `cli-contract.md`, `gaps.md`,
and the relevant ISA/spec docs. Items already registered in `gaps.md` are referenced by
G-xxx ID, not re-reported. The lead independently re-verified every Critical and High
finding, plus DBG-02, against the source before compiling this file — all confirmed.

**Section reports (full evidence, quotes, suggested actions):**

| Area | Report | Findings |
|---|---|---|
| kr32 VM | [vm-kr32.md](vm-kr32.md) | 14 |
| kr232 VM | [vm-kr232.md](vm-kr232.md) | 10 |
| kr216 VM | [vm-kr216.md](vm-kr216.md) | 10 |
| krdbg debugger | [debugger-krdbg.md](debugger-krdbg.md) | 7 |
| krcm display stack | [display-krcm.md](display-krcm.md) | 12 |

## Scoreboard

| Area | Critical | High | Medium | Low | Total |
|---|---:|---:|---:|---:|---:|
| kr32 | 0 | 1 | 8 | 5 | 14 |
| kr232 | 1 | 1 | 2 | 6 | 10 |
| kr216 | 0 | 1 | 3 | 6 | 10 |
| krdbg | 0 | 0 | 3 | 4 | 7 |
| krcm display | 0 | 0 | 3 | 9 | 12 |
| **Total** | **1** | **3** | **19** | **30** | **53** |

## Re-verification (2026-12-22)

Five parallel read-only verifiers re-checked every finding against HEAD
`1cdb6b0aad6373c1991e728701f74961ca8228e6` — 156 commits after the `85f607e` review
baseline. Method: source reads plus `git diff 85f607e..HEAD` and `git show 85f607e:<file>`
for byte-identity checks. No builds or tests were run; no code or existing report was
modified.

**Result: 53/53 findings STILL VALID — 0 fixed, 0 partial, 0 no-longer-applicable,
0 disputes.** 31 findings sit at identical line numbers; 22 drifted in line number only
(the cited code is unchanged); none was invalidated by new work.

| Area | Findings | Still valid | Identical lines | Drift only | Report |
|---|---:|---:|---:|---:|---|
| kr32 | 14 | 14 | 11 | 3 | [verify-kr32.md](verify-kr32.md) |
| kr232 | 10 | 10 | 7 | 3 | [verify-kr232.md](verify-kr232.md) |
| kr216 | 10 | 10 | 4 | 6 | [verify-kr216.md](verify-kr216.md) |
| krdbg | 7 | 7 | 2 | 5 | [verify-krdbg.md](verify-krdbg.md) |
| krcm display | 12 | 12 | 7 | 5 | [verify-display.md](verify-display.md) |
| **Total** | **53** | **53** | **31** | **22** | |

Notes:

- **The Critical is not mitigated.** The only code change to any cited location in the
  graphics cluster is the surface-relative UPLOAD rework (commit `3750cb0`), which shifts
  the base address only (`target_base = surface.offset + destination`). Both KR232-01
  defects are verbatim at HEAD: the 32-bit `w * 4u` stride-check wrap
  (`vm/kr232/src/devices.cpp:286`) and the unchecked per-pixel writes (`:300-305`). The
  one new test (`upload_zero_destination_targets_the_current_back_surface`,
  `test_devices.cpp:394-406`) exercises only the new happy-path semantics.
- **DBG-07 regressed:** `debugger/apps/demo/main.cpp` grew from ~3,000 lines at review
  to 4,225 lines / 188 KB at HEAD.
- **Index corrections applied in this revision** (discrepancies found by the verifiers,
  resolved against the section reports as canonical): kr32 index rows 08–13 were
  renumbered/re-titled to match `vm-kr32.md` (canonical KR32-08 is the block-DMA address
  wrap; the `--display-source` drift is part of KR32-06); kr216 Low findings 08–10 were
  renumbered to match `vm-kr216.md` and the nonexistent path `vm/kr216/src/app/vm_run.cpp`
  corrected to `vm/kr216/src/vm_run.cpp`; KR232-03/04 titles corrected to match
  `vm-kr232.md` (KR232-03 = COPY_RECT self-copy no-op, KR232-04 = uncaught `bad_alloc`).
  One verifier-side deviation noted: `verify-kr216.md`'s verdict table lists KR216-05 as
  Medium; the section report is canonical at Low and this file follows the section report.
- **Observations on post-review code** (recorded by verifiers without severity, not
  findings): (1) the kr32 adapter's SYS 33 now writes `display_.put` instead of
  `com_output_`, leaving `com_output_` with no producer — the debugger COM read path
  (`debug.cpp:1435-1439`) can then only return empty; intentional retirement or a wiring
  gap is an adapter-owner call. (2) The new host `Sleep` (`host.cpp:479-484` →
  `sleep_milliseconds` `:75-88`) blocks the VM thread up to ~49.7 days with no cap, the
  opposite of the debugger's non-blocking `SleepGate`.

## Cross-cutting themes

### T1 — Guest-input validation is a systemic weak spot (highest priority)

Five independent findings share one shape: guest-supplied sizes/offsets reach host
allocations, loops, or memory writes without complete validation. All are reachable from
untrusted guest code (a crafted image), and several are memory-corruption or
process-crash class:

- **KR232-01 (Critical)** — GPH1 UPLOAD: unchecked per-pixel writes + 32-bit `w*4u`
  stride-check wrap → ~224 MiB of host heap writes past the 32 MiB VRAM. *Verified.*
- **KR32-01 (High)** — Read/Write syscalls: guest `count` goes straight into
  `std::vector<char> buffer(count)` → up to ~4 GiB allocation / uncaught `bad_alloc`.
  *Verified.*
- **KR232-02 (High)** — COPY_RECT_STRIDED: same `w*4u` wrap → unchecked OOB heap reads +
  uncaught `bad_alloc`. *Verified.*
- **KR216-03 (Medium)** — nobits section size unvalidated → uint32 bounds-check overflow +
  ~4-billion-iteration load loop (crafted-image DoS).
- **KR32-03 / KR32-04 / KR32-05 (Medium)** — container reader reserves before validating;
  `load_into` lets crafted sections overwrite ROM; graphics device uint32 overflows.

None of this cluster has a `gaps.md` entry. **Suggested response:** one hardening pass
across all three VMs (validate-then-allocate discipline, 64-bit arithmetic for size
products, a shared bounded-buffer helper), negative tests per site, and new gaps.md rows.
The 2026-12-22 re-verification confirms every site in this cluster is still open.

### T2 — Family uniformity drift (cli-contract §9)

The contract requires identical option names, semantics, report formats, exit codes, and
diagnostic shapes across the three VMs; the review found kr32-specific drift:

- **KR32-06** — invalid `--display` / `--display-source` / `--dump` enum values silently
  accepted (kr232/kr216 reject; `--display-source text` is not an error where the contract
  makes it one).
- **KR32-07** — guest exit code masked `& 0xFF` vs contract "verbatim" and kr232's
  tested whole-word behavior.
- **DISP-01** — display service answers `-1` where the ABI spec mandates `-3` for unknown
  commands with words≠0.
- **DISP-02** — `WindowConfig::fit` honored on SDL2/Linux, silently dropped on Win32.
- **DBG-03** — SDL2 `destroy()` calls global `SDL_Quit()`, tearing down shared SDL state
  other live windows depend on.

### T3 — Documented behavior implemented incorrectly or unstably

- **KR216-01 (High)** — 0xFF22 reset write resumes at the wrong PC (documented ISA §14
  operation broken; previously audited, still present). *Verified.* At HEAD the outcome is
  exact: `reset()` zeroes `current_pc_`/`current_length_`, so the `machine.cpp:979`
  writeback overwrites the freshly loaded reset vector with 0 and the next fetch traps at
  PC 0.
- **KR216-02 / KR216-04** — MMIO aliasing instead of trapping; SYS traps commit partial
  transfers before trapping (ISA §13/§14 deviations). Note: *unlisted even* MMIO addresses
  do trap via the dispatch default case; the operative defects are the odd-address aliasing
  and 16-bit byte-splitting.
- **DBG-01** — run-to-line on unresolved lines burns the 10M-instruction guard and
  freezes the UI with a misleading "budget" stop.
- **DBG-02 (Medium)** — Win32 argument quoting doesn't escape trailing backslashes →
  corrupted command lines for paths ending in `\`. *Verified; byte-identical at HEAD.*

### T4 — Stale documentation, dead code, and register hygiene

- `gaps.md` **G-007** cites a nonexistent shared loader (`krcm/include/krcm/loader.h`) —
  stale entry, not a regression; **G-010** (`--cycles`) is moot (option gone from the
  family schema) and can be closed or re-scoped.
- Dead/retired code still compiled: kr32 OS-loading paths (sanctioned by the 2026-12-05
  decision but worth a keep/remove decision — KR32-14), `SdlWindow::destroy` unreachable
  via normal shutdown, presenter `fit_` dead member (DISP-02), stale "surface 1 grammar"
  comment (KR216-08).
- Several stale comments/misleading diagnostics listed per-area (KR32-11/KR32-14,
  KR232-05..10, KR216-08..10, DISP-11/12).

## Findings index

Line numbers are at HEAD `1cdb6b0a` (2026-12-22); "(was …)" gives the review-baseline
location. Detail, quotes, and suggested actions per finding are in the section reports;
verdict evidence per finding is in the verification reports.

### kr32 (14) — detail in [vm-kr32.md](vm-kr32.md), verdicts in [verify-kr32.md](verify-kr32.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| KR32-01 | High | Guest-controlled read/write count reaches host allocation unvalidated (~4 GiB / bad_alloc) | `vm/kr32/src/vm/host.cpp:259, :287` (was :228/:256); `range_overflows` still unused on these paths |
| KR32-02 | Medium | Byte/halfword MMIO does full-word RMW with real device side effects (serial/keyboard/timer) | `vm/kr32/src/core/machine.cpp:268-325` |
| KR32-03 | Medium | Container reader reserves before validating counts; 32-bit size_t overflow bypasses bounds check | `vm/kr32/src/container/container.cpp:33-43, :289-296, :316` |
| KR32-04 | Medium | `load_into` does not validate section addresses; a crafted container can overwrite ROM | `vm/kr32/src/container/container.cpp:388-413` |
| KR32-05 | Medium | Graphics: uint32 stride-check overflow, signed-overflow UB + guest-triggerable hang in draw_line, wrapped text origins | `vm/kr32/src/core/devices.cpp:1015, :1233-1252, :1288-1318` |
| KR32-06 | Medium | Invalid CLI enum values silently accepted; `--display-source text` not rejected (contract violation) | `vm/kr32/src/app.cpp:191-205, :237-245` |
| KR32-07 | Medium | Guest exit code masked to 8 bits; contract says "verbatim", family machines pass the whole word | `vm/kr32/src/vm_run.cpp:512-514` |
| KR32-08 | Medium | Block DMA address wrap; DMA and physical writes bypass paging and reservation invalidation | `vm/kr32/src/core/devices.cpp:124-146`; `machine.cpp:346-354` |
| KR32-09 | Medium | Page-crossing stores byte-wise (partial writes observable); zero-length ranges accepted at unmapped addresses; copy fallback ignores failures | `vm/kr32/src/core/machine.cpp:597-681, :759-772` |
| KR32-10 | Low | Trap delivery: dead duplicate locals; pending IRQ bit cleared before delivery is attempted | `vm/kr32/src/core/machine.cpp:1089-1094, :1156-1168` |
| KR32-11 | Low | `vm_run.cpp` hygiene: debug global, dead code, ignored parameters, silent TLS truncation, hard-coded trace heuristics | `vm/kr32/src/vm_run.cpp:37-43, :109-118, :161, :420-436` |
| KR32-12 | Low | Syscall error-handling rough edges; two divergent copies of the syscall dispatcher | `vm/kr32/src/vm/host.cpp:491-508, :392-403`; `src/debug/debug.cpp:417-436` |
| KR32-13 | Low | `dis` hard-codes base 0x10000 ignoring the container's base; container writer truncates section indices to 16 bits | `vm/kr32/src/commands.cpp:34`; `container.cpp:229` |
| KR32-14 | Low | Retired embedded-OS surface still wired into compiled code and tests (sanctioned; decision requested) | `vm/kr32/src/adapter/kr32_adapter.cpp:1505, :1806, :1871, :2011` |

### kr232 (10) — detail in [vm-kr232.md](vm-kr232.md), verdicts in [verify-kr232.md](verify-kr232.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| KR232-01 | **Critical** | GPH1 UPLOAD: unchecked per-pixel writes + 32-bit `w*4u` stride-check wrap → guest-triggerable host heap corruption | `vm/kr232/src/devices.cpp:273-309` (check :286-288, writes :300-305) |
| KR232-02 | High | COPY_RECT_STRIDED: same `w*4u` wrap → unchecked OOB heap reads + uncaught bad_alloc | `vm/kr232/src/devices.cpp:241-272` |
| KR232-03 | Medium | COPY_RECT ignores its "source offset" argument and is a self-copy no-op | `vm/kr232/src/devices.cpp:167-184`; spec `kr232-devices.md:365` (was :346) |
| KR232-04 | Medium | Unvalidated guest width/height reach `std::vector` allocation — uncaught `std::bad_alloc` terminates the VM | `vm/kr232/src/devices.cpp:172, :252` |
| KR232-05 | Low | Disassembly/execution mismatch for compact opcode 22 (Rb=R0 rule; kCompactMem index 8) | `vm/kr232/src/decoder.cpp:99-120` (was :92-113) |
| KR232-06 | Low | Dead reset-fallback code | `vm/kr232/src/machine.cpp:206-209` (was :174-177) |
| KR232-07 | Low | Stale page comment | `vm/kr232/src/devices.cpp:42, :43-53` |
| KR232-08 | Low | Diagnostic advises invalid `--display=headless` spelling | `vm/kr232/src/display.cpp:80-82`; `display.h:31-32` |
| KR232-09 | Low | Unreachable else branch | `vm/kr232/src/app.cpp:179-181, :189-191` |
| KR232-10 | Low | Test-coverage gaps (graphics ops, compact-form rules); the new UPLOAD test exercises none of them | `vm/kr232/tests/` |

### kr216 (10) — detail in [vm-kr216.md](vm-kr216.md), verdicts in [verify-kr216.md](verify-kr216.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| KR216-01 | High | Write to reset register 0xFF22 resumes at the wrong PC (`pc_set_` cleared; step loop overwrites reset vector) | `vm/kr216/src/machine.cpp:81-100, :979` (was :49-68, :910) |
| KR216-02 | Medium | MMIO odd/unlisted addresses alias instead of trapping; 16-bit accesses are split | `vm/kr216/src/machine.cpp:280-359`; split :208-212 |
| KR216-03 | Medium | Image loader does not validate nobits section size; bounds check overflows and load loop runs ~4 billion iterations | `vm/kr216/src/image.cpp:131, :169-173` (unchanged) |
| KR216-04 | Medium | SYS write/read/debug_write commit a partial transfer before trapping instead of negative R2 (ISA §13) | `vm/kr216/src/machine.cpp:577-704` (was :545-654) |
| KR216-05 | Low | Timer counter increments unconditionally; 0xFF14 enable bit ignored | `vm/kr216/src/machine.cpp:983` |
| KR216-06 | Low | Timer compare/control reads return stored values; ISA says reads return 0 | `vm/kr216/src/machine.cpp:301-303` vs ISA `kr216-isa.md:830` |
| KR216-07 | Low | Unreachable "headless" `--display` alias; dead fallbacks differ across the family | `vm/kr216/src/app.cpp:189-195` |
| KR216-08 | Low | Stale "surface 1 grammar (ADR 0074)" comment | `vm/kr216/src/vm_run.cpp:5-6` |
| KR216-09 | Low | `load_symbols` uses strtoul without ERANGE or address-space validation | `vm/kr216/src/vm_run.cpp:107, :112` |
| KR216-10 | Low | `src216/README.md` references the frozen krcompiler tree | `vm/kr216/src216/README.md:27, :51` (was :47) |

Note: `src216/` was confirmed to be legitimate guest code, not a stale duplicate of `src/`.

### krdbg debugger (7) — detail in [debugger-krdbg.md](debugger-krdbg.md), verdicts in [verify-krdbg.md](verify-krdbg.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| DBG-01 | Medium | Run-to-line/address on unresolved lines burns full 10M guard, freezes UI, misleading stop | `debugger/src/core/session.cpp:702-707, :461-490`; `debugger/src/ui/surface.cpp:11150-11178, :11218-11227` |
| DBG-02 | Medium | Win32 `quote()` doesn't escape trailing backslashes → corrupted command lines | `debugger/src/host/process.cpp:35-49` (byte-identical) |
| DBG-03 | Medium | SDL2 `destroy()` global `SDL_Quit()` (:342) tears down shared SDL state; failure paths leak | `debugger/src/platform/sdl2/window.cpp:327-344`; leaks :313, :574-592 |
| DBG-04 | Low | `run_process` waits for pipe EOF before reaping; inheriting grandchild can hang the build | `debugger/src/host/process.cpp:100-105` (Win32), `:148-153` (POSIX) (byte-identical) |
| DBG-05 | Low | DAP `thread_id_for` maps every unknown context to thread id 1 | `debugger/src/dap/dap_server.cpp:344-355` (fallback :354) |
| DBG-06 | Low | DAP variable/frame reference tables grow without bound for the session lifetime | `debugger/src/dap/dap_server.cpp:312, :889, :918, :946` |
| DBG-07 | Low | Demo harness single translation unit — **regressed: now 4,225 lines / 188 KB** | `debugger/apps/demo/main.cpp` |

Verified clean by the reviewer: DAP framing is validated with a 64 MiB cap (no `stoll`
crash); COM folder picker/clipboard cleanup correct; breakpoint-skip semantics consistent
across DAP and surface. `<vm> dbg --dap` not-yet-accepted is documented intentional
staging (`cli-contract.md:234-240`), not re-reported.

### krcm display stack (12) — detail in [display-krcm.md](display-krcm.md), verdicts in [verify-display.md](verify-display.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| DISP-01 | Medium | Unknown command with words≠0 answers `-1`; ABI spec §4 mandates `-3` | `krcm/src/display/display_service.cpp:61-63` (gate), `:54-55` (fallthrough), `:268` (status) |
| DISP-02 | Medium | Win32 backend stores then ignores `WindowConfig::fit` (SDL2 honors it) | `krcm/src/presenter/window_win32.cpp:94, :110, :311-313` |
| DISP-03 | Medium | Presenter silently drops oversized text modes; diff state advanced before drop → sticky blank window | `krcm/src/presenter/presenter.cpp:324, :330, :353, :375-380` |
| DISP-04 | Low | `ReadLinePrefill` scan guard off-by-one; correctness leans on the `DisplayMemory` contract | `krcm/src/display/display_service.cpp:160-165` |
| DISP-05 | Low | GetKey discards out-of-range key codes and burns one poll; Win32 filter wider than ABI cap | `krcm/src/display/display_service.cpp:191-196`; cap `display_abi.h:85` |
| DISP-06 | Low | Duplicate `fit` knobs: `PresenterConfig::fit` silently overrides `WindowConfig::fit` | see section report (unchanged) |
| DISP-07 | Low | Non-BMP text input mishandled by both window backends | see section report (unchanged) |
| DISP-08 | Low | SDL2 backend calls `SDL_Quit()` unconditionally | see section report (unchanged) |
| DISP-09 | Low | `TextWindowPolicy` does not refresh resize unit after runtime font-scale change | see section report (unchanged) |
| DISP-10 | Low | Test gaps: `required_words(ReadLinePrefill)` unasserted; unknown-command-with-words untested | `krcm/src/display/display_service.cpp:60-78` (word table) |
| DISP-11 | Low | `glyphs.h` comment claims the renderer substitutes `'?''; it does not — out-of-range codes draw as nothing | see section report (unchanged) |
| DISP-12 | Low | Stale adoption/naming comments; CMake check still calls the package `krc-display` | `CheckDisplayPackage.cmake:2` (else unchanged) |

No memory-safety defects or UB found in the display stack; all guest-facing paths are
bounds-checked. The ABI v4 viewport work (5f2881e) touched only `display_service`/
`text_display` — zero presenter diff, so DISP-02/03/12 are unaffected.

## Suggested action list (for approval — nothing changes yet)

**P0 — memory safety / crashes (guest-triggerable):**
1. KR232-01, KR232-02, KR232-04 — harden GPH1 graphics validation (64-bit products,
   full-span bounds checks, sticky ERROR + negative tests); KR232-03 — fix COPY_RECT's
   ignored source-offset argument (self-copy no-op).
2. KR32-01 — bound-check syscall `count` and address-range wrap (reuse `range_overflows`).
3. KR216-03 — validate nobits size before allocation/loop.
4. KR32-03, KR32-04, KR32-05 — container/loader/graphics validation hardening.

**P1 — correctness of documented behavior:**
5. KR216-01 — fix 0xFF22 reset-resume PC (+ regression test).
6. KR216-02, KR216-04 — MMIO trap and SYS trap atomicity per ISA.
7. DBG-01 — resolve run-to-line targets before burning the instruction budget.
8. DBG-02 — proper Windows argument quoting (double trailing backslashes).
9. DISP-01 — answer `-3` for unknown commands regardless of word count (+ test).

**P2 — uniformity and cross-platform behavior:**
10. KR32-06, KR32-07 — align kr32 CLI-enum rejection and exit-code reporting with
    kr232/kr216 and cli-contract §9.
11. DISP-02 — implement or reject `fit` on Win32 (pick one, document).
12. DBG-03 — scope SDL teardown to the window's own resources.
13. KR32-02 — MMIO narrow-access semantics decision (document or fix).

**P3 — hygiene (batch opportunistically):**
14. gaps.md register updates: add rows for the T1 cluster and KR232-05; close/re-scope
    stale G-007 and moot G-010.
15. Stale comments and dead-code sweep (KR32-11, KR32-14, KR232-05..10, KR216-05..10,
    DISP-04..12); test-coverage additions listed per area.

## Verification notes

### 2026-12-10 — lead spot-check (historical; line numbers are at baseline `85f607e`)

- KR232-01/02: confirmed — `devices.cpp:279` and `:246` compute `w * 4u` in 32-bit;
  UPLOAD's per-pixel write offset (`:293-298`) is never checked against stride or
  aperture; COPY_RECT_STRIDED reads `memory[at]` unchecked (`:260`).
- KR32-01: confirmed — `host.cpp:228` and `:256` build `std::vector<char> buffer(count)`
  with guest-controlled `count`, no bound; `range_overflows` helper exists but unused here.
- KR216-01: confirmed — `machine.cpp:296-298` calls `reset()` on 0xFF22 write; `reset()`
  clears `pc_set_` (`:55`) after loading the reset vector into r[14] (`:63`); the step
  loop then overwrites r[14] with `current_pc_ + current_length_` (`:910`).
- DBG-02: confirmed — `process.cpp:35-49` escapes `"` but never doubles backslashes.

### 2026-12-22 — full re-verification (current; see Re-verification section above)

Five verifier agents re-checked all 53 findings against HEAD `1cdb6b0a` using read-only
source inspection and `git diff`/`git show`. Result: 53/53 STILL VALID, 0 fixed. All line
numbers in the findings index above are at HEAD; the 2026-12-10 spot-check line numbers
are retained above only as history. The verifiers also surfaced the index discrepancies
corrected in this revision (kr32-08..13, kr216-08..10 + path, KR232-03/04 titles) and two
observations on post-review code (adapter `com_output_` producer gap; uncapped host
`Sleep`), recorded in the Re-verification notes.

**No code was changed. All items above await user approval before any fix work begins.**

---

## Lead triage and remediation goal

**Written:** 2026-12-22T16:08:25-08:00
**Baseline:** HEAD `6a7a745`; the code is unchanged since the verifiers' `1cdb6b0` (only
review documentation changed after it).
**Status:** triage and plan recorded; no code changes started. Disputed and
spec-dependent items wait for the owner's ruling.

### Assessment

The review's core is sound. Its highest-risk claims are real and deserve the first
work: KR232-01 (UPLOAD writes past the VRAM aperture), KR232-02 (COPY_RECT_STRIDED
wrap/OOB read), KR32-01 (guest count reaches a host allocation), and KR216-03
(nobits size overflow). I also agree with the next correctness tier: the kr216
reset/MMIO/SYS problems, DBG-02 quoting, DBG-04 process handling, DISP-03's sticky
dropped frame, and the contract drifts.

I do not accept the re-verifiers' flat **"53/53 STILL VALID"** as a disposition.
"The cited code is still present" and "this is a defect at the stated severity" are
different claims. Several items follow current documentation, one is unreachable
through the protocol, several are latent until a caller sets a non-default value,
and several are maintainability notes or duplicates rather than independent
findings. About a third of the list needs reclassification, merging, or an owner
decision before implementation.

### Items I would dispute or re-scope (for owner inspection)

| ID | Lead disposition | Evidence / requested ruling |
|---|---|---|
| KR32-02 | **Accepted Medium bug — earlier dispute withdrawn after owner challenge** | A byte write to the dual-mode serial Data register performs a full-word read first, consuming an RX byte, then transmits. `vm/kr32/docs/devices.md:36` says a read consumes RX and a write transmits TX; the generic RMW sentence at `:26-28` does not say a write also consumes. `write_physical8` calls `read32(Data)` → `SerialDevice::read` pops `rx_.front()` (`vm/kr32/src/core/devices.cpp:195-207`), then `write32` transmits. Fix narrow-write dispatch to avoid destructive reads (or forbid narrow MMIO), and add a byte-write-does-not-consume test. |
| KR32-03 | Medium → Low (latent) | The `table_size` guard at `vm/kr32/src/container/container.cpp:289-296` runs before every `reserve` (`:316`, `:343`, `:364`) and cannot overflow with uint32 counts on 64-bit hosts. The real residual is the unsupported 32-bit `size_t` overflow plus unchecked helper getters. |
| KR32-08 | Scope to the DMA `address_ + index` wrap; Medium → Low | Physical DMA is the documented design (`vm/kr32/docs/devices.md:140-141`). `write_physical32` reaches `write_physical8`, which does invalidate the reservation (`vm/kr32/src/core/machine.cpp:300-308`). The 32-bit end-address wrap (`devices.cpp:132-138`) remains the real defect. |
| KR32-09 | **Withdrawn — not a defect** (owner agreed) | `KR32ProgrammersReference.md:1045-1047,1481-1482` explicitly say a page-crossing 16/32-bit access is split and either half can fault; `host.md:164,206` document zero-length success; `copy_memory` pre-validates both ranges so the ignored fallback results are unreachable failures (`machine.cpp:839`). |
| KR32-12 | Narrow to two items | The claimed `kErrorInvalid` requirement is unspecified — `host.md` says a failed operation is `0xFFFFFFFF`. Keep the discarded `Arg` write results (`host.cpp:503,505`) and the duplicated syscall dispatcher. |
| KR32-13 | **Withdrawn — not a defect** (owner agreed) | Raw `dis` at base `0x10000` is documented (`KR32ProgrammersReference.md:203-205,287-290`), and the 16-bit section index is the container format (`container.md:55`). Optional Low hardening: reject >65,534 sections in the writer. |
| KR32-14 | **Accepted cleanup only, not a defect** (owner ruled; kernel mode will be revisited later with a new implementation) | `gaps.md:47` sanctions the in-tree OS; `os_mode_` is unreachable from the CLI, and the OS UI test block is compiled out (`test_ui.cpp:475`, `KR32_HAS_EMBEDDED_OS` defined nowhere). Remove the dead compiled OS-loading paths, stale option text/comments and unused fixtures/tools; leave the sanctioned `kr32os/` sources and OS-facing headers for the future redesign. |
| KR216-01 | **Accepted High — fixed** (owner kept High; symptom corrected) | `reset()` clears `current_pc_`/length and `pc_set_`, then the old `machine.cpp:979` wrote `r[14] = 0 + 0`; the next fetch traps at PC 0. It did not silently continue. Fixed by deferring reset to the instruction boundary and settling retire/cycle/timer accounting. |
| KR216-02 | **Accepted Medium — folded into the approved 16-bit word-only MMIO change** (owner kept Medium) | The 16-bit split is real and can corrupt ordinary OUT/IN traffic (`machine.cpp:200-214,351-370`). Unlisted **even** addresses already trap (`traps_test.cpp:221-228`); the broad "unlisted aliases" wording is corrected. Word-only 16-bit access (byte/odd/unlisted/wide trap; one direct 16-bit handler call) fixes the rest. |
| KR216-04 | **Accepted — owner chose the negative-error contract** (lead suggests Low; no trap) | `host_fs.cpp` read does set `kErrorIo`, so "none returns a negative R2" is false. The multi-byte guest buffer must now be validated before any side effect, then return a documented negative R2 error instead of trapping. |
| KR216-05/06 | **Accepted — owner chose the timer contract** (Low) | Keep the counter free-running and amend the docs; CONTROL/COMPARE read as zero while COUNTER remains readable. Also add the newly specified timer compare interrupt (vector 6) using the owner's choices above. |
| DBG-01 | **Accepted Medium (owner kept the classification) — fixed** | The guard is bounded and reports `Budget`; no contract promises a "line not found" result. The landed fix adds the unresolved-line precheck and a new `StopKind::Unresolved`, leaving `run_to_address` unchanged. |
| DBG-05 | **Withdrawn as a defect; owner asked for a loud-failure invariant check** | `resolve_thread` accepts only listed thread IDs, and events use IDs derived from the known contexts; two unknown contexts cannot reach the protocol collision. Replace the silent `return 1` fallback with an explicit invariant failure. |
| DBG-07 | **Withdrawn from the defect list — owner agreed; optional refactor backlog** | A single large translation unit is a maintainability observation with no defect or acceptance test. The demo harness is ~4,000 lines/188 KB; splitting `DemoHost` from the run loop remains optional. |
| DISP-01 | **Accepted Low — fixed** (owner accepted the re-scope) | In-tree kr32/kr232/kr216 bindings pass `required_words(command)`, so the unknown-command word-gate path was reached only by a direct `DisplayService::execute` caller; the ABI-facing answer remains −3. The `known_command()` gate now runs first and the tests/header/ABI wording agree. |
| DISP-02 | **Accepted Low (latent) — owner approved the single-knob fix** | Win32 ignores the documented `fit` knob, but no in-tree caller sets `fit = false`. Keep `WindowConfig::fit` as the single source of truth, remove `PresenterConfig::fit`, honor it in the Win32 paint path, and test both settings. |
| DISP-04 | **Withdrawn as a live defect — owner agreed; strict guard + spy test kept** | The one-past-end read is rejected by the documented `DisplayMemory` contract and returns −1. The cleanup now rejects the address before calling `read()`, and a spy-memory test proves it. |
| DISP-10 | **Closed via the DISP-01 tests — owner agreed** | `ReadLinePrefill`'s three-word count is now asserted, and the `(unknown, words != 0)` cases assert `kStatusUnknownCommand`. |
| KR232-03 | **Accepted Medium — owner defined the semantics** | The self-copy is real. `ARG0` is an absolute byte offset in the graphics aperture to the source top-left; the source rectangle uses the current target stride; destination x/y/w/h clamp to target and clip; validate the full source span first and copy through scratch so overlap is safe. |
| KR232-04 | **Accepted Medium — closed via KR232-02 (case 9) and the KR232-03 rewrite (case 4)** | Case 9 allocation is already bounded by the 64-bit span validation. Case 4 must validate the full source/dimensions before allocation and allocate scratch only for the clipped visible rectangle. Defensive `bad_alloc`/`length_error` handling is optional, not the primary fix. |
| KR232-10 | **Closed via the KR232-01/02/03/05 fixes — owner agreed** | The JMP `Rb=R0` and post-increment text tests are in; COPY_RECT tests land with the KR232-03 rewrite. |

### Owner rulings

- **2026-12-22T17:09:14-08:00 — KR32-02:** Owner approved Option 2 (device
  registers are accessed only at native width; narrow MMIO must trap rather than
  read-modify-write) and separating the serial RX and TX registers. The shape is
  to be applied to kr32 and, where applicable, kr232 and kr216 using each VM's
  native register size; guest runtimes/libraries, tests, docs and fixtures must
  all be checked. Plan: [word-only-mmio-plan.md](word-only-mmio-plan.md) (task-11).
- **2026-12-22T17:09:14-08:00 — KR32-03:** Owner accepts the Medium → Low
  classification and still requires the hardening. It is already in the R2 P0
  patch: the division-first table-size guard plus assertions in the getter
  helpers; keep it.
- **2026-12-22T17:34:29-08:00 — KR32-08:** Owner accepts the re-scope: the DMA
  `address_ + count_` wrap is a fixed Low bug; the physical-DMA and reservation
  invalidation sub-claims are not defects. Closed.
- **2026-12-22T17:37:09-08:00 — KR32-09:** Owner accepts withdrawal of all
  three sub-claims. The page-crossing split, zero-length success and
  pre-validated copy fallback are documented/intended. Closed with no code
  change.
- **2026-12-22T17:44:18-08:00 — KR32-12:** Owner wants more than the narrowed
  fix: add distinct errno results for a missing path, a permission failure and
  a sandbox rejection (and document them), and clean up the whole duplicated
  syscall dispatcher now rather than only the shared `arg` helper.
- **2026-12-22T17:46:59-08:00 — KR32-13:** Owner accepts withdrawal of both
  claims. `dis` base and the 16-bit symbol section index are documented
  behavior/format; the writer's >65,534-section guard remains optional Low
  hardening.
- **2026-12-22T17:50:05-08:00 — KR32-14:** Owner accepts the cleanup-only
  disposition. Kernel mode will be revisited later with a new implementation;
  remove the dead compiled OS-loading paths, stale option text and unused
  fixtures/tools, leaving the `kr32os/` sources and OS-facing headers.
- **2026-12-22T17:52:07-08:00 — KR216-01:** Owner rejects the suggested
  High → Medium downgrade and keeps it High. The corrected symptom description
  and the already-landed fix stand.
- **2026-12-22T17:53:54-08:00 — KR216-02:** Owner keeps it Medium. The 16-bit
  split and odd-address alias are folded into the approved 16-bit word-only
  MMIO change; unlisted even addresses already trap.
- **2026-12-22T17:57:25-08:00 — KR216-04:** Owner prefers an informative
  negative error over a trap where possible. Validate the complete guest buffer
  before any console/debug/file side effect and return the documented negative
  R2 error for a bad range.
- **2026-12-22T18:10:31-08:00 — KR216-05/06 + timer interrupt design:** Owner
  chose: counter stays free-running (amend the docs); compare event fires when
  the new counter equals COMPARE (COMPARE=0 matches on wrap to 0); one pending
  latch set regardless of masks, delivered and cleared when bit1 and I are both
  set; delivery only after a retired instruction, with faults and the vector-1
  trace breakpoint winning and leaving the timer pending; CONTROL/COMPARE read
  as 0, COUNTER remains readable. Implement the compare interrupt at vector 6.
- **2026-12-22T18:13:15-08:00 — DBG-01:** Owner keeps the original Medium
  classification. The fix is already landed.
- **2026-12-22T18:14:30-08:00 — DBG-05:** Withdrawn as a protocol defect; the
  owner asks that the unreachable unknown-context fallback fail loudly instead
  of silently returning thread ID 1.
- **2026-12-22T18:15:50-08:00 — DBG-07:** Owner accepts withdrawal from the
  defect list; the single-file demo harness remains an optional refactor.
- **2026-12-22T18:17:01-08:00 — DISP-01:** Owner accepts the Medium → Low
  re-scope. The fix and DISP-10 test are already landed.
- **2026-12-22T18:19:36-08:00 — DISP-02/06:** Owner accepts the Low
  classification and the single-knob approach (keep `WindowConfig::fit`, remove
  the duplicate `PresenterConfig::fit`, honor it in the Win32 backend).
- **2026-12-22T19:02:05-08:00 — DISP-04:** Owner agrees to withdraw it as a
  live defect; the stricter guard and spy-memory test remain.
- **2026-12-22T19:03:04-08:00 — DISP-10:** Owner agrees to close it as fixed
  by the DISP-01 test additions.
- **2026-12-22T19:05:18-08:00 — KR232-03:** Owner agrees to the kr32-matching
  definition: `ARG0` is an absolute byte offset in the graphics aperture to the
  source top-left; source rows use the current target's stride; destination
  x/y/w/h clamp; validate the full source span before any pixel access and use
  scratch for overlap. Keep Medium.
- **2026-12-22T19:08:16-08:00 — KR232-04:** Owner accepts closing case 9 via
  the KR232-02 span fix and case 4 via the KR232-03 rewrite with pre-allocation
  validation and clipped-size scratch; Medium retained.
- **2026-12-22T19:09:13-08:00 — KR232-10:** Owner agrees to close it via the
  KR232-01/02/03/05 tests.
- **2026-12-22T19:10:30-08:00 — KR232-08:** Owner accepts the Low fix: the
  null-only diagnostic must say `--display=null`, the header comment must name
  only valid CLI spellings, and a check should assert the message no longer
  recommends `headless`.

Other qualifications: **DBG-02** needs an argument that both contains whitespace
(so it is quoted) and ends in a backslash; the executable path itself is passed via
`lpApplicationName`. **DBG-03** is the Linux/SDL2 path only, and the leak claim is
narrower than stated, but the teardown bug is real; merge its root cause with
DISP-08. **KR232-02** as High assumes the wrapped-width allocation succeeds; the
allocation failure is KR232-04's crash. **DISP-05** is reachable only through a
direct `push_key`; **DISP-09** is latent with no production `set_font_scale`
caller. These stay accepted at Low.

Index corrections applied while triaging: KR32-03/04 now point at
`vm/kr32/src/container/container.cpp`; KR232-05 at `decoder.cpp`; KR232-06 at
`machine.cpp`; KR232-08 at `display.cpp`; DBG-01 at `debugger/src/ui/surface.cpp`;
and DISP-02 at `krcm/src/presenter/window_win32.cpp`. (KR232-05's report text also
miscounts the `kCompactMem` index; op 22 is index 8, though the substance stands.)

### Team goal and workstreams

**Goal:** resolve every accepted finding, in risk order, with a regression test and
one verified revision per batch. Disputed/spec-dependent items stay out of code until
the owner rules on the table above.

| Workstream | Write scope | Scope and exit condition | Start |
|---|---|---|---|
| R0 owner rulings | none | Owner answers the disputed/spec items above (especially KR232-03, KR32-09, KR216-02/04/05/06, DISP-02/06, KR232-08). Record each ruling beside this table. | now |
| R1 kr232 VM | `vm/kr232/` | P0: KR232-01, -02, and -04 case 9 (with -02). After R0: -03, -04 case 4. Then -05, -06, -07, -08, -09; -10 tests ride with their fixes. Negative tests: wrapped `w`, stride span, huge allocation, canaries; decoder text tests. | P0 now; COPY_RECT after R0 |
| R2 kr32 VM | `vm/kr32/` | P0: KR32-01, -03, -04, -05, -08 (wrap only). P1/P2: -02 (narrow-MMIO side effects), -06, -07, -10, -11, -12, -14; -09/-13 per R0. Negative tests for huge count/wrap, oversized container counts and section addresses, extreme graphics geometry, and a byte write not consuming RX. | P0 now; -02 next |
| R3 kr216 VM | `vm/kr216/` | P0: KR216-03. P1: -01, -02, -04. P2/R0: -05, -06; -07, -08, -09, -10 cleanup. Tests for overflow nobits, reset transition, MMIO side effects, partial SYS effects. | P0 now |
| R4 krdbg | `debugger/` | Independent: DBG-02, -04, -01, -03, -06. Withdraw DBG-05/-07. Add quoting table + real child argv, grandchild-pipe hang test, unresolved-line zero-instruction check, SDL2 open/destroy ownership test. | after R0 if any UX ruling needed; otherwise queued |
| R5 krcm display | `krcm/` | DISP-03 first, then DISP-01 + -10, -08, -02 + -06, -05 + -07, -09, -11, -12; -04 cleanup. Add dropped-frame/retry tests, unknown-command word tests, fit precedence/stretch tests, SDL ownership tests. | queued |
| R6 verification and ledger | `gaps.md`, `migration.md`, implementation logs, this file | Add gap rows for the accepted clusters and close/re-scope stale G-007/G-010. Run clean gates for Windows Debug/Release, Linux x64's four rows, and the ARM64 rows (sanitize on BitWhiz, other rows on Bitsplit per the current split) at one verified revision; record results and have the verifier re-audit. | after R1–R5 |

**Order of work**

1. Owner rules on the disputed/spec table; those rulings are recorded here.
2. Wave A — P0 memory safety: R1 (KR232-01/-02), R2 (KR32-01/-03/-04/-05), R3
   (KR216-03). Separate directories may run concurrently.
3. Wave B — P1/P2 correctness: R1/R2/R3 remaining, then R4 and R5.
4. Wave C — cleanup, docs and gap ledger (R6).
5. Final clean gates and independent audit at one revision; report any failure before
   touching canonical collections.

**Definition of done**

- Every accepted finding is either fixed with a regression test, merged into its
  named parent, or withdrawn with the ruling recorded in this file.
- The P0 validation paths reject malformed guest input before allocation/device
  side effects; negative tests assert the error result and unchanged canaries.
- New gap rows exist for the accepted clusters; G-007 and G-010 are closed or
  re-scoped; implementation logs name the fixes.
- A clean Windows Debug + Release gate, the four Linux x64 rows, and the applicable
  ARM64 rows pass at the same revision; canonical collections are refreshed and
  checked; no tracked file is left dirty.
- An independent read-only audit re-checks the evidence and reports no unexplained
  mismatch.

### Progress log

- **2026-12-22T16:44:44-08:00 — P0 slice implemented and verified (uncommitted).**
  - kr232: KR232-01, KR232-02 and KR232-04 case 9 closed. The independent P0
    audit found a zero-width/zero-height validation bypass; fixed by rejecting both
    dimensions before span arithmetic or loops, with canary tests.
  - kr32: KR32-01, KR32-03, KR32-04, KR32-05 and the KR32-08 wrap closed. The audit
    found the same unbounded-work class in `draw_text`; capped at 4,096 characters
    before the pointer check, with boundary tests.
  - kr216: KR216-03 closed (64-bit section-end arithmetic plus a defence-in-depth
    check in `load()`, boundary and malformed-image tests).
  - Verification: Windows Debug incremental build clean; six targeted P0 rows 6/6;
    all 200 `kr32_`/`kr232_`/`kr216_` rows pass after the follow-ups. Independent
    P0 audit re-checked the follow-ups and closed both. No R0-dependent behavior
    was changed.
  - Open follow-ups from the audit, not P0 blockers: `valid_virtual_range` changes
    paging A/D bits or `far_` while validating (violates its "without touching
    memory" contract); KR32-04's below-stack rule conflicts with the retired
    BIOS-at-ROM path and leaves `.tls`/zero-size cases outside its check.

- **2026-12-22T17:31:23-08:00 — P1/P2 accepted slice implemented and audited.**
  - kr232: KR232-05/-06/-07/-09 and the JMP `Rb=R0` test.
  - kr32: KR32-06 numeric narrowness/range checks (enum branches were already
    parser-enforced, so those dead branches were removed), KR32-07 whole-word
    exit, KR32-10, KR32-11 hygiene/TLS/executable-section trace range, KR32-12's
    Arg-result/dispatcher parts. New regression rows: 72 `kr32_` rows total.
  - kr216: KR216-01 reset transition (deferred to the instruction boundary,
    direct writes honoured) and KR216-07..10; malformed symbol lines now error.
  - krdbg: DBG-01/-02/-03/-04/-06 (opt-in process timeout, Job Object/process
    group cleanup, init/quit balancing, unresolved-line precheck, DAP reference
    bounds). krcm: DISP-01/-03/-04/-05/-07/-08/-09/-10/-11/-12.
  - Audit follow-ups: removed SDL_Quit global teardown; no default build timeout;
    real-image message tests for kr32 numeric bounds; fixed display prefill spy
    test; process helper marker moved inside the workspace.
  - Verification: Windows Debug build clean; krcm 11/11; all 72 `kr32_` rows pass;
    after follow-ups the full Windows Debug run is **1730/1733**, with only the
    three pre-existing kr232 Windows golden mismatches (present before any of
    these changes at b28ce75) failing. Independent P1 audit re-checked the
    follow-ups and reported no remaining blockers.
  - Owner-requested extra: aligned 16/32-bit RAM/ROM `read/write_physical16/32`
    now take a single host-width `memcpy` fast path; unaligned, boundary and
    device cases keep the byte path. Tests added to `test_machine.cpp`.
    Remaining unrelated failure: the three kr232 Windows goldens still need a
    decision.

- **2026-12-22T17:47:50-08:00 — full Windows and Linux gcc-debug rows green.**
  - The three pre-existing kr232 Windows golden mismatches were stale Windows
    copies of the current Linux frame hashes (the two `.hash` files were
    refreshed to the actual/Linux values); their three rows now pass.
    Full Windows Debug: **1733/1733**, 451 s.
  - Clean Linux x64 gcc-debug in the WSL mirror: **1734/1734**, 128 s. The extra
    row is the Linux-only `krdbg_sdl2_ownership` test. The new Linux totals drove
    a `[linux]` row-count section; `assert-rows.sh`, `gate-x64.ps1` and
    `gate-x64.sh` now select it, while `[default]` remains the Windows count.
    Other cleaned Linux x64 registrations count 1734 (clang-debug, gcc-release)
    and 1732 (sanitize); ARM64 table entries are updated provisionally for the
    same +13 kr32 rows and the +1 Linux SDL row (to be confirmed by an ARM64 run).
  - Remaining pending: owner ruling on KR32-14 and KR32-12's new errno/dispatcher
    scope (in progress); other disputed R0 items and the final clean gates.

- **2026-12-22T18:03:28-08:00 — KR32-12 (expanded), KR32-14 and KR216-04 landed.**
  - KR32-12: added `host_error` codes `NoEntry` (-2/ENOENT), `Access`
    (-13/EACCES) and `Sandbox` (-100, kr32 ABI), documented the table in
    `vm/kr32/docs/host.md`, and made path operations return the matching
    class. The whole syscall dispatcher is now shared between Host and the
    debugger Session where they agree. The 73 kr32 rows and the selected
    debugger unit/adapter rows pass.
  - KR32-14: removed the dead compiled OS-loading paths, stale option/error
    text, compiled-out OS UI test, unused OS fixtures and `embed_os` tool and
    OS-only CMake scripts; `kr32os/` sources and OS-facing headers remain for
    the future redesign.
  - KR216-04: SYS 1/2/4/37/38 now validate the complete guest buffer before
    any side effect and return `0xFFF2` (-14, EFAULT) instead of trapping.
    `kr216_machine`, `kr216_traps` and the five `kr216_fs_*` rows pass (7/7).
  - Not yet rerun: the full Windows suite after these last three changes and
    the final Linux/ARM64 gates; KR216-05/06 remain awaiting the owner's
    implement-vs-amend choice.

- **2026-12-22T18:11:06-08:00 — full Windows suite green at 1734/1734; timer
  interrupt work assigned.** The `kr32_unit_test_syscall_dispatch` row raised
  every row-count section by one (Windows 1734, Linux x64 1735, Linux
  sanitize 1733, ARM64 1732, sanitize-ARM64 1730). Full Windows Debug passed
  1734/1734 in 416 s. KR216-04 is verified; the owner's timer-interrupt design
  choices are recorded above and the kr216 owner is implementing vector 6,
  read-as-zero CONTROL/COMPARE, free-running counter documentation and tests.

- **2026-12-22T18:22:05-08:00 — kr216 timer interrupt implemented and verified.**
  Vector 6 delivery, compare-on-equality after the increment, free-running
  counter, pending latch cleared on delivery, bit1/I masking, trace and fault
  precedence, reset clearing, CONTROL/COMPARE read-zero and readable COUNTER
  are in. The initial run exposed a write16 split that read CONTROL/COMPARE
  as zero and erased the low byte; the RMW now uses the stored timer state for
  those three registers. All 96 `kr216_` rows pass, including the new timer
  tests. The documentation now declares kr216 ISA v1.1. DBG-05's loud-failure
  change also passes krdbg_unit.

- **2026-12-22T18:25:15-08:00 — DISP-02/06 fit fix verified.** `WindowConfig::fit`
  is the single knob; Win32 and SDL2 both stretch at false and letterbox at true,
  and hit-testing uses the same destination. The new Win32 GDI paint test and
  presenter tests are in; a C4459 shadowing warning was fixed. Windows build clean;
  krcm + all display-related rows 37/37.
- **2026-12-22T18:32:20-08:00 — full Windows suite green after timer/fit work.**
  Windows Debug: **1734/1734**, 410 s. Row counts unchanged by the timer/fit work.
- **2026-12-22T18:52:54-08:00 — word-only MMIO + kr32 serial RX/TX implemented.**
  kr32 now has RX 0x00, PEEK 0x08, TX 0x0C; aligned 32-bit register-window
  accesses only, narrow/unaligned/crossing accesses trap vector 5 before side
  effects, and the VRAM aperture remains byte-addressable. The planned default
  (32-bit write to RX ignored) is in place. kr216 accepts only aligned 16-bit
  listed-register accesses, calls the 16-bit handler once, and traps other
  widths/odd/unaligned/boundary crossings vector 4. kr232 only needed new
  machine-level regression tests. New row `kr32_unit_test_serial`;
  row-count sections are now Windows 1735, Linux x64 1736, sanitize 1734,
  ARM64 1733, sanitize-ARM64 1731. Integrated Windows build clean; all 213
  VM-family rows pass; full suite rerun started.
- **2026-12-22T19:06:27-08:00 — full Windows suite green after word-only MMIO.**
  Windows Debug: **1735/1735**, 807 s. The new `kr32_unit_test_serial` row and
  all VM/krc/krdbg rows pass.

- **2026-12-22T19:26:33-08:00 — KR232-03/-04/-08 and R6 ledger updates;
  final Windows pre-gate green.** `COPY_RECT` now reads ARG0 as an absolute
  aperture byte source, clamps the destination, validates the full source span,
  and copies through clip-sized scratch; the review/overlap/error tests pass.
  The null-build diagnostic now says `--display=null`; the stale
  `presenter-terms.md` alias claim and the guest wrapper comments were
  corrected. The two kr232 frame hashes were recaptured because
  `gfx_copy_rect(0,0,8,8)` is no longer a self-copy no-op:
  `kr232_kernel_calls` `8c4b0232f71aeb85` → `d2ba62c596a618c5` and
  `kr232_kernel_packages` `dcd5632bbc936425` → `057ec8b77f92cbe5`.
  All 43 `kr232_` rows pass; full Windows Debug **1735/1735**, 434 s.
  `gaps.md` gained G-266..G-270 for the review clusters; G-007 remains retired
  with kr16 (no live loader row) and G-010 is fixed; `migration.md` §7.2 now
  points to the live row-count table (1735/1736/1734/1733/1731).

- **2026-12-22T19:52:42-08:00 — clean-gate follow-ups: clang warning and kr232
  test isolation.** The first clean ARM64 sanitize attempt at b26dedb failed on
  `-Wunused-lambda-capture` in `debugger/src/core/target_catalog.cpp:1124`; the
  capture was removed and a full WSL `linux-clang-debug` build passed (rev
  45f2f65). The clean Windows Debug gate at 45f2f65 then exposed a pre-existing
  test-isolation race: `kr232_unit` and the separate `kr232_fs_sandbox_escape`
  row run in parallel and both used the fixed parent path
  `kr232-fs-tests/kr232-fs-outside.txt`. `TempRoot` now uses a PID-qualified
  sandbox parent; the formerly racy pair passed 20/20 concurrent repeats.
  Clean gates will rerun at the amended revision.

- **2026-12-22T20:49:42-08:00 — x64 clean gate PASS at `5c8cdc0`.** Evidence:
  `build/gate-x64/20261223T035328Z/` (`summary.txt` and per-row logs).
  - windows-msvc-debug 1735/1735
  - windows-msvc-release 1735/1735
  - linux-gcc-debug 1736/1736
  - linux-clang-debug 1736/1736
  - linux-sanitize 1734/1734
  - linux-gcc-release 1736/1736
  - canonical Windows `bin`/`bin/debug` and Linux mirror canonical collections
    refreshed/checked at `5c8cdc0ae6b8d87426701a6cb05a2cc48ab4d669`; tree clean.
  - ARM64 (separate split hosts): Bitsplit gcc-debug 1733/1733,
    clang-debug 1733/1733, gcc-release 1733/1733 PASS; BitWhiz
    linux-sanitize still running.

- **2026-12-22T21:23:31-08:00 — ARM64 clean gate PASS at `5c8cdc0`; all gates
  complete.** Evidence `build/gate-arm64/{bitwhiz,bitsplit}/5c8cdc0/` and the
  gate blocks added to `krc/implementation.md`.
  - BitWhiz linux-sanitize 1731/1731 (`[sanitize-arm64]`).
  - Bitsplit linux-gcc-debug 1733/1733, linux-clang-debug 1733/1733,
    linux-gcc-release 1733/1733 (`[arm64]`).
  - Canonical ARM64 collections refreshed/checked on Bitsplit after all four
    rows passed; worktrees clean at `5c8cdc0`, host mains untouched.
  - Together with `build/gate-x64/20261223T035328Z/`, every required Windows,
    Linux x64 and ARM64 row passes at the same verified code revision
    `5c8cdc0ae6b8d87426701a6cb05a2cc48ab4d669`, with canonical collections
    refreshed and checked.

- **2026-12-22T21:25:45-08:00 — independent final audit PASS.** The read-only
  gate verifier (task-16) confirmed repo state at `d3255d1` (parent `5c8cdc0`,
  clean tree, only the two Markdown gate records changed after the code
  revision): all six x64 rows and all four ARM64 rows match the row-count
  sections and pass, canonical Windows/Linux/ARM64 collections match
  `5c8cdc0`, and the local/remote evidence hashes agree. It found no mismatch
  or stale-log problem. The only qualifications were minor/pre-existing: ARM64
  canonical stamps say `platform=linux-x64` on aarch64, and the x64 row logs
  rely on the gate wrapper's clean-tree/revision headers rather than embedding
  the SHA in every row.
