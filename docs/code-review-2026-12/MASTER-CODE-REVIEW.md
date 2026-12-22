# Master code review — VMs, krdbg, and host display stack

**Compiled:** 2026-12-10T11:52:13-08:00
**Re-verified:** 2026-12-22T15:26:16-08:00 against HEAD `1cdb6b0a` — all 53 findings
still valid; see [Re-verification (2026-12-22)](#re-verification-2026-12-22).
**Mode:** read-only review. No source, build, or test file was modified; the only files
created or updated are this review's reports. No code changes will be made without user
approval.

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
| KR32-03 | Medium | Container reader reserves before validating counts; 32-bit size_t overflow bypasses bounds check | `vm/kr32/src/core/container.cpp:33-43, :289-296, :316` |
| KR32-04 | Medium | `load_into` does not validate section addresses; a crafted container can overwrite ROM | `vm/kr32/src/core/container.cpp:388-413` |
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
| KR232-05 | Low | Disassembly/execution mismatch for compact opcode 22 (Rb=R0 rule; kCompactMem index 8) | `vm/kr232/src/devices.cpp:99-120` (was :92-113) |
| KR232-06 | Low | Dead reset-fallback code | `vm/kr232/src/devices.cpp:206-209` (was :174-177) |
| KR232-07 | Low | Stale page comment | `vm/kr232/src/devices.cpp:42, :43-53` |
| KR232-08 | Low | `--display=headless` silently accepted | `vm/kr232/src/app.cpp:287-288` |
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
| DBG-01 | Medium | Run-to-line/address on unresolved lines burns full 10M guard, freezes UI, misleading stop | `debugger/src/core/session.cpp:702-707, :461-490`; `debugger/surface/surface.cpp:11150-11178, :11218-11227` |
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
| DISP-02 | Medium | Win32 backend stores then ignores `WindowConfig::fit` (SDL2 honors it) | `krcm/src/presenter/backends/win32_presenter.cpp:94, :110, :313` |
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