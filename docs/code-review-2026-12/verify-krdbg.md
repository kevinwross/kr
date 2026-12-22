# krdbg code-review re-verification — DBG-01..DBG-07

- **Re-verified at:** HEAD `1cdb6b0` (`1cdb6b0aad6373c1991e728701f74961ca8228e6`, "Add 2026-12 code review…")
- **Original review:** `docs/code-review-2026-12/debugger-krdbg.md`, written against `85f607e`, dated 2026-12-10
- **Verified at:** 2026-12-22T15:01:29-08:00
- **Method:** read-only source inspection (read / grep / `git log` / `git diff`). 156 commits landed since `85f607e`, including a large debugger rework (`git diff --stat 85f607e..HEAD -- debugger/`: 191 files, +34012/−11085). Line numbers below are current-HEAD; `debugger/src/host/process.cpp` is **byte-identical** to the reviewed commit (empty `git diff`, no commits touch it).

## Verdict summary

| Finding | Severity | Verdict | Note |
|---|---|---|---|
| DBG-01 — Run-to-line/address on a line with no debug info burns the budget + freezes UI | Medium | **STILL VALID** | Line drift; `resolve()` was reworked for cloned functions but no resolvability gate was added |
| DBG-02 — Win32 argument quoting does not escape trailing backslashes | Medium | **STILL VALID** | File byte-identical; no drift |
| DBG-03 — SDL2 global `SDL_Quit()` in text-window destroy tears down coexisting video windows; inconsistent failure paths | Medium | **STILL VALID** | Line drift; all cited paths behaviorally unchanged |
| DBG-04 — `run_process` waits for pipe EOF before reaping; an inheriting grandchild can hang the build | Low | **STILL VALID** | File byte-identical; no drift |
| DBG-05 — DAP `thread_id_for` maps every unknown context to thread id 1 | Low | **STILL VALID** | Line drift; function unchanged |
| DBG-06 — DAP variable/frame reference tables grow without bound | Low | **STILL VALID** | Line drift; no eviction added |
| DBG-07 — `apps/demo/main.cpp` is a ~3,000-line single translation unit | Low | **STILL VALID** | Worse: file is now 4,225 lines / 188 KB |

**Counts:** STILL VALID 7 · FIXED 0 · PARTIAL 0 · NO LONGER APPLICABLE 0.
**Status changes:** none. All seven findings from the 2026-12-10 review remain open at HEAD. The 156-commit rework added features (pickers, registers, project workflow, display viewports, instruction help, guest-sleep handling, cloned-function breakpoints) but did not address any of these findings.

---

## Per-finding evidence

### DBG-01 — STILL VALID (line drift)
Original: `session.cpp:672-677` (`run_to_line`), `:442-457` (`run`), `surface.cpp:7981-7990` (menu action).
Current:
- `kRunGuard = 10'000'000` — `session.cpp:19` (unchanged).
- `run_to_line` — `session.cpp:702-707`: `add_line(file, line, true)` → `run(kRunGuard)` → `remove_breakpoint`; **no `resolved` check**. (`run_to_address` `:695-700` likewise.)
- `run` — `session.cpp:461-490`: loops `executed < budget` checking only `pause_requested` (`:473`) and `breakpoint_at` (`:477`); **no resolvability early-out**.
- `add_line` — `session.cpp:360-371`: calls `resolve()` (`:368`) but never reports failure.
- `resolve` — `session.cpp:152-191`: rewritten to collect one address per cloned function, but an unmatched file/line still leaves `addresses` empty and `resolved == false` (`:153`, `:187-190`) — the rewrite does **not** add a resolvability gate.
- `hit_breakpoint` — `session.cpp:212-229`: skips unresolved breakpoints (`if (breakpoint.resolved && std::find(addresses…) != end())`, `:218-221`); same semantics as the original `:190-193`.
- UI trigger intact: `build_context_menu` — `surface.cpp:11150-11178` offers "RUN TO LINE" on **any** line; `MenuAction::RunTo` — `surface.cpp:11218-11227` calls `session->run_to_line(menu_file, menu_line)` (`:11222`) with no resolvability guard.

Justification: an unresolved line still arms a breakpoint that `hit_breakpoint` silently skips, so `run_to_line` executes the full 10M-instruction guard before reporting a misleading `StopKind::Budget`, freezing the synchronous UI loop — exactly as reported.

### DBG-02 — STILL VALID (no drift; file byte-identical)
Original: `process.cpp:35-49` (`quote`), used by `run_process` (`:97`).
Current: `quote` — `process.cpp:35-49` escapes `"` as `\"` (`:41-42`) but **never doubles backslashes**. Used by `run_process` at `:77` (executable) and `:80` (each argument). (The original's "`:97`" use-site is off — line 97 is blank; the command-line build is `:77-81`.)

Justification: an argument ending in `\` still yields `"C:\tools\"` with the closing quote escaped, shifting/merging subsequent arguments under `CommandLineToArgvW` rules. File unchanged since review.

### DBG-03 — STILL VALID (line drift; cited code behaviorally unchanged)
Original: `window.cpp:171-185` (`SdlWindow::destroy`), `:133-158` (`SdlWindow::create`), `:295-313` (`SdlVideoWindow::create`); `surface.cpp:8860, 8894, 11221`.
Current:
- `SdlWindow::destroy` — `window.cpp:327-344`: still calls process-global `SDL_Quit()` (`:342`) whenever it destroys its window; only addition is clearing `g_active_window` (`:328-330`).
- `SdlWindow::create` — `window.cpp:288-314`: texture-failure path still `return texture_ != nullptr` (`:313`), returning false with window/renderer/SDL-init left alive; only addition is `g_active_window = this` (`:312`).
- `SdlVideoWindow::create` — `window.cpp:574-592`: byte-identical to the original — renderer failure returns false leaving `window_` alive (`:591`); `window_ == nullptr` returns false leaving `SDL_Init` outstanding (`:583`).
- Coexistence scenario unchanged: the surface still creates video/display windows via `platform::create_video_window()` at `surface.cpp:12255`, `:12289`, `:14889` while the text window lives.

Justification: destroying the text window first still calls `SDL_Quit()` and invalidates a coexisting video window's renderer underneath it, and both cited false-return leaks remain. The 430-line sdl2 rework touched viewport/aspect-ratio code, not SDL init/quit ownership or these failure paths.

### DBG-04 — STILL VALID (no drift; file byte-identical)
Original: `process.cpp:136-154` (Win32), `:104-133` (POSIX). *(The original line labels were imprecise — "136-154" lands in the POSIX-child region and "104-133" straddles the Win32 tail — but the file is unchanged, so the defect sits at the correct current locations below.)*
Current:
- Win32: reads the pipe to EOF (`ReadFile` loop `:100-104`) and only then `WaitForSingleObject(process.hProcess, INFINITE)` (`:105`).
- POSIX: reads to EOF (`::read` loop `:148-150`) and only then `waitpid(child, &status, 0)` (`:153`).
- POSIX child (`:126-144`) uses bare `fork`/`execv` (`:119`, `:142`) with **no signal-disposition reset** before `execv`.

Justification: a grandchild inheriting the pipe write end still defers EOF until it exits, hanging the build with no timeout and no diagnostics; ignored signals are still inherited by the build tool. File unchanged since review.

### DBG-05 — STILL VALID (line drift; function unchanged)
Original: `dap_server.cpp:343-354`.
Current: `thread_id_for` — `dap_server.cpp:344-355`: 1-based index mapping with fallback `return 1` (`:354`). The dap diff (source-text include, `entry.value` assign, `handle_source` normalization, `report_stop` addresses vector, `handle_continue` sleep loop) did not touch this function.

Justification: two distinct unknown contexts still collide on the same DAP thread id 1, and a client keying events by thread id can conflate them.

### DBG-06 — STILL VALID (line drift; no eviction added)
Original: `dap_server.cpp:311` (`next_variables_reference = 100`), `:888, 917, 945` (allocations), `frame_refs` population in `handle_stack_trace`.
Current: `next_variables_reference = 100` — `dap_server.cpp:312`; allocations at `:889-890`, `:918-919`, `:946-947`; `frame_refs` populated in `handle_stack_trace`. A grep for `.erase`/`.clear()`/prune/evict over `variable_groups`/`frame_refs` finds nothing (only unrelated `wanted.erase` at `:1105` and `current.clear()` at `:1139`).

Justification: every `variables`/`scopes`/`stackTrace` response still allocates fresh references and nothing ever evicts or reuses ids, so the maps grow for the session lifetime.

### DBG-07 — STILL VALID (worse; file grew)
Original: `apps/demo/main.cpp` (134 KB, ~3,000 lines).
Current: `apps/demo/main.cpp` is **4,225 lines / 188,523 bytes** — larger than at review. It still holds argument parsing (`:2315-2531`), the scripted-run engine (`namespace krdbg::embed { int run(…) }`, `:2626-4225`), screenshot/PPM rendering (`:4029`), and project/editor simulation in one translation unit. `apps/demo/entry.cpp` is a 13-line shim (`main` → `krdbg::embed::run`), not a disaggregation.

Justification: the single-large-TU maintainability hotspot persists and has grown; no correctness impact, as the original noted.