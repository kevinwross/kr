# Master code review — VMs, krdbg, and host display stack

**Compiled:** 2026-12-10T11:52:13-08:00
**Mode:** read-only review. No source, build, or test file was modified; the only files
created are this review's reports. No code changes will be made without user approval.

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

### T2 — Family uniformity drift (cli-contract §9)

The contract requires identical option names, semantics, report formats, exit codes, and
diagnostic shapes across the three VMs; the review found kr32-specific drift:

- **KR32-06** — unknown `--display` enum values silently ignored (kr232/kr216 reject).
- **KR32-07** — guest exit code masked `& 0xFF` vs contract "verbatim" and kr232's
  tested whole-word behavior.
- **KR32-08** — `--display-source text` accepted but silently ignored (kr232/kr216 error).
- **DISP-01** — display service answers `-1` where the ABI spec mandates `-3` for unknown
  commands with words≠0.
- **DISP-02** — `WindowConfig::fit` honored on SDL2/Linux, silently dropped on Win32.
- **DBG-03** — SDL2 `destroy()` calls global `SDL_Quit()`, tearing down shared SDL state
  other live windows depend on.

### T3 — Documented behavior implemented incorrectly or unstably

- **KR216-01 (High)** — 0xFF22 reset write resumes at the wrong PC (documented ISA §14
  operation broken; previously audited, still present). *Verified.*
- **KR216-02 / KR216-04** — MMIO aliasing instead of trapping; SYS traps commit partial
  transfers before trapping (ISA §13/§14 deviations).
- **DBG-01** — run-to-line on unresolved lines burns the 10M-instruction guard and
  freezes the UI with a misleading "budget" stop.
- **DBG-02 (Medium)** — Win32 argument quoting doesn't escape trailing backslashes →
  corrupted command lines for paths ending in `\`. *Verified.*

### T4 — Stale documentation, dead code, and register hygiene

- `gaps.md` **G-007** cites a nonexistent shared loader (`krcm/include/krcm/loader.h`) —
  stale entry, not a regression; **G-010** (`--cycles`) is moot (option gone from the
  family schema) and can be closed or re-scoped.
- Dead/retired code still compiled: kr32 OS-loading paths (sanctioned by the 2026-12-05
  decision but worth a keep/remove decision), `SdlWindow::destroy` unreachable via normal
  shutdown, presenter `fit_` dead member (DISP-02), stale "surface 1 grammar" comment
  (KR216-10).
- Several stale comments/misleading diagnostics listed per-area (KR32-10..14, KR232-06..10,
  KR216-09/10, DISP-11/12).

## Findings index

### kr32 (14) — detail in [vm-kr32.md](vm-kr32.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| KR32-01 | High | Guest-controlled Read/Write count reaches host allocation unvalidated (~4 GiB / bad_alloc) | `vm/kr32/src/vm/host.cpp:218-273` |
| KR32-02 | Medium | Byte/halfword MMIO does full-word RMW with real device side effects (serial/keyboard/timer) | `vm/kr32/src/core/machine.cpp:268-309` |
| KR32-03 | Medium | Container reader reserves before validating counts; unchecked getters; size_t overflow on 32-bit | `vm/kr32/src/core/container.cpp:78-80` |
| KR32-04 | Medium | `load_into` lets crafted section offsets/sizes overwrite ROM region | `vm/kr32/src/vm/vm_run.cpp:63-137` |
| KR32-05 | Medium | Graphics device uint32 overflows; signed-overflow UB; guest-triggerable hang loop | `vm/kr32/src/core/devices.cpp:663,702-710` |
| KR32-06 | Medium | Unknown `--display` enum values silently ignored (uniformity) | `vm/kr32/src/app/app.cpp:200-206` |
| KR32-07 | Medium | Guest exit code masked `& 0xFF` vs contract "verbatim" (uniformity) | `vm/kr32/src/app/vm_run.cpp:512-514` |
| KR32-08 | Medium | `--display-source text` accepted but silently ignored (uniformity) | `vm/kr32/src/app/app.cpp:202-205` |
| KR32-09 | Medium | Disassembler/executor disagree on compact-form register field | `vm/kr32/src/dis/` vs `vm/kr32/src/vm/executor.cpp` |
| KR32-10 | Low | Fault-report "vm halted" message unreachable | `vm/kr32/src/debug/report.cpp:36-40` |
| KR32-11 | Low | `--stats` output omits machine/ISA header present in `--trace` | `vm/kr32/src/app/vm_run.cpp:463-498` |
| KR32-12 | Low | `--break` address parsing rejects contract's "decimal or 0x prefix" forms | `vm/kr32/src/commands/commands.cpp:53-58` |
| KR32-13 | Low | No test pins MemCopy/MemFill count/address range validation | `vm/kr32/tests/unit/host_test.cpp` |
| KR32-14 | Low | Retired OS-loading code still compiled (sanctioned; decision requested) | `vm/kr32/src/app/app.cpp:298-304` |

### kr232 (10) — detail in [vm-kr232.md](vm-kr232.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| KR232-01 | **Critical** | GPH1 UPLOAD: unchecked per-pixel writes + `w*4u` wrap → guest-triggerable host heap corruption | `vm/kr232/src/devices.cpp:273-302` |
| KR232-02 | High | COPY_RECT_STRIDED: same `w*4u` wrap → unchecked OOB heap reads + uncaught bad_alloc | `vm/kr232/src/devices.cpp:241-272` |
| KR232-03 | Medium | No `w*h` bound before pixel-vector allocation → uncaught bad_alloc DoS | `vm/kr232/src/devices.cpp:116-122` |
| KR232-04 | Medium | SET_SURFACE accepts out-of-aperture geometry; PUT/PRESET pass unchecked offsets to `put()` | `vm/kr232/src/devices.cpp:207-239` |
| KR232-05 | Low | Disassembly/execution mismatch for compact opcode 22 (Rb=R0 rule) | decoder vs executor |
| KR232-06..10 | Low | Stale comments, misleading diagnostic string, dead fallback code, test-coverage gaps (graphics ops, compact-form rules) | see section report |

### kr216 (10) — detail in [vm-kr216.md](vm-kr216.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| KR216-01 | High | 0xFF22 reset write resumes at wrong PC (`pc_set_` cleared; step loop overwrites reset vector) | `vm/kr216/src/machine.cpp:49-68, 910` |
| KR216-02 | Medium | MMIO odd/unlisted addresses alias via `& 0xFFFE` instead of trapping (ISA §14) | `vm/kr216/src/machine.cpp:248-327` |
| KR216-03 | Medium | nobits section size unvalidated → uint32 overflow + ~4B-iteration load loop (DoS) | `vm/kr216/src/image.cpp:131` |
| KR216-04 | Medium | SYS 1/2/4 commit partial transfer before trapping instead of negative R2 (ISA §13) | `vm/kr216/src/machine.cpp:545-654` |
| KR216-05 | Low | Timer enable bit 0xFF14 ignored | `vm/kr216/src/machine.cpp` |
| KR216-06 | Low | Timer reads return stored values vs ISA "return 0" | `vm/kr216/src/machine.cpp` |
| KR216-07 | Low | Unreachable "headless" `--display` alias (surface-2 enum enforced at parse) | CLI layer |
| KR216-08 | Low | strtoul without ERANGE check | `vm/kr216/src/app/vm_run.cpp:107,112` |
| KR216-09 | Low | src216/README.md stale krcompiler paths | `vm/kr216/src216/README.md` |
| KR216-10 | Low | Stale "surface 1 grammar" comment | `vm/kr216/src/app/vm_run.cpp:5` |

Note: `src216/` was confirmed to be legitimate guest code, not a stale duplicate of `src/`.

### krdbg debugger (7) — detail in [debugger-krdbg.md](debugger-krdbg.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| DBG-01 | Medium | Run-to-line/address on unresolved lines burns full 10M guard, freezes UI, misleading stop | `debugger/src/core/session.cpp:672-677` |
| DBG-02 | Medium | Win32 `quote()` doesn't escape trailing backslashes → corrupted command lines | `debugger/src/host/process.cpp:35-49` |
| DBG-03 | Medium | `SdlWindow::destroy()` global `SDL_Quit()` tears down shared SDL state; leaks on false-return | `debugger/src/platform/sdl2/window.cpp:171-185, 295-313` |
| DBG-04 | Low | Pipe-EOF-before-wait hang risk in `run_process` | `debugger/src/host/process.cpp` |
| DBG-05 | Low | DAP unknown-context thread-id fallback collision | `debugger/src/dap/` |
| DBG-06 | Low | Unbounded DAP variable/frame reference tables | `debugger/src/dap/` |
| DBG-07 | Low | 3k-line demo harness (maintainability) | `debugger/apps/demo/main.cpp` |

Verified clean by the reviewer: DAP framing is validated with a 64 MiB cap (no `stoll`
crash); COM folder picker/clipboard cleanup correct; breakpoint-skip semantics consistent
across DAP and surface. `<vm> dbg --dap` not-yet-accepted is documented intentional
staging (`cli-contract.md:234-240`), not re-reported.

### krcm display stack (12) — detail in [display-krcm.md](display-krcm.md)

| ID | Sev | Title | Location |
|---|---|---|---|
| DISP-01 | Medium | Unknown command with words≠0 answers `-1`; ABI spec §4 mandates `-3` | `krcm/src/display/display_service.cpp:55-57` |
| DISP-02 | Medium | Win32 backend stores then ignores `WindowConfig::fit` (SDL2 honors it) | `krcm/src/presenter/backends/win32_presenter.cpp` |
| DISP-03 | Medium | Presenter silently drops oversized text modes; diff state advanced before drop → sticky blank window | `krcm/src/presenter/` |
| DISP-04 | Low | Off-by-one guard backstopped by `DisplayMemory` contract | display service |
| DISP-05 | Low | GetKey discards + burns poll | display service |
| DISP-06 | Low | Duplicate `fit` knobs (API design) | presenter |
| DISP-07 | Low | Non-BMP input handling | presenter |
| DISP-08 | Low | SDL teardown ownership | presenter |
| DISP-09 | Low | Resize-unit staleness | presenter |
| DISP-10 | Low | Two test gaps | tests |
| DISP-11/12 | Low | Stale/misleading comments | various |

No memory-safety defects or UB found in the display stack; all guest-facing paths are
bounds-checked.

## Suggested action list (for approval — nothing changes yet)

**P0 — memory safety / crashes (guest-triggerable):**
1. KR232-01, KR232-02, KR232-03, KR232-04 — harden GPH1 graphics validation (64-bit
   products, full-span bounds checks, sticky ERROR + negative tests).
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
10. KR32-06/07/08 — align kr32 enum handling, exit-code reporting, `--display-source`
    with kr232/kr216 and cli-contract §9.
11. DISP-02 — implement or reject `fit` on Win32 (pick one, document).
12. DBG-03 — scope SDL teardown to the window's own resources.
13. KR32-02 — MMIO narrow-access semantics decision (document or fix).

**P3 — hygiene (batch opportunistically):**
14. gaps.md register updates: add rows for the T1 cluster and KR232-05; close/re-scope
    stale G-007 and moot G-010.
15. KR32-09 disasm/executor agreement; stale comments and dead code sweep (KR32-10..14,
    KR232-06..10, KR216-05..10, DISP-04..12); test-coverage additions listed per area.

## Verification notes (lead spot-check)

Re-verified directly against source on 2026-12-10:
- KR232-01/02: confirmed — `devices.cpp:279` and `:246` compute `w * 4u` in 32-bit;
  UPLOAD's per-pixel write offset (`:293-298`) is never checked against stride or
  aperture; COPY_RECT_STRIDED reads `memory[at]` unchecked (`:260`).
- KR32-01: confirmed — `host.cpp:228` and `:256` build `std::vector<char> buffer(count)`
  with guest-controlled `count`, no bound; `range_overflows` helper exists but unused here.
- KR216-01: confirmed — `machine.cpp:296-298` calls `reset()` on 0xFF22 write; `reset()`
  clears `pc_set_` (`:55`) after loading the reset vector into r[14] (`:63`); the step
  loop then overwrites r[14] with `current_pc_ + current_length_` (`:910`).
- DBG-02: confirmed — `process.cpp:35-49` escapes `"` but never doubles backslashes.

**No code was changed. All items above await user approval before any fix work begins.**