# krdbg debugger — code review

**Date:** 2026-12-10
**Reviewer:** review-krdbg (delegated read-only review)
**Scope:** `debugger/src/` (core, dap, host, kdbg, platform: win32/sdl2/null, ui),
`debugger/include/krdbg/`, `debugger/surface/`, `debugger/apps/` (demo, settings_cli);
`debugger/tests/` and `debugger/goldens/` skimmed for coverage. `vm/*/src/adapter/` read
for context only (owned by the VM reviews). Context docs read first: root `AGENTS.md`,
`cli-contract.md` (debugger sections), `gaps.md`, `debugger/docs/guest-display-adapters.md`.
No files were modified; no builds were run.

## Overall impression

krdbg is in good shape for a teaching-machine debugger. The DAP server is defensive where
it matters — Content-Length parsing validates with `strtoll` plus a trailing-garbage check,
caps payloads at 64 MiB, and treats truncated headers as protocol failures
(`dap_server.cpp:375-422`); the synchronous run model with budget-stops-as-pause is a
deliberate, documented design (`dap_server.cpp:40-42`). The codebase is free of raw
`strcpy`/`sprintf`/`malloc` (the only unsafe-idiom hits are float bit-cast `memcpy`s, one
`std::free` matching `_dupenv_s`, and benign Win32 casts), COM lifecycle in the Win32
folder picker is correct including the `RPC_E_CHANGED_MODE` case, and test coverage is
broad: 30+ unit/scenario binaries, per-machine adapter suites, DAP driven against the real
binary in CTest, and per-platform golden hashes. The findings below are mostly edge cases
in argument quoting, run-to-line resolution, and SDL2 lifecycle sharing — nothing that
looks like corruption or a protocol break in the common path.

## Findings (ordered by severity)

### DBG-01 — Medium — "Run to line/address" on a line with no debug info burns the full instruction budget and freezes the UI

**Location:** `debugger/src/core/session.cpp:672-677` (`run_to_line`), `:442-457` (`run`),
`debugger/src/ui/surface.cpp:7981-7990` (context-menu action)

`run_to_line` adds a temporary line breakpoint and calls `run(kRunGuard)` (10,000,000
instructions). `Impl::add_line` resolves the breakpoint against the debug line table
(`session.cpp:330-341`), but if the file/line has no line record the breakpoint stays
`resolved == false` and `hit_breakpoint` silently skips it (`session.cpp:190-193`:
`if (breakpoint.resolved && breakpoint.address == pc)`). Nothing checks resolvability
before or during the run, so the session executes the entire 10M-instruction guard and
only then reports `StopKind::Budget`. Because the surface runs the guest synchronously in
the UI loop, the whole window is unresponsive for that duration, and the result is a
misleading "instruction budget" stop instead of "line not found". The context menu offers
RUN TO LINE on any line, including lines the disassembly view marks unresolved (the demo
harness explicitly renders "a line with no code … the unresolved marker",
`apps/demo/main.cpp:1426`).

**Suggested action:** Have `run_to_line`/`run_to_address` check the temporary breakpoint's
`resolved` flag (or have `add_line` report failure) and return a diagnostic stop
immediately when the target cannot be resolved; optionally surface that in the menu
action's result note.

### DBG-02 — Medium — Win32 argument quoting does not escape trailing backslashes

**Location:** `debugger/src/host/process.cpp:35-49` (`quote`), used by `run_process`
(`:97`)

`quote()` prefixes `"` with a backslash but never doubles backslashes, so an argument
ending in `\` produces `"C:\tools\"` — the closing quote is escaped and the Windows
command-line parser (`CommandLineToArgvW` rules) swallows it, shifting or merging
subsequent arguments. Toolchain/sysroot paths come from settings and user input, where a
trailing separator is a realistic value. The same function is used for every spawned
build tool invocation.

**Suggested action:** Implement the standard rule: for each run of *n* trailing
backslashes before a quote, emit *2n* backslashes (double them), then the quote. Alternatively
pass `lpCommandLine` built per the MSDN quoting algorithm and note the limitation in a
comment if trailing-backslash paths are declared unsupported.

### DBG-03 — Medium — SDL2 backend: global `SDL_Quit()` in the text window's destroy can tear down coexisting video windows; failure paths are inconsistent

**Location:** `debugger/src/platform/sdl2/window.cpp:171-185` (`SdlWindow::destroy`),
`:133-158` (`SdlWindow::create`), `:295-313` (`SdlVideoWindow::create`)

`SdlWindow::destroy()` calls `SDL_Quit()` whenever it destroys its window
(`:180-184`). `SDL_Quit` is process-global: the surface can own a text window plus a video
popout/display window created through the same SDL init (`surface.cpp:8860, 8894, 11221`
create video windows while the main window lives). Destroying the text window first
invalidates the video window's renderer underneath it. Separately, `SdlVideoWindow::create`
returns false when renderer creation fails but leaves `window_` alive (`:303-312`), and
`SdlWindow::create` returns false on texture-creation failure (`:157`) leaving window and
renderer alive; both rely on the caller eventually calling `destroy()` to avoid a leak,
and neither resets state consistently on the false path.

**Suggested action:** Track SDL init/quit ownership (init once at first window, quit at
last window destroy, or never call `SDL_Quit` while any window lives), and make every
false-returning create path tear down what it allocated before returning.

### DBG-04 — Low — `run_process` waits for pipe EOF before reaping the child; an inheriting grandchild can hang the build

**Location:** `debugger/src/host/process.cpp:136-154` (Win32), `:104-133` (POSIX)

Both platforms read the child's stdout/stderr pipes until EOF and only then
`WaitForSingleObject`/`waitpid`. If the child spawns a grandchild that inherits the write
end of the pipe (plausible when the build chain invokes `krc`/`krld`, which may spawn
assemblers/linkers), EOF does not arrive until the grandchild exits — a stuck descendant
hangs the debugger's build step with no timeout and no diagnostics. The POSIX path also
uses bare `fork`/`execv` without resetting signal dispositions in the child, so any
signal the debugger ignores is inherited by the build tool.

**Suggested action:** Read the pipes concurrently with the wait (or close the child's
copies and detect EOF via process exit), and add a bounded wait/timeout with a diagnostic
on stall. On POSIX, reset signal handlers to default in the forked child before `execv`.

### DBG-05 — Low — DAP `thread_id_for` maps every unknown context to thread id 1

**Location:** `debugger/src/dap/dap_server.cpp:343-354`

The 1-based index mapping is correct for the normal case (and deliberately normalizes
kr32's context 1 vs kr232's context 0), but the fallback `return 1` means two distinct
unknown contexts would collide on the same DAP thread id, and a client keying events by
thread id could conflate them.

**Suggested action:** Return a stable distinct id for unknown contexts (e.g. a synthetic
index past the current context count, or error out in `resolve_thread` before events are
emitted).

### DBG-06 — Low — DAP variable/frame reference tables grow without bound for the session lifetime

**Location:** `debugger/src/dap/dap_server.cpp:311` (`next_variables_reference = 100`),
`:888, 917, 945` (allocations), `frame_refs` population in `handle_stack_trace`

Every `variables`/`scopes`/`stackTrace` response allocates fresh references into
`variable_groups` and `frame_refs`; nothing ever evicts entries or reuses ids, so a long
interactive session (or a client that polls variables in a loop) grows these maps without
limit. Memory impact is small per entry, but the maps are never pruned even when the
client disconnects them.

**Suggested action:** Either document the growth as acceptable for the synchronous model,
or prune entries older than the last `variables` request per parent reference.

### DBG-07 — Low — `apps/demo/main.cpp` is a ~3,000-line single translation unit

**Location:** `debugger/apps/demo/main.cpp` (134 KB)

The harness mixes argument parsing, scripted interaction, screenshot rendering, and
project/editor simulation in one file. It works and is covered by goldens, but it is the
largest maintenance hotspot found in the review; splitting option parsing from the
scripted-run engine would make the harness easier to extend for future DAP rows.

**Suggested action:** Optional refactor; no correctness impact.

*Findings capped at 15; 7 reported, no truncation.*

## Checked, no issues found

- **DAP framing robustness:** `read_request` validates `Content-Length` with `strtoll`,
  rejects negative values, trailing garbage, missing headers, and enforces the 64 MiB cap
  (`dap_server.cpp:375-422`). The previously suspected `std::stoll` crash path does not
  exist — no `stoll`/`stoi`/`atoi` appears anywhere in `src/dap/`.
- **Synchronous run model:** continue/step run to completion inside the request handler;
  budget stops are reported as `paused` events and the header comment documents the model
  and the client re-continue contract (`dap_server.cpp:40-42, 1328-1352`). Not a bug.
- **variablesReference collisions:** globals use id 1, member/frame references start at
  100 (`dap_server.cpp:43, 311`); no overlap possible.
- **Breakpoint-skip semantics:** `resume_over_current_breakpoint` is invoked before every
  `run`/`run_to_line`/`run_to_address`/step entry point in both the DAP server and the
  surface (`surface.cpp:2728, 2762, 7984, 7987, 8222, 10641`), and `clear_breakpoint_skip`
  fires after the first executed instruction, so a program cannot re-trigger the stop it
  is resuming from.
- **Win32 folder picker COM lifecycle:** `CoInitializeEx` failure vs `RPC_E_CHANGED_MODE`
  handled, `CoTaskMemFree`/`Release` paired, `CoUninitialize` only when this call
  initialized (`win32/window.cpp:878-942`). Clipboard `GlobalLock`/`GlobalFree` and
  `CloseClipboard` pairing is correct (`:953-1012`).
- **Memory-unsafe idioms:** no raw `strcpy`/`sprintf`/`malloc`/`free` outside the benign
  sites noted above; `memcpy` uses are fixed-size or float bit-casts; SDL memory uses
  `SDL_free` consistently.
- **Shared guest display surface:** `GuestTextDisplay` validates all device inputs to the
  0..0xFFFF range, documents the `frame()` span lifetime contract, and the parity header
  (`tests/adapter_display_parity.h`) registers the family parity test per machine — the
  uniformity rule from `AGENTS.md` is mechanically enforced.
- **Picker shell quoting:** `shell_quote` in `include/krdbg/picker.h` uses the correct
  POSIX `'\''` idiom; zenity→kdialog fallback order matches `guest-display-adapters.md`.
- **`settings_cli`:** clean argument handling, schema-driven validation, distinct exit
  codes (`apps/settings_cli/main.cpp`).
- **Test/golden coverage:** per-machine adapter, scenario, and symbol suites; DAP driven
  against the real binary (`check_dap.cmake`, rows `krdbg_dap_kr232`/`krdbg_dap_kr32` per
  `cli-contract.md:238-239`); golden hashes maintained per platform (Windows and
  `-linux` variants), with the two x64-only visual goldens explicitly excluded on ARM64
  per `gaps.md` G-208.

## gaps.md cross-check

- **G-021** (kr216 guest stdio): still open as recorded — the file API and guest C
  wrappers are fixed (2026-12-02), guest stdio deferred within the 64 KiB address space.
  No new observation from the debugger side; kr216 stdio is a guest-runtime concern.
- **G-208** (ARM64 gate): recorded fixed with native 1266/1266 runs; the two x64-only
  krdbg goldens remain x64-only by design. Consistent with what the golden layout shows.
- **Observation (not a gap-register item):** `cli-contract.md:234-240` documents that
  `<vm> dbg --dap` is declared in the option table but not yet accepted — DAP is only
  reachable via `krdbg_demo --dap`. This is recorded as intentional surface-2 staging in
  the contract, so it is not re-reported as a finding, but it is the one place where the
  three VMs do not yet offer identical `dbg` capability.