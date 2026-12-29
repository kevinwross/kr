# krdbg — Implementation Plan

**Status:** APPROVED 2026-11-20T03:04:50-08:00 by kevinwross. M0–M6 are complete
and released as 0.2.0; the kr216 and kr232 adapters are post-0.2.0 work on
`main`.
**Design of record:** [PLAN.md](PLAN.md). If this file and `PLAN.md` disagree,
`PLAN.md` wins and this file is corrected.
**Platforms:** Windows x64, Linux x64 (WSL), Linux ARM64 (Raspberry Pi).
**Golden policy:** Windows and Linux x64 must match the committed frame hash;
ARM64 runs the functional checks and may keep a separate hash.
**CI policy:** there is no hosted CI. The gates are `scripts/gate-windows.ps1` on Windows, `scripts/gate-linux.sh` in WSL, `scripts/gate-linux-arm64.sh` on BitWhiz, and `scripts/check-two-adapters.ps1` for the two-adapter tree; packaging is `scripts/package-windows.ps1` and `scripts/package-linux-tarball.sh`, run by hand at a tag.
ARM64 is verified by the family gate on BitWhiz
(`../kr232/scripts/check-arm64.ps1`), which runs `scripts/gate-linux-arm64.sh`
and reports `ARM64 CHECKS`; it is not a GitHub Actions job.
**Repository:** initialized and pushed in M0.0 (`6106cfe`); see §2.

---

## 0. How to use this file

### Checkboxes

- Every task and gate check is a `- [ ]` item.
- A task is checked only when its code, test and documentation are complete and
  the evidence exists.
- A gate check is checked only after the command was run and its real result was
  recorded in §9. Expected output is never recorded as evidence.
- A milestone is complete only when its gate is fully checked and the status
  table in §1 says `done`.
- A blocked task keeps its checkbox empty and gains a line:
  `BLOCKED: <condition> — <what is needed>`.
- Never mark a check passing from memory, from a previous run on another commit,
  or because it is “obvious”.

### Task and gate IDs

- Tasks are `M<milestone>.<n>`: `M0.1`, `M2.4`, `M5.2`.
- Gate checks are `G<milestone>.<n>`: `G0.1`, `G3.4`.
- Gate scripts are the only place platform commands live. `AGENTS.local.md`
  records the same commands for humans; the gate script is authoritative.
- When a task completes, change its `- [ ]` to `- [x]` and add a one-line
  evidence note under the task: command, platform, result.

### Interface and documentation rules

- Any change to `target.h`, `session.h`, `settings.h` or `surface.h` updates
  `PLAN.md` in the same change, before the code.
- `krdbg_ui` depends on `krdbg_core`; never the reverse. Neither depends on a VM.
- `src/ui` and `include/krdbg` contain no VM types, register numbers,
  instruction widths, address widths, or `if (target == …)`.
- A UI change adds or updates a golden hash in the same change, from M0 onward.
- `AGENTS.local.md` is updated with the real build/test/gate commands as soon as
  M0 creates them. Until then, no command is claimed to exist.

### Gate and platform policy

| Platform | Required at which gates | Evidence |
|---|---|---|
| Windows x64 | G0–G6 | `scripts/gate-windows.ps1` |
| Linux x64 (WSL) | G0–G6 | `scripts/gate-linux.sh` |
| Linux ARM64 (Pi) | G0 and G6 required; G1–G5 tracked | `scripts/gate-linux-arm64.sh` via `../kr232/scripts/check-arm64.ps1` |
| Hosted CI | none | No GitHub Actions; the gate scripts above are the checks |
| ARM64 family gate (BitWhiz) | G0 and G6 | `../kr232/scripts/check-arm64.ps1`; `docs/ci-arm64.md` |

A gate fails if any required platform fails. ARM64 evidence between M0 and M6 is
recorded but does not block a milestone unless the gate says it does.

---

## 1. Milestone status

| Milestone | Gate | Estimate | Status |
|---|---|---|---|
| M0 — Skeleton, platforms, visual baseline | G0 | 1–2 weeks | `[x] done` |
| M1 — Debug core and KDBG | G1 | 2 weeks | `[x] done` |
| M2 — Full surface, settings, video, Windows presenter | G2 | 4–5 weeks | `[x] done` |
| M3 — KR32 vertical slice | G3 | 2 weeks | `[x] done` |
| M4 — KR16 second architecture | G4 | 2 weeks | `[x] done` |
| M5 — Compiler pipeline and tool settings | G5 | 2–3 weeks | `[x] done` |
| M6 — Packaging, ARM64 release, post-v1 | G6 | 2+ weeks | `[x] done` |
| M7 — Working kr232 debugger | G7 | 6–7 weeks | `[x] complete` |

M6's release gate is closed. The post-v1 items in M6.6 remain open and do not
block 0.2.0. M7 is the post-0.2.0 milestone that turns the M0–M6 surface into a
working kr232 debugger; its plan is `docs/working-debugger-plan.md` and its tasks
are §8.2.

Dependencies:

```
M0 ──► M1 ──► M2 ──► M3 ──► M4 ──► M5 ──► M6 ──► M7
              └─────► M5 (can start after M3)
```

M1 needs `krc::debug` or the vendored bootstrap. M3 needs the KR32 adapter.
M4 needs the KR16 adapter and the `.kr16` debug decision. M5 needs the build
chain. M6 needs an ARM64 gate entry for the release revision. M7 needs the
kr232 adapter, the compiler package and the `../kr232` tree; it does not need
the DAP front end.

---

## 2. M0 — Skeleton, platforms, visual baseline

**Goal:** a CMake project that builds and tests on Windows x64, WSL x64 and
ARM64; a portable `Canvas`; working Win32 GDI and SDL2 presenters; a fake target;
the empty/loaded surface shell; a headless PPM and stable hash. No VM code yet.

### M0.0 Repository and baseline

- [x] **M0.0.1** Create the repository: `git init`, default branch, `.gitignore`
      for build trees, IDE files, local captures and local settings. This step is
      only run after the user's explicit go-ahead.
- [x] **M0.0.2** Add `README.md` with one paragraph of purpose and a link to
      `PLAN.md`; do not restate the plan.
- [x] **M0.0.3** Commit the initial tree: `PLAN.md`, `implementation.md`,
      `AGENTS.md`, `AGENTS.local.md`, `README.md`, `.gitignore`. No product code
      in this commit.
- [x] **M0.0.4** Configure `origin` as
      `https://github.com/kevinwross/krdbg.git` and push the initial commit.
- [x] **M0.0.5** Confirm the repository is clean and the commit contains no
      build artefacts or secrets.

Evidence: initial commit `6106cfe`; `git status --short --branch` reports
`## main...origin/main`; `git ls-remote --heads origin` reports the same commit
on `refs/heads/main`.

### M0.1 CMake skeleton

- [x] **M0.1.1** Top-level `CMakeLists.txt`: C++20, warnings-as-errors option,
      static libraries, no VM dependencies.
  Evidence: `CMakeLists.txt` sets C++20 and a `krdbg_warnings` target (`/W4 /permissive- /WX`, `-Wall -Wextra -Wpedantic -Werror`, `-ffp-contract=off`); Windows Debug/Release and WSL x64 builds passed.
- [x] **M0.1.2** Targets: `krdbg_core`, `krdbg_kdbg`, `krdbg_ui`,
      `krdbg_platform_win32`, `krdbg_platform_sdl2`, `krdbg_platform_null`,
      `krdbg_tests`, `krdbg_demo`.
  Evidence: all eight targets are declared; every build in §9 linked them. `krdbg_kdbg` is an interface target until the M1 translation lands.
- [x] **M0.1.3** `CMakePresets.json`: `windows-msvc`, `linux-wsl`,
      `linux-arm64`; Debug and Release where applicable.
  Evidence: `windows-msvc`, `windows-msvc-release`, `linux-wsl`, `linux-wsl-release`, `linux-arm64` and `linux-arm64-release` are declared; the Windows and WSL presets configured and built here, and the ARM64 presets ran on BitWhiz (G0.3).
- [x] **M0.1.4** Compile definitions for platform selection; no `#ifdef` in
      surface code.
  Evidence: `KRDBG_PLATFORM` selects the presenter in CMake and each platform library supplies `create_window()`; `src/ui` and `include/krdbg` contain no platform `#ifdef`, enforced by the boundary check.
- [x] **M0.1.5** A platform-boundary check that fails if `windows.h`, `SDL2.h`,
      GDI types, or VM headers appear in `src/ui` or `include/krdbg`.
  Evidence: `cmake -DROOT=... -P cmake/check-platform-boundary.cmake` printed `platform boundary: 13 UI/public files clean` on Windows and WSL; CTest `platform_boundary` passes.
- [x] **M0.1.6** Empty test target with one trivial test, so CTest is wired.
  Evidence: CTest `krdbg_unit` runs `krdbg_tests`; 2/2 CTest entries passed on Windows Debug/Release and WSL x64.

### M0.2 Third-party and fonts

- [x] **M0.2.1** Vendor `stb_truetype.h` with its license and provenance.
  Evidence: `third_party/stb/stb_truetype.h` is v1.26 unchanged, with the licence text in the header and `third_party/stb/README.md` recording the source.
- [x] **M0.2.2** Embed Inter Regular/Bold and JetBrains Mono Regular with OFL
      licenses and a generation script; same fonts as KR32.
  Evidence: three subset TTFs and the two OFL texts are in `third_party/fonts/`; `embed_fonts.py` generated `src/ui/embedded_fonts.cpp` and `.h`, and `subset.sh` documents regeneration.
- [x] **M0.2.3** Linux: find system SDL2; fail configuration with a clear
      message if absent. Windows: do not require or link SDL2.
  Evidence: `find_package(SDL2 CONFIG QUIET)` with a `pkg-config` fallback and `FATAL_ERROR` when neither resolves; Windows never calls either and links only `user32`/`gdi32`.
- [x] **M0.2.4** Add a dependency/license index under `third_party/` or
      `docs/`; no unlicensed assets.
  Evidence: `docs/licenses.md` lists every asset, version, licence, location and provenance.

### M0.3 Canvas

- [x] **M0.3.1** `Color`, `Rect`, `FontRole`, `Canvas` with `clear`, `fill`,
      `frame`, `line`, `pixel`, `text`, `text_width`, `text_height`,
      `pixel_at`, `hash`.
  Evidence: `include/krdbg/canvas.h` and `src/ui/canvas.cpp` implement every operation; the canvas tests exercise each one.
- [x] **M0.3.2** ARGB8888 packing, alpha blending, clipping at window edges.
  Evidence: `canvas_alpha_blends_over_the_destination` and `canvas_clips_rectangles_at_the_edge` pass.
- [x] **M0.3.3** TTF glyph atlas for the four roles: UI 14, UI bold 14, mono 15,
      mono small 13; deterministic rasterization.
  Evidence: `shared_fonts()` loads the three embedded faces into roles 14/14/15/13; text tests pass and the empty/loaded hashes are identical under MSVC and GCC.
- [x] **M0.3.4** PPM (P6) writer and stable FNV/hash; no image library.
  Evidence: `write_ppm` and FNV-1a `hash()`; `canvas_ppm_header_and_bytes_are_p6` and `canvas_hash_is_stable_and_pixel_sensitive` pass.
- [x] **M0.3.5** Unit tests: fill/frame coordinates, text width, pixel hash
      stability, PPM header and bytes.
  Evidence: eight `test_canvas.cpp` cases passed on Windows and WSL x64 (see §9).

### M0.4 Platform windows

- [x] **M0.4.1** `IWindow` and `Event` (`Quit`, `Resize`, `KeyDown`, `KeyUp`,
      `MouseDown`, `MouseUp`, `MouseMove`, `Wheel`), file dialog and clipboard
      stubs.
  Evidence: `include/krdbg/window.h` declares the events, `IWindow`, `create_window()`, `open_file_dialog()` and `clipboard_text()`; the null presenter test passes.
- [x] **M0.4.2** Minimal Win32 GDI presenter: create window, present the
      software Canvas with `StretchDIBits`, map keys/mouse/resize, clean
      shutdown.
  Evidence: `src/platform/win32/window.cpp` presents with top-down `StretchDIBits`; a `krdbg_demo --state loaded` window captured at 1456x939 (1440x900 client) on 2026-11-20.
- [x] **M0.4.3** SDL2 presenter for Linux: one window, ARGB texture, event
      mapping, clean shutdown.
  Evidence: `src/platform/sdl2/window.cpp` built on WSL; `cd build/linux-wsl && DISPLAY=:0 ./krdbg_demo --state loaded` from `wsl -e sh -lc` opened a `krdbg (Ubuntu)` window and was captured as `shots/g0-4-wsl.png` (1516x997, non-blank). WSLg supplies `DISPLAY=:0`, `WAYLAND_DISPLAY=wayland-0` and `/mnt/wslg`.
- [x] **M0.4.4** Null/headless presenter for tests; no OS window created.
  Evidence: `krdbg_platform_null` always builds and `null_presenter_creates_no_os_window` passes.
- [x] **M0.4.5** No `SDL2.dll` next to the Windows executable; verify with
      `dumpbin /dependents` and an artifact scan.
  Evidence: `scripts/gate-windows.ps1` ran `dumpbin /dependents` and a tree scan; neither found `SDL2.dll` (G0.7).

### M0.5 Fake target

- [x] **M0.5.1** `FakeTarget` implementing `IDebugTarget`: configurable
      registers, flags, memory, disassembly, unwind frames, one or more
      contexts, COM port and framebuffer.
  Evidence: `src/core/fake_target.{h,cpp}` implements every `IDebugTarget` method plus context, register, frame-base and device configuration.
- [x] **M0.5.2** A deterministic sample program with a known PC, a call stack,
      locals/globals, a 4:3 and a 16:9 framebuffer mode, and COM output bytes.
  Evidence: PC starts at `0x1000`, `unwind()` returns three frames, the fake debug info carries locals/globals, framebuffer modes are 320x240 and 384x216, and COM starts with `fake ready\n`.
- [x] **M0.5.3** `FakeDebugInfo` builder covering sources, lines, functions,
      variables, types and one aggregate.
  Evidence: `make_fake_debug_info()` returns two sources, seven lines, two functions, seven variables and four types including the `Point` struct and `int[4]`.
- [x] **M0.5.4** Unit tests for the fake target's memory, unwind, disassembly
      and COM handshake.
  Evidence: eight `test_fake_target.cpp` cases and three `test_debug_info.cpp` cases passed on Windows and WSL x64.

### M0.6 Surface shell and headless baseline

- [x] **M0.6.1** `DebuggerSurface` layout: toolbar 30 px, status bar 22 px,
      source/disassembly/state top row, memory under source, variables/
      breakpoints/call-stack/COM bottom row, 1440x900 default.
  Evidence: `surface_layout_matches_the_1440x900_baseline` asserts toolbar 30, status 22 at y=878, memory under source, and the four bottom panels filling 1440.
- [x] **M0.6.2** KR32 theme constants and panel headers; empty state.
  Evidence: `src/ui/theme.h` carries the KR32 palette and geometry; the empty render shows SOURCE, DISASSEMBLY, STATE, MEMORY, VARIABLES, BREAKPOINTS (0), CALL STACK and CONSOLE headers.
- [x] **M0.6.3** Toolbar shell: `RUN RESET LOAD KERNEL`, stats (`instr`, `time`,
      `ips`), `CLR`, `VIDEO`, gear; no step/breakpoint/Build buttons.
  Evidence: the toolbar draws RUN/RESET/LOAD, `KERNEL` only when the host supports it (hidden in the demo), stats, VIDEO, CLR and the gear; no other actions exist.
- [x] **M0.6.4** Headless render path: `krdbg_demo --headless --screenshot
      <out.ppm>` prints the frame hash and writes the PPM.
  Evidence: `build/windows-msvc-release/krdbg_demo.exe --headless --state loaded --screenshot build/gate/windows-loaded.ppm` printed `frame hash E47FA2651086D075 1440x900` and wrote the PPM.
- [x] **M0.6.5** A `--state empty` and `--state loaded` fake mode for goldens.
  Evidence: `--state empty` printed `F15B00C153682DF8` and `--state loaded` printed `E47FA2651086D075`, both at 1440x900.
- [x] **M0.6.6** Visual review against `shots/kr32-gui-source.png`; record
      deliberate differences (VIDEO/COM tabs, no Build).
  Evidence: the loaded window was captured and compared with `shots/kr32-gui-source.png`; layout, palette and panel headers match. Deliberate differences: no STEP/OVER/OUT/BKPT/BUILD toolbar buttons, no Build action, VIDEO and COM are panel headers in M0, and source/disassembly content waits for M1 debug info.

### M0.7 Golden baseline

- [x] **M0.7.1** Commit the first golden hash for the empty state and one loaded
      fake state; store hashes as text, not large PPMs.
  Evidence: `goldens/empty.hash` (`F15B00C153682DF8`) and `goldens/loaded.hash` (`E47FA2651086D075`) are committed as two text lines.
- [x] **M0.7.2** A test that runs the headless render and compares the hash.
  Evidence: `golden_empty_state_matches_the_committed_hash` and `golden_loaded_state_matches_the_committed_hash` pass in `krdbg_unit`; the gate scripts also compare the demo output.
- [x] **M0.7.3** Windows and Linux x64 produce the same hash; record both.
  Evidence: MSVC Debug/Release and GCC Debug/Release all printed `F15B00C153682DF8` (empty) and `E47FA2651086D075` (loaded), recorded in §9.
- [x] **M0.7.4** ARM64 records its hash and functional result separately.
  Evidence: `docs/arm64-test-log.md` entry 2026-11-20T08:36:36-08:00 for main @ `5fd5196`: `scripts/gate-linux-arm64.sh` passed Debug and Release, CTest 2/2 with the x64 golden comparisons excluded, and recorded empty `F15B00C153682DF8` / loaded `E47FA2651086D075`. ARM64 rasterization is byte-identical to the x64 goldens, so no `goldens/*.arm64.hash` is needed.

### M0.8 CI and gate scripts

- [x] **M0.8.1** `scripts/gate-windows.ps1`: configure, build Debug/Release,
      CTest, headless hash check, no-`SDL2.dll` check.
  Evidence: the script ran end to end and printed `GATE WINDOWS: PASS` (see §9).
- [x] **M0.8.2** `scripts/gate-linux.sh`: same checks; runs inside WSL x64 and
      on Ubuntu with no WSL-specific code.
  Evidence: `./scripts/gate-linux.sh` ran in WSL Ubuntu and printed `GATE LINUX X64: PASS`; the script uses only CMake, CTest, sed and find, and the SDL presenter, with no WSL path.
- [x] **M0.8.3** `scripts/gate-linux-arm64.sh`: build/CTest/headless on the Pi;
      hash recorded separately.
  Evidence: the wrapper delegates to `gate-linux.sh --arch arm64`, which selects the `linux-arm64` presets, requires `uname -m` to be ARM64 and records the hash in `build/gate/arm64-hashes.txt`. The tester's 5fd5196 run found the hash lines reused the last preset in their labels; fixed to `${presets[$index]}` in this change and the x64 gate reran PASS.
- [x] **M0.8.4** `.github/workflows/ci.yml`: `windows-x64` and `linux-x64`
      (Ubuntu, supplementary to the WSL gate). ARM64 is not a GitHub Actions
      job; its tester path is documented separately.
  Evidence: the workflow declares the two hosted jobs; ARM64 runs through the
  tester session in `docs/arm64-tester.md`.
- [x] **M0.8.5** ARM64 verification is a docs/arm64-test-log.md entry for the
      revision, produced by the tester session on BitWhiz; there is no runner
      registration and none is planned.
  Evidence: the protocol is `docs/arm64-tester.md`; the entry
  2026-11-20T14:30:14-08:00 for main @ `81e1c31` records
  `scripts/gate-linux-arm64.sh` passing Debug and Release, `krdbg_unit` 105
  checks with 0 failures, and the adapter-on extra check at 115 checks. The
  tester entry is the acceptance; no `arm64` job exists.
- [x] **M0.8.6** CI runs the same gate scripts; no duplicate command strings.
  Evidence: each CI job invokes one gate script; no configure/build/test command appears in the workflow.
- [x] **M0.8.7** Cache or artefact policy for build trees; no generated files
      committed.
  Evidence: `docs/ci.md` records no cache in M0, `build/` is ignored, no artifacts are uploaded yet, and `src/ui/embedded_fonts.cpp` is the only committed generated file.

### M0.9 Commands and environment record

- [x] **M0.9.1** Run `.agents/templates/doctor.msvc.ps1`; record its real output.
  Evidence: exit 0; the output is quoted in §9 and its resolved toolchain is in `AGENTS.local.md`.
- [x] **M0.9.2** Record the real configure/build/test/gate commands in
      `AGENTS.local.md` (Environment and Build entry point).
  Evidence: `AGENTS.local.md` has the gate entry points and the preset commands that were actually run.
- [x] **M0.9.3** Record the WSL and ARM64 commands in the same place.
  Evidence: `AGENTS.local.md` records `scripts/gate-linux.sh`, `scripts/gate-linux-arm64.sh` and the `linux-wsl`/`linux-arm64` preset commands.
- [x] **M0.9.4** If a tool is missing, stop and report it; do not install.
  Evidence: no tool was missing and nothing was installed; Windows used the bundled MSVC/CMake/Ninja and WSL used the existing GCC/CMake/Ninja/SDL2.

### Gate G0 — Build and visual baseline

Pass only when all of these are checked and §9 has the real output.

- [x] **G0.1** Windows x64 Debug and Release configure/build/test pass.
  Evidence: `scripts/gate-windows.ps1` configured, built and tested `windows-msvc` and `windows-msvc-release`; 2/2 CTest entries passed in each and the script printed `GATE WINDOWS: PASS`.
- [x] **G0.2** WSL x64 configure/build/test pass.
  Evidence: `scripts/gate-linux.sh` ran in WSL Ubuntu; Debug and Release built and 2/2 CTest entries passed in each; `GATE LINUX X64: PASS`.
- [x] **G0.3** ARM64 configure/build/test pass.
  Evidence: `docs/arm64-test-log.md` entry 2026-11-20T08:36:36-08:00 for main @ `5fd5196` (an ancestor of the current tip; only the log changed since): `scripts/gate-linux-arm64.sh` passed configure and build for Debug and Release, and CTest passed 2/2 — `krdbg_unit` with the x64 golden comparisons excluded and `platform_boundary` with 13 files clean.
- [x] **G0.4** `krdbg_demo` opens a 1440x900 window with the fake loaded state
      on Windows and WSL.
  Evidence: Windows `shots/g0-4-windows.png` (1456x939 including the frame, 1440x900 client). WSL `shots/g0-4-wsl.png` (1516x997 including WSLg's frame, PrintWindow, non-blank), captured from `cd build/linux-wsl && DISPLAY=:0 ./krdbg_demo --state loaded` under `wsl -e sh -lc`; WSLg provides `DISPLAY=:0`, `WAYLAND_DISPLAY=wayland-0` and `/mnt/wslg`.
- [x] **G0.5** Headless screenshot hash is stable and committed.
  Evidence: `goldens/empty.hash` and `goldens/loaded.hash`; the golden CTest cases pass and the gate scripts reproduce both values.
- [x] **G0.6** Windows and WSL x64 hashes match; ARM64 result recorded.
  Evidence: Windows (MSVC) and WSL (GCC), Debug and Release, all printed `F15B00C153682DF8` and `E47FA2651086D075`; the ARM64 tester recorded the same two hashes for `5fd5196` in `docs/arm64-test-log.md`.
- [x] **G0.7** Windows artifact has no `SDL2.dll` dependency.
  Evidence: `dumpbin /dependents build\windows-msvc-release\krdbg_demo.exe` lists no `SDL2.dll`, and a recursive tree scan found none.
- [x] **G0.8** Platform-boundary check passes (`src/ui`/`include/krdbg` clean).
  Evidence: `platform boundary: 13 UI/public files clean`; CTest `platform_boundary` passes on Windows and WSL.
- [x] **G0.9** CI skeleton is green on Windows and Ubuntu; ARM64 has a tester
      log entry for the revision.
  Evidence: CI runs `44733345483` (`b325a7f`), `44777407987` (`da4d19b`) and
  `44778060127` (`503f5de`) show `windows-x64` and `linux-x64` succeeding.
  After removing the ARM64 job, run `44830559486` (`85f6221`) completed with
  `windows-x64` success and `linux-x64` success and only those two jobs. The
  ARM64 tester entry 2026-11-20T14:30:14-08:00 for main @ `81e1c31` records
  `krdbg_unit` 105 checks, 0 failures; the workflow has no `arm64` job.
- [x] **G0.10** `AGENTS.local.md` has the real commands; no invented command
      remains in this file.
  Evidence: `AGENTS.local.md` records the gate entry points and the presets that ran; every command in §9 was executed on the platform named.
- [x] **G0.11** The tree is clean and the initial commit exists.
  Evidence: the tested revision `b325a7f` is committed and pushed; `git status --short --branch` printed `## main...origin/main` with no modified or untracked files before this evidence commit; the initial commit `6106cfe` exists.

---

## 3. M1 — Debug core and KDBG

**Goal:** the neutral debug model, KDBG v1 decode, and a `DebugSession` that can
step, breakpoint, unwind and expand variables against the fake target. No UI
dependence on VM types.

### M1.1 Debug model

- [x] **M1.1.1** `DebugInfo`: sources, lines, functions, symbols, variables,
      types, members, locations, build metadata; `TypeId` references; `u64`
      addresses.
  Evidence: `include/krdbg/debug_info.h` carries the full model; `test_merge`, `test_lookup` and `test_variables` exercise `TypeId` references, `u64` addresses and primary build metadata.
- [x] **M1.1.2** `merge_debug_info` for kernel/BIOS payloads; source-id
      renumbering.
  Evidence: `src/core/debug_info.cpp` renumbers both payloads into one contiguous source namespace, sorts functions and lines and remaps their indexes, offsets type ids and every type reference, and keeps the primary metadata; `test_merge` has three cases.
- [x] **M1.1.3** Lookup: line at PC clamped to function, function at PC, source
      by path, type by name/id.
  Evidence: `find_line`, `find_function`, `find_source` and `find_type` are in `src/core/debug_info.cpp`; the session methods delegate; `test_lookup` covers the clamp, path/name/suffix and type-by-name/id.
- [x] **M1.1.4** Value/location model: frame offset, register, absolute;
      register-held aggregate expansion.
  Evidence: `src/core/variables.cpp` reads frame, register and absolute storage, formats scalars, and expands members; a 64-bit register-held `Point` expands to `x=1`, `y=2` in `test_variables`.
- [x] **M1.1.5** Unit tests for lookup and merge.
  Evidence: twelve new cases (three lookup, three merge, six variables) — `krdbg_unit` reports 37 tests, 0 failures on Windows Debug/Release and WSL x64.

### M1.2 KDBG reader

- [x] **M1.2.1** Integrate `krc::debug`; or the vendored `kdbg.*` bootstrap with
      a pinned commit and provenance note.
  Evidence: `third_party/krc-debug/` holds the exact KRCompiler `kdbg.h`/`kdbg.cpp` from `e04b3b27541d62d98d6779e66f4508c77e91a1f6`, with the MIT licence and README provenance. `KRDBG_KDBG_VENDORED=OFF` with `CMAKE_PREFIX_PATH` at the KRCompiler install tree configures, builds and passes the tests against `krc::debug`.
- [x] **M1.2.2** Decode `.kdbg` from a `.kr32` section; clear errors for
      truncated, bad-CRC, missing-section and wrong-version input.
  Evidence: `read_section` uses `decode_kdbg_image` (section lookup plus image-base check); `read_payload` decodes a raw payload. Tests cover truncated header, bad magic, wrong major version, header CRC, section-table bounds, record length and a missing section, each returning a distinct error.
- [x] **M1.2.3** Translate `KdbgImage` to `DebugInfo`; no `KdbgImage` outside
      `krdbg_kdbg`.
  Evidence: `src/kdbg/kdbg.cpp` is the only file that includes `krc/debug/kdbg.h`; `include/krdbg/kdbg.h` exposes only `DebugInfo`; the platform-boundary check reports 14 clean UI/public files.
- [x] **M1.2.4** Parity test against `krc --dump-symbols --json` for a fixture.
  Evidence: `tests/fixtures/kdbg/fake.krc.json` is the `krc` dump; `kdbg_translation_matches_krc_json_for_every_carried_field` parses it and compares every field the neutral model carries (metadata, sources, functions, variables, types and members).
- [x] **M1.2.5** Corrupt-input tests (short header, bad section offset, bad
      record length, CRC mismatch).
  Evidence: `kdbg_rejects_truncated_bad_crc_and_bad_version` and `kdbg_rejects_a_bad_section_table_and_a_missing_section` cover all four cases plus bad magic, wrong version and a missing section.

### M1.3 Session

- [x] **M1.3.1** `DebugSession` ownership of target, `DebugInfo`, breakpoints,
      selected context, stats baseline.
  Evidence: `src/core/session.cpp` keeps the target, optional `DebugInfo`, breakpoint table, selected context (via the target) and stats baseline in one `Impl`; every accessor reads that state.
- [x] **M1.3.2** Load/restart/replace target; source-origin rebuild flag;
      breakpoint preservation rules.
  Evidence: `restart` calls the reload callback or `target.reset`, resets the stats baseline and re-resolves line breakpoints; `replace_target` keeps address breakpoints, re-resolves line breakpoints and repairs the selected context. The two-argument overload takes the rebuilt image's `DebugInfo` with the target; `session_restart_and_replace_preserve_breakpoints` moves line 6 to `0x1020` and sees the breakpoint follow. The source-origin flag is `IHostServices::last_load_was_source()`.
- [x] **M1.3.3** Address and line breakpoints, enable/disable, run-to.
  Evidence: `add_*_breakpoint`, `set_breakpoint_enabled`, `remove_breakpoint`, `run_to_address` and `run_to_line`; `session_breakpoints_disable_and_run_to` covers address, line, disabled and temporary run-to.
- [x] **M1.3.4** `step(StepMode)`, `run(budget)`, `run_to_*`, `pause`, guard
      limits.
  Evidence: all six step modes, budgeted run, both run-to forms, `pause()`, and 1M/10M step guards; `session_line_stepping_in_over_and_out` and `session_step_guard_stops_a_stuck_target` cover them.
- [x] **M1.3.5** Call stack via `unwind()` plus function ranges; 64-frame cap.
  Evidence: `call_stack()` maps each `RawFrame` to its function and caps at 64; `session_call_stack_and_frame_selection` checks two nested frames and a 100-frame unwind returning 64.
- [x] **M1.3.6** Locals/globals, register/frame/absolute locations, members,
      pointer/array expansion.
  Evidence: `locals`, `globals` and `members` resolve frame, register and absolute storage; struct/union members, array elements and one-level pointer dereference are expanded. `session_locals_globals_and_members` covers the register scalar, register-held `Point`, frame aggregate, array and pointer.
- [x] **M1.3.7** Stats: instruction baseline, execution-only wall time, IPS.
  Evidence: `stats()` subtracts the baseline and accumulates only step/run time around calls; `reset_stats` moves the baseline without touching PC or breakpoints. `session_stats_use_the_injected_clock_and_reset` uses the injected clock and checks 3 instructions in 1 ms = 3000 IPS.

### M1.4 Fake-target session tests

- [x] **M1.4.1** Line stepping in/over/out with nested calls.
  Evidence: `session_line_stepping_in_over_and_out` covers line in, over and out across the `CALL`/`RET` pair, plus instruction over/out and a non-call line over.
- [x] **M1.4.2** Breakpoints: address, line, disabled, run-to, temporary.
  Evidence: `session_breakpoints_disable_and_run_to` stops on address and line breakpoints, runs past a disabled one, and checks temporary run-to breakpoints do not remain.
- [x] **M1.4.3** Unwind and frame selection.
  Evidence: `session_call_stack_and_frame_selection` checks the two frames' PCs, bases and functions, selects locals for both, and exercises the 64-frame cap.
- [x] **M1.4.4** Register-held local and aggregate expansion.
  Evidence: `argc` (register scalar) and `held` (a `Point` in the 64-bit ACC register) are read from registers; `held` expands to `x=1`, `y=2` through `members`.
- [x] **M1.4.5** Source switching across two source files.
  Evidence: `session_source_switches_with_the_frame` steps into `util_add` and checks the line's source id 2, the function, `source_for("util.c")` and locals at both frames.
- [x] **M1.4.6** Stats reset and deterministic fake clock.
  Evidence: `FakeClock` in `test_session.cpp` advances 1 ms per call; `session_stats_use_the_injected_clock_and_reset` checks instructions, seconds and IPS, then reset, restart and halt.

### M1.5 Fixtures

- [x] **M1.5.1** A small `.kr32` fixture with `.kdbg` from `krc`/`krld`.
  Evidence: `tests/fixtures/kdbg/fake.kr32` (5086 bytes) was linked by KRCompiler
  `krld` 0.1.0 from `fake.c` at `e04b3b2` (KDBG v1.1);
  `kdbg_section_translates_the_k32_fixture` decodes it.
- [x] **M1.5.2** A `.kdbg` binary fixture for decode tests.
  Evidence: `tests/fixtures/kdbg/fake.kdbg` (1662 bytes) is the raw payload from
  the same image; `kdbg_payload_and_section_translate_identically` decodes both.
- [x] **M1.5.3** Document how to regenerate fixtures; deterministic output.
  Evidence: `tests/fixtures/kdbg/README.md` and `regenerate.py` document the
  commands; re-running produced byte-identical fixtures (SHA-256
  `B45CFF40...40C3`, `E017DA13...E303`, `6CDAA5DE...EC3C`).

### Gate G1 — Debug core

- [x] **G1.1** Windows x64 and WSL x64 configure/build/test pass.
  Evidence: `scripts/gate-windows.ps1` → `GATE WINDOWS: PASS`; `scripts/gate-linux.sh` → `GATE LINUX X64: PASS`; 50 tests, 0 failures, goldens unchanged.
- [x] **G1.2** ARM64 build/test recorded (non-blocking).
  Evidence: BitWhiz entry 2026-11-20T09:28:28-08:00 for main @ `ba568d0`: Debug and Release pass, `krdbg_unit` 50/50 with the x64 goldens excluded, boundary 14 UI/public + 10 core/kdbg clean, hashes unchanged. The tip `2aee61f` adds the source-compatible `replace_target(target, info)` overload; its ARM64 run is pending, and G1.2 is explicitly non-blocking.
- [x] **G1.3** KDBG fixture decode matches `krc --dump-symbols --json`.
  Evidence: `kdbg_translation_matches_krc_json_for_every_carried_field` parses the committed `fake.krc.json` and compares metadata, sources, functions, variables, types and members.
- [x] **G1.4** Session tests cover line stepping, breakpoints, unwind,
      variables, stats.
  Evidence: the seven `test_session.cpp` cases cover all five areas; `krdbg_unit` is 50 tests / 0 failures on Windows and WSL.
- [x] **G1.5** No VM include or type in `krdbg_core` or `krdbg_kdbg`.
  Evidence: the boundary check now scans `src/core` and `src/kdbg` for `kr32`/`kr16` includes and reports `14 UI/public files clean; 10 core/kdbg files VM-clean`.
- [x] **G1.6** Vendored bootstrap, if used, carries provenance and passes parity.
  Evidence: `third_party/krc-debug/README.md` pins `e04b3b2`; the parity test decodes both and compares with the `krc` JSON.
- [x] **G1.7** `PLAN.md` unchanged or updated first for any interface change.
  Evidence: the interface changes are the optional `DebugSession::Clock` test seam and the two-argument `replace_target(target, info)` overload; both were added to PLAN.md §4.5 before `session.h`, and both are source-compatible.

---

## 4. M2 — Full surface, settings, video, Windows presenter

**Goal:** the complete debugger surface against the fake target: panels,
interactions, settings, COM port, statistics, video preview/window, Win32 GDI
presenter, golden coverage and the full CI matrix.

### M2.1 Layout and input

- [x] **M2.1.1** Exact KR32 proportions: right column 28% clamped 270–420,
      source 42%, disassembly minimum 300, bottom 24% clamped 190–230, memory
      112 px.
  Evidence: `surface_layout_uses_the_exact_kr32_proportions` checks 1440x900 (403/604/433, bottom 210), 1000x700 (280/420/300, bottom 190) and 800x520 (270/230/300, bottom 190, memory 112).
- [x] **M2.1.2** Resize/re-layout; minimum size enforcement.
  Evidence: `surface_resize_enforces_the_800x520_minimum`; the surface clamps and re-lays out at 800x520, and the Win32 `WM_GETMINMAXINFO` and SDL2 window minimum were changed to the same client size.
- [x] **M2.1.3** Input router: toolbar, panel focus, editing, menus, popups.
  Evidence: toolbar clicks and F5/Esc/R/F6/F10/F11 are routed; a panel click sets focus; memory Enter starts a hex address edit; right-click opens a context menu; the gear opens a popup. `surface_input_routes_toolbar_panels_and_running`, `surface_memory_address_editing_commits_a_new_base`, `surface_context_menu_opens_and_closes` and `surface_popup_opens_from_the_gear_and_closes` cover it.
- [x] **M2.1.4** Scrollbars, wheel, drag, page-on-track-click, console
      autoscroll rules.
  Evidence: `src/ui/scroll.h` carries the KR32 drag and console-autoscroll rules; `test_scroll.cpp` covers them, and `surface_memory_scrolls_by_wheel_track_and_drag` exercises the memory scrollbar by wheel, track page and thumb drag.
- [x] **M2.1.5** Toolbar: `RUN` green while running, `RESET`, `LOAD`,
      `KERNEL` hidden when unsupported; stats and `CLR`; `VIDEO`; gear.
  Evidence: the running golden `BFAE120D47BC0386` shows RUN green with the status reading `running` / `F5 PAUSE`; `surface_toolbar_actions_reach_host_and_session` covers CLR, LOAD, KERNEL and RESET, and checks KERNEL is absent when the host reports no kernel.

### M2.2 Panels

- [x] **M2.2.1** Source: gutter, breakpoint squares, current line, filename
      dropdown, pinning, source switching, `OVER/IN/OUT`.
  Evidence: `surface_source_gutter_controls_switch_and_pin` toggles line 5, switches to `util.c` through the dropdown, pins it and steps with source `OVER`.
- [x] **M2.2.2** Disassembly: address/breakpoint gutter, full instruction bytes,
      mnemonic/operands, PC highlight, `OVER/IN/OUT`.
  Evidence: `surface_disassembly_gutter_and_controls` toggles the address breakpoint at `0x1000` and steps with the instruction controls; the renderer draws every byte in `InstructionView::length`.
- [x] **M2.2.3** State: contexts list, register groups, flags, matrix, values,
      editing, FPR/float editor, control tooltips.
  Evidence: `surface_state_edits_a_register_value`, `surface_state_edits_a_float_register_and_shows_matrix` and `surface_state_hover_shows_a_tooltip`.
- [x] **M2.2.4** Memory: four rows, addr edit, PTR, page up/down, byte edit,
      screen-pixel jump.
  Evidence: four 8-byte rows at 20 px, `surface_memory_address_editing_commits_a_new_base`, `surface_memory_scrolls_by_wheel_track_and_drag`, and `surface_video_pixel_jumps_to_memory` via `IVideoSource::framebuffer_base()`.
- [x] **M2.2.5** Variables: locals/globals, aggregates/arrays collapsed,
      `+`/`-`/`->`, paging, register-held values, tooltips.
  Evidence: `surface_variables_expand_and_open_the_inspector` checks hover, expansion and the inspector; the tree draws `+`/`-` and `->` for pointers, and register-held `held`/`ptr` render.
- [x] **M2.2.6** Inspector: right-click, members, scalar/nested values,
      outside-click close.
  Evidence: `surface_variables_expand_and_open_the_inspector` opens the inspector by right-click, renders members and closes on an outside click.
- [x] **M2.2.7** Breakpoints panel: rows, gutter toggle, source jump, context
      menu, scroll.
  Evidence: `surface_breakpoints_panel_toggles_and_opens_menu` toggles enabled, jumps to the source line and opens the remove/disable menu.
- [x] **M2.2.8** Call stack and context selection; per-context state/locals.
  Evidence: `surface_call_stack_selects_a_frame`; clicking a context selects it and resets the frame, and variables use `locals(selected_frame)`.
- [x] **M2.2.9** Context menu, run-to line/address, temporary breakpoint.
  Evidence: source and disassembly menus add breakpoints and call `run_to_line` / `run_to_address`; the breakpoint menu removes/disables.
- [x] **M2.2.10** Help tooltips for registers, flags, instructions, operands.
  Evidence: `surface_state_hover_shows_a_tooltip`; disassembly hover uses `InstructionView::help` (or mnemonic/operands) and register/flag rows carry descriptions.

### M2.3 COM port

- [x] **M2.3.1** Three-register model (`OUT`, `IN`, `STATUS`): `read_output`,
      `write_input`, `rx_ready`, `tx_ready`, `overrun`.
  Evidence: `fake_target_com_port_handshake_in_both_directions` plus the `IComPort` fake.
- [x] **M2.3.2** Text view with `\n`/`\r`/`\b`/`\f`, no escape parsing, no
      local echo.
  Evidence: `surface_com_processes_output_and_keyboard_input`: `ab\bX\nline\n` renders as `aX\nline\n`, `\fz` clears to `z`, and input is not echoed.
- [x] **M2.3.3** Keyboard mapping: Enter `0x0A`, Backspace `0x7F`, Ctrl-V
      LF-normalized; 4 KiB bounded queue and overrun indicator.
  Evidence: the same test checks Enter/Backspace; `surface_com_paste_is_lf_normalized_and_bounded` checks CRLF/CR normalization and the 4096-byte cap with `com_overrun()`.
- [x] **M2.3.4** Focus and title highlight; tab with VIDEO, one visible.
  Evidence: `surface_video_tab_fit_popout_and_focus` switches COM1/VIDEO, and the COM keyboard is disabled while the video preview holds focus.
- [x] **M2.3.5** Hidden when no COM port; neighbours expand.
  Evidence: `surface_hides_com_and_video_when_absent`; the bottom row expands to variables/breakpoints/stack and `layout.com` is empty.

### M2.4 Statistics and toolbar actions

- [x] **M2.4.1** `instr`, `time`, `ips` display; `CLR`; reset on load/restart;
      execution-only timing.
  Evidence: the toolbar renders all three from `ExecutionStats`; `surface_toolbar_actions_reach_host_and_session` and `surface_reset_preserves_breakpoints_and_clears_stats` cover CLR and reset.
- [x] **M2.4.2** `RUN` toggles; `RESET` reloads/rebuilds; `LOAD` picker/build
      chain; `KERNEL` embedded pair; `LOAD`/`KERNEL` stop a running VM.
  Evidence: `surface_run_tick_advances_until_the_target_stops` and `surface_load_stops_a_running_target`; RESET/LOAD/KERNEL call the session/host and clear `running`.
- [x] **M2.4.3** Breakpoint preservation rules for RESET (line re-resolve,
      address clear on source rebuild).
  Evidence: `surface_source_rebuild_reset_clears_address_breakpoints` and `session_restart_and_replace_preserve_breakpoints`.
- [x] **M2.4.4** Settings apply/rebuild flow via host.
  Evidence: `surface_settings_apply_error_keeps_the_dialog_open` applies through `IHostServices::apply_settings` and calls `reload` for `APPLY & RELOAD`.

### M2.5 Settings

- [x] **M2.5.1** `SettingsSchema`, `SettingDescriptor`, `SettingValue`,
      `SettingsSnapshot`, `SettingsApplyResult`, `ISettingsProvider`.
  Evidence: the frozen `settings.h` types and `FakeHost` provider.
- [x] **M2.5.2** JSON schema/value serialization, versioning, import/export.
  Evidence: `settings_schema_json_round_trips`, `settings_snapshot_json_round_trips_typed_values` and `settings_json_rejects_malformed_or_mistyped_input`; `version` is emitted and parsed.
- [x] **M2.5.3** Dialog: group list, controls by type, validation, tooltips,
      advanced/search, origin badges.
  Evidence: `surface_settings_edit_apply_and_layers` drives a bool, int, layer and apply; the dialog draws groups, search, tooltips, U/P/D badges and float/int range validation.
- [x] **M2.5.4** Environment `string_map` editor; secret masking.
  Evidence: maps edit as `KEY=VALUE;...` and `setting_text` renders `********` for `secret` descriptors unless actively editing.
- [x] **M2.5.5** Layered user/project settings; `SAVE TO`; clear override;
      project `.krdbg/settings.json`.
  Evidence: `surface_settings_edit_apply_and_layers` selects the layer and applies it; Delete clears an override; `settings_project_file_round_trips` saves/loads `build/settings-test/.krdbg/settings.json`.
- [x] **M2.5.6** Transactional apply; `requires_restart` and `APPLY & RELOAD`.
  Evidence: rejected applies keep the dialog open; `APPLY & RELOAD` calls `reload` after a successful apply.
- [x] **M2.5.7** Instruction limit and arguments as schema entries, not
      hardcoded fields.
  Evidence: every control is generated from `SettingDescriptor`; no run-limit or argument field is hardcoded in the dialog.

### M2.6 Video

- [x] **M2.6.1** `fit_rect()` for 4:3, 16:9, 16:10 and portrait; no stretch.
  Evidence: `video_fit_matches_4_3_16_9_16_10_and_portrait` checks each aspect and the one-pixel tolerance.
- [x] **M2.6.2** Bottom-right `COM1 | VIDEO` tab; `fit WxH` label; `POP OUT`.
  Evidence: the video golden `3DD9817F353B42F9` shows the tab, fit label and POP OUT control.
- [x] **M2.6.3** Separate video window: auto-open on first frame, `FIT`/`1:1`,
      nearest-neighbour, close/reopen, function-key forwarding.
  Evidence: `surface_video_auto_opens_once`, `surface_video_tab_fit_popout_and_focus` and `null_video_window_creates_no_os_window`; Win32 `StretchDIBits` and SDL2 use nearest sampling, and `tick()` forwards keys.
- [x] **M2.6.4** Screen focus and COM focus mutually exclusive.
  Evidence: `surface_video_tab_fit_popout_and_focus`; typing `A` while the preview has guest focus leaves the COM queue empty.
- [x] **M2.6.5** No text-console parsing in the framebuffer view.
  Evidence: the preview copies framebuffer pixels; it never interprets them as text.

### M2.7 Windows GDI presenter hardening

- [x] **M2.7.1** Win32 GDI blit of the software Canvas; resize, DPI, keyboard,
      mouse; finish the presenter started in M0.4.
  Evidence: `src/platform/win32/window.cpp` uses `SetProcessDPIAware`, `StretchDIBits`, resize and the existing key/mouse mapping; `null_presenter_creates_no_os_window` covers the null counterpart.
- [x] **M2.7.2** No SDL2 dependency in the Windows target; no `SDL2.dll`.
  Evidence: the Windows gate checks the dependency table and the tree, and reports `no SDL2.dll`.
- [x] **M2.7.3** Windows and Linux x64 render the same golden hash.
  Evidence: empty `56BCC5339740DCA6`, loaded `3DAD6F9400E135E2`, running `9BC7D0730872AEC1` and video `3DD9817F353B42F9` on both hosts.

### M2.8 Golden and interaction coverage

- [x] **M2.8.1** Goldens: empty, loaded, running, error, settings, context menu,
      tooltip, variable expansion, COM bytes, video 4:3/16:9, no-framebuffer,
      no-COM.
  Evidence: thirteen `goldens/*.hash` files and the `golden_*` tests, including `video16`, `error`, `settings`, `context`, `tooltip`, `variables`, `com`, `no-video` and `no-com`.
- [x] **M2.8.2** Interaction tests for panel focus, editing, breakpoints,
      settings, video, COM.
  Evidence: `surface_input_routes_toolbar_panels_and_running`, `surface_memory_address_editing_commits_a_new_base`, `surface_breakpoints_panel_toggles_and_opens_menu`, `surface_settings_edit_apply_and_layers`, `surface_video_tab_fit_popout_and_focus`, `surface_com_processes_output_and_keyboard_input`.
- [x] **M2.8.3** Stats, video, COM, settings and toolbar tests from `PLAN.md` §9.
  Evidence: `surface_run_tick_advances_until_the_target_stops`, `surface_reset_preserves_breakpoints_and_clears_stats`, `surface_load_stops_a_running_target`, `video_fit_*`, COM tests and the settings tests.

### M2.9 CI full matrix

- [x] **M2.9.1** Windows and Ubuntu jobs run the gate scripts; the ARM64
      tester runs `scripts/gate-linux-arm64.sh`.
  Evidence: `.github/workflows/ci.yml` calls `gate-windows.ps1` and
  `gate-linux.sh`; the ARM64 path is the tester session in
  `docs/arm64-tester.md`.
- [x] **M2.9.2** ARM64 tester evidence is non-blocking until G6 but recorded.
  Evidence: the tester log entry 2026-11-20T14:30:14-08:00 @ `81e1c31` is
  recorded; there is no `arm64` CI job to queue.
- [x] **M2.9.3** Artifact upload for test logs and goldens; no secrets.
  Evidence: `actions/upload-artifact@v4` uploads `goldens/**` and each build's `Testing/**` with `if: always()`; no credential or environment file is archived.

### Gate G2 — Full surface

- [x] **G2.1** Windows x64 and WSL x64 build/test/golden pass.
  Evidence: `GATE WINDOWS: PASS` and `GATE LINUX X64: PASS` with the thirteen goldens.
- [x] **G2.2** ARM64 build/test recorded (non-blocking).
  Evidence: BitWhiz entry 2026-11-20T10:28:51-08:00 for main @ `ad4f8dc` — Debug and Release pass, 99 checks, boundary 16 UI/public + 12 core/kdbg, empty `56BCC5339740DCA6` / loaded `3DAD6F9400E135E2` match x64. The G2-closing commit `3886d47` is docs-only. Only empty/loaded are gate-rendered, so 11 of 13 goldens remain x64-only; G2.2 is non-blocking.
- [x] **G2.3** All panels and toolbar actions behave per `PLAN.md` §6.
  Evidence: M2.2 panels, M2.3 COM, M2.4 toolbar actions and M2.6 video are checked above.
- [x] **G2.4** Settings render from schema; layers, validation, restart and
      secrets pass tests.
  Evidence: `surface_settings_edit_apply_and_layers`, `surface_settings_apply_error_keeps_the_dialog_open`, `settings_project_file_round_trips` and the JSON round-trips.
- [x] **G2.5** COM three-register tests and video aspect/focus tests pass.
  Evidence: COM tests, `video_fit_*`, `surface_video_tab_fit_popout_and_focus`.
- [x] **G2.6** Stats `CLR`/IPS tests pass.
  Evidence: `surface_toolbar_actions_reach_host_and_session`, `surface_reset_preserves_breakpoints_and_clears_stats`.
- [x] **G2.7** Windows artifact has no `SDL2.dll`.
  Evidence: the Windows gate reports `no SDL2.dll dependency and no SDL2.dll in the tree`.
- [x] **G2.8** No VM types or target conditionals in `src/ui`/`include/krdbg`.
  Evidence: boundary check reports `16 UI/public files clean; 12 core/kdbg files VM-clean`.
- [x] **G2.9** CI matrix green on Windows/Ubuntu; ARM64 recorded by the tester.
  Evidence: run `44792372626` for `ad4f8dc`: `windows-x64` success,
  `linux-x64` success; the ARM64 tester entry 2026-11-20T14:30:14-08:00 @
  `81e1c31` is the current ARM64 evidence, and no `arm64` job remains.
- [x] **G2.10** Goldens and `PLAN.md` updated for every UI/interface change.
  Evidence: `PLAN.md` records the surface observability, `tick`, video-base and member-storage contracts; all thirteen goldens are committed.

---

## 5. M3 — KR32 vertical slice

**Goal:** the new surface runs a `krc`-built `.kr32` with `.kdbg` through a real
KR32 adapter, and the session works end to end.

### M3.1 Adapter

- [x] **M3.1.1** `adapters/kr32` target linked by the host, not by `krdbg_ui`.
- [x] **M3.1.2** `IDebugTarget` implementation: state layout, contexts, step,
      memory, disassembly, unwind, reset.
- [x] **M3.1.3** `IComPort` via syscall 33/34 and OS serial; `IVideoSource` via
      `FramebufferDevice`.
- [x] **M3.1.4** KR32 ABI unwind: R7 frame base, saved FP, return PC.
- [x] **M3.1.5** Target descriptor: R0–R15, PC/SP/FLAGS, FPRs, tile, control
      registers, memory regions.

`krdbg_kr32` is built only for `KRDBG_KR32_ADAPTER=ON`, and the host
(`krdbg_demo`) links it; `krdbg_ui` stays VM-free. `KRDBG_KR32_ROOT` must name a
tree containing `CMakeLists.txt` and `include/kr32/core/machine.h`; a missing
tree stops configuration with that path in the error. The descriptor exposes
16 GPRs, PC/SP/FP/TICKS/TSP/MCTL/PTBR/FAR, six flags, 16 FPRs, five control
registers, a 16x16 tile matrix, RAM/ROM/framebuffer/MMIO regions.

### M3.2 Loading

- [x] **M3.2.1** Load a `.kr32` executable through KR32's container loader.
- [x] **M3.2.2** Load the `.kdbg` section into `DebugInfo`; source paths resolve.
- [x] **M3.2.3** Restart/reload preserving the correct breakpoints.
- [x] **M3.2.4** OS mode: embedded kernel/BIOS, merged debug info, video.

Standalone loading parses the container, installs syscall vectors 32/33/34,
and decodes `.kdbg` via `krdbg_kdbg`; KDBG data symbols become absolute globals.
Source paths are resolved against the image directory and configured roots.
OS mode writes `BootInfo`, boots the embedded pair, exposes the 800x600
`FramebufferDevice`, and merges KDBG payloads when present. The checked-in
KR32OS images carry the legacy `.debug_info` bridge rather than `.kdbg`, so in
this checkout OS mode has video and serial but no OS source/locals; a KDBG-built
OS pair is an external KRCompiler/KR32OS prerequisite.

### M3.3 Integration

- [x] **M3.3.1** Source breakpoint stops at the expected line.
- [x] **M3.3.2** Line step in/over/out across a call.
- [x] **M3.3.3** Locals, struct member expansion, globals.
- [x] **M3.3.4** Call stack and frame selection.
- [x] **M3.3.5** Memory and disassembly views.
- [x] **M3.3.6** COM output and input.
- [x] **M3.3.7** Video preview/window for an OS image.
- [x] **M3.3.8** Side-by-side visual review against the KR32 GUI.

`tests/fixtures/kr32/m3.kr32` is a deterministic 5,747-byte krc/krld image with
`.kdbg`; `tests/test_kr32_adapter.cpp` exercises every row above against it and
the embedded OS pair. The side-by-side captures are `shots/g3-kr32.png` (krdbg)
and `shots/g3-kr32-reference.png` (KR32 GUI), both stopped at `main` line 21.

### Gate G3 — KR32 slice

- [x] **G3.1** Windows x64 and WSL x64 build/test/integration pass.
- [x] **G3.2** ARM64 evidence recorded (non-blocking).
- [x] **G3.3** Breakpoint, step, locals/struct/globals, stack, memory,
      disassembly and COM all verified on a real `.kr32`.
- [x] **G3.4** The adapter is the only KR32-specific code; no `if (kr32)` in UI.
- [x] **G3.5** Source paths resolve from a clean checkout.
- [x] **G3.6** Goldens updated for the real target.

G3 is closed. The ARM64 gate at `9d63589` (adapter OFF) passed 99 checks, and
the extra adapter-ON build at `7539b23` passed 106 checks, including the
real-target golden. That extra build used the sibling KR32 checkout at
`aa120ad`, which krdbg does not pin, and the null presenter; it is host
evidence, not a reproducible gate row. `adapters/kr32` is the only source that
includes a KR32 header; the existing boundary check passes, and the only KR32
mentions in `src/ui`/`include/krdbg` are comments naming the reference UI and
palette.

---

## 6. M4 — KR16 second architecture

**Goal:** the same surface and session run a 16-bit KR16 image, proving the
abstraction with no UI conditionals.

### M4.1 Adapter

- [x] **M4.1.1** `adapters/kr16` target.
- [x] **M4.1.2** State: R0–R4, PC, SP, SR, C/Z/N/V/I; 4-digit addresses.
- [x] **M4.1.3** Disassembly, memory, unwind (R4), COM console block at `0xF000`
      (OUT `0xF000`, `TX_READY` `0xF001`, IN `0xF004`, status `0xF005`), and
      input through `Machine::push_key`.
- [x] **M4.1.4** No framebuffer: `VIDEO` hidden; COM only.
- [x] **M4.1.5** `KERNEL` hidden (`supports_kernel_load == false`).

`krdbg_kr16` is built only for `KRDBG_KR16_ADAPTER=ON`; `KRDBG_KR16_ROOT` must
name a tree containing `CMakeLists.txt` and `include/kr16/machine.hpp`, and a
missing tree stops configuration with that path. On MSVC the adapter keeps
`kr16_core` on the dynamic CRT so it can link into the krdbg test/demo targets.
The descriptor exposes five 16-bit GPRs, PC/SP/SR/CYCLES/STACK LIMIT, five
flags, 16-bit addresses, 2-byte alignment, RAM/stack/IO/ROM regions, and a COM
port only.

### M4.2 Debug info

- [x] **M4.2.1** KDBG path if `.kr16` carries it; otherwise the legacy KR16
      `.debug_line`/`.debug_vars` adapter.
- [x] **M4.2.2** Source/line/function/variable mapping and source paths.
- [x] **M4.2.3** Unsupported records degrade cleanly.

The primary fixture carries KDBG and is reported as `DebugPath::Kdbg`. The
legacy fixture has no `.kdbg` and is translated from `.debug_frames`,
`.debug_vars`, `.debug_types`, `.debug_line` and `.debug_sources`; malformed or
unrecognised records are skipped. KDBG locals use KR16's `R4 - offset` rule;
the adapter converts the recorded positive offset to a negative frame offset.
Source paths are slash-normalized before resolution so a Windows-recorded KDBG
path resolves on Linux.

### M4.3 Integration

- [x] **M4.3.1** Load a KR16 image and stop at the entry/main.
- [x] **M4.3.2** Source breakpoint, line step, locals, globals, stack, memory.
- [x] **M4.3.3** COM output/input.
- [x] **M4.3.4** Address width, instruction size and register layout adapt with
      no UI changes.
- [x] **M4.3.5** Goldens for the 16-bit profile.

`tests/fixtures/kr16/m4.kr16` is the deterministic krc-built KDBG fixture;
`legacy.kr16` exercises the fallback. `tests/test_kr16_adapter.cpp` covers
breakpoint line 18, line-in/over/out across `add`, point members, caller-frame
locals, globals, memory, 2/4-byte disassembly, COM `KR16\n` and input `A`, the
legacy path, and the 16-bit UI. The UI screenshot is `shots/m4-kr16.png`.

### Gate G4 — KR16 slice

- [x] **G4.1** Windows x64 and WSL x64 build/test/integration pass.
- [x] **G4.2** ARM64 evidence recorded (non-blocking).
- [x] **G4.3** Same interactions work on KR16; only adapter code changed.
- [x] **G4.4** No `if (kr16)` or 16-bit special case in `src/ui`.
- [x] **G4.5** `.kr16` debug path is documented or the legacy adapter is used.
- [x] **G4.6** Goldens updated.

G4 is closed. The ARM64 gate at `dee054e` (adapter OFF) passed 99 checks; the
extra adapter-ON build at the same revision passed **107 checks, 0 failures**,
including the 16-bit golden. The extra build used the sibling KR16 tree at
`b9f7436`, which krdbg does not pin, and the null presenter; it is host evidence,
not a reproducible gate row. `adapters/kr16` is the only source that includes a
KR16 header; `src/ui` and the public headers are unchanged. The KDBG path is
preferred, and the legacy `.debug_*` adapter is used only when `.kdbg` is absent.

---

## 7. M5 — Compiler pipeline and tool settings

**Goal:** `LOAD` builds source through `krc`/`krld`, `RESET` rebuilds, `KERNEL`
loads the embedded pair, and compiler/linker/assembler settings appear through
the same schema dialog.

### M5.1 Host build chain

- [x] **M5.1.1** `IHostServices::choose_and_load` and `load_path` build `.c`,
      `.cpp`, `.s` and load the result.
- [x] **M5.1.2** Direct `.kr32`/`.kr16` load path.
- [x] **M5.1.3** Build errors surface through `show_error`; no silent fallback.
- [x] **M5.1.4** `RESET` rebuilds source-origin programs; address/line
      breakpoint rules.
- [x] **M5.1.5** `KERNEL` was retired with the kr32 embedded OS; the button is hidden and no host exposes an OS loader.

The host runs the installed KRCompiler package at `402cfaf` (item 4.14):
`bin/krc`, `bin/krld` and `share/krc/sysroot`. `--toolchain <prefix>` or
`KRDBG_KRC_PREFIX` selects it; `krdbg_host` validates the layout and never
inspects a build tree. `--load` builds `.c`, `.cpp` and `.s` and loads the
result; direct `.kr32`/`.kr16` paths skip the build. Errors include the tool log
and reach `show_error`. `--reset` rebuilds source-origin programs and preserves
line breakpoints. `--kernel` loads the embedded KR32OS pair; KR16 reports
`supports_kernel_load() == false`. The headless demo has no native file picker;
`choose_and_load` uses `KRDBG_LOAD_PATH` while `load_path` takes an explicit
path.

### M5.2 Tool settings

- [x] **M5.2.1** Compiler `ISettingsProvider` (target, optimization, defines,
      include paths, warnings, debug info).
- [x] **M5.2.2** Linker provider (base, entry, map, strip, gc-sections).
- [x] **M5.2.3** Assembler provider (syntax, base, listing).
- [x] **M5.2.4** Host aggregation, prefixes, schema refresh after load.
- [x] **M5.2.5** `--describe-settings`/`--settings` JSON for external tools.
- [x] **M5.2.6** Applying a tool setting marks `reload_required` and rebuilds.

`CompilerSettingsProvider`, `LinkerSettingsProvider`,
`AssemblerSettingsProvider` and `DebugSettingsProvider` publish local ids;
`SettingsAggregator` prefixes groups and settings with `cc.`, `ld.`, `as.` and
`dbg.` and merges them with any VM provider. `apply` validates the whole
snapshot, returns `reload_required` for tool changes, and rolls providers back
on a rejection. `refresh()` rebuilds the schema after a load. `krdbg_settings`
exposes the contract as `--describe-settings` and `--settings FILE` JSON. The
demo host uses the same aggregate for its settings dialog; `APPLY & RELOAD`
routes through the host rebuild. The fake-provider tests render the `Build`
group through the existing dialog and compare `goldens/tool-settings.hash`;
`goldens/settings.hash` remains the fake-host dialog baseline.

### M5.3 Source roots and paths

- [x] **M5.3.1** `--source-root`/project root resolution; `/`-separated paths.
- [x] **M5.3.2** Clean-checkout source resolution test.

`--source-root` feeds the adapter source roots and the linker's
`--source-root`; KR16 and KR32 normalize recorded `\` to `/` before resolution.
The host build tests use the repository root and the same fixture source from a
temporary build directory.

### Gate G5 — Compiler pipeline

- [x] **G5.1** Windows x64 and WSL x64 build/test/integration pass.
- [x] **G5.2** Load a `.c`, `.cpp` and `.s`, build, stop at main/entry, step,
      inspect.
- [x] **G5.3** `RESET` rebuilds and preserves the right breakpoints.
- [x] **G5.4** `KERNEL` loads the embedded OS.
- [x] **G5.5** Tool settings appear in the dialog with no UI change.
- [x] **G5.6** No embedded compiler in `krdbg`.
- [x] **G5.7** Source resolves from a clean checkout.

---

## 8. M6 — Packaging, ARM64 release, and post-0.2.0 work

**Goal:** shippable artifacts on all three platforms and the release gate. DAP
is post-v1 and does not block this gate.

### M6.1 Windows

- [x] **M6.1.1** Release zip with `krdbg_demo.exe`, docs, licenses.
  Evidence: `krdbg-0.2.0-windows-x64.zip`, 266,124 bytes, SHA-256
  `B8925CCA276D52BD074D16ED32486636AB3DDC09DBA12938DB5C41FDE76F0E55`;
  built by release workflow `44877925433` from tag `v0.2.0` (`228fd03`); contents are the exe, `README.md`,
  `LICENSE`, `LICENSES.md`, `OFL-Inter.txt`, `OFL-JetBrainsMono.txt`,
  `third_party/krc-debug/LICENSE`, `release.md`, `VERIFY.txt`, `SHA256SUMS`,
  `docs/release.md` and `docs/licenses.md`.
- [x] **M6.1.2** License payload and no `SDL2.dll`; `dumpbin` and artifact scan.
  Evidence: `VERIFY.txt` says `License payload: all required files present`,
  `dumpbin /dependents: no SDL2.dll` and `SDL2.dll in package: no`; the staged
  tree and archive contain no `SDL2.dll`.
- [x] **M6.1.3** Clean-machine smoke test.
  Evidence: extracted the zip outside the build tree and ran the exe from the
  extracted directory; exit 0, frame hash `DE4BCC6064D8B4F7` at 1440x900.

### M6.2 Linux x64

- [x] **M6.2.1** Linux x64 tarball with a system-SDL2 2.32 note; no SDL2
      bundled.
  Evidence: `krdbg-0.2.0-linux-x64.tar.gz`, 454,656 bytes, SHA-256
  `FCCCF912705D03EBD117EB0A51F8E9D21545E6E9E595A16C6E8C7BC48CCFCEEC`;
  built by release workflow `44877925433` from tag `v0.2.0` (`228fd03`); contents are the binary, `README.md`,
  `LICENSE`, `LICENSES.md`, both OFL texts, `third_party/krc-debug/LICENSE`,
  `release.md`, `docs/release.md`, `docs/licenses.md`,
  `SYSTEM-REQUIREMENTS.txt`, `VERIFY.txt` and `SHA256SUMS`. The note requires
  SDL2 2.32 and says no SDL2 is bundled.
- [x] **M6.2.2** Clean-extraction smoke test.
  Evidence: extracted the tarball outside the build tree and ran
  `./krdbg_demo --headless --state loaded --screenshot artifact.ppm`; exit 0,
  frame hash `DE4BCC6064D8B4F7` at 1440x900. `VERIFY.txt` records
  `License payload: all required files present` and `Bundled SDL2: no`.

### M6.3 Linux ARM64

- [x] **M6.3.1** ARM64 build/test recorded by the tester log.
  Evidence: `docs/arm64-test-log.md` entry 2026-11-20T22:48:28-08:00 for
  release 0.2.0 @ `68e56c6`: clean detached worktree, `gate-linux-arm64.sh`
  pass Debug and Release (173 s), `krdbg_unit` 105 checks/0 failures,
  `platform_boundary` clean; empty `56BCC5339740DCA6`, loaded
  `3DAD6F9400E135E2`.
- [x] **M6.3.2** ARM64 tarball; no cross-build substitute.
  Evidence: `krdbg-0.2.0-linux-arm64.tar.gz`, 371,240 bytes, SHA-256
  `2AC4D44ACF8CF681A707CE6498894E64922AAFF58B24F1E236B2CE2CC0439A1C`;
  artifact path on the Pi:
  `/home/kevinro/repos/krdbg/build/m6.3/checkout/build/release/krdbg-0.2.0-linux-arm64.tar.gz`.
- [x] **M6.3.3** Clean-extraction smoke test.
  Evidence: extracted outside the build tree; `sha256sum -c SHA256SUMS` all OK;
  `./krdbg_demo --headless --state loaded --screenshot loaded.ppm` exit 0,
  frame `DE4BCC6064D8B4F7`; `ELF 64-bit LSB pie executable, ARM aarch64`.

### M6.4 CI and release

- [x] **M6.4.1** ARM64 tester entry required at G6.
  Evidence: `docs/arm64-test-log.md` entry 2026-11-20T22:48:28-08:00 @
  `68e56c6` records the 0.2.0 ARM64 package, smoke test and hashes.
- [x] **M6.4.2** Release artifacts are produced for Windows and Linux x64; ARM64
      packaging is verified by the tester log.
  Evidence: the 0.2.0 artifacts were built and attached by release workflow
  `44877925433` on `v0.2.0` (`228fd03`). That workflow was removed on 2026-11-23;
  packaging is now run by hand with the scripts in `docs/release.md`.
- [x] **M6.4.3** Checksums and release notes.
  Evidence: each artifact carries `SHA256SUMS`; the release uses
  `docs/release.md` as its notes; the attached assets are:
  `krdbg-0.2.0-windows-x64.zip` 266,124 B / SHA-256
  `b8925cca276d52bd074d16ed32486636ab3ddc09dba12938db5c41fde76f0e55`,
  and `krdbg-0.2.0-linux-x64.tar.gz` 454,656 B / SHA-256
  `fcccf912705d03ebd117eb0a51f8e9d21545e6e9e595a16c6e8c7bc48ccfceec`.

### M6.5 Documentation

- [x] **M6.5.1** `README.md` install/run instructions.
- [x] **M6.5.2** `docs/` for settings schema, adapters, CI, release layout and
      licenses.
- [x] **M6.5.3** `AGENTS.local.md` current; no stale gate commands.
- [x] **M6.5.4** `PLAN.md` and this file reflect the shipped state.

### M6.6 Post-v1 (tracked, non-blocking)

- [x] **M6.6.1** DAP server from the same session. Implemented 2026-12-05:
      `krdbg --dap` serves the Debug Adapter Protocol over stdio on the same
      `DebugSession` (`docs/dap.md`); launch/attach, line breakpoints, continue,
      line/instruction stepping, threads/stack/scopes/variables, `source`,
      `evaluate` and `readMemory` are covered, with unit and real-binary tests.
      `<vm> dbg --dap` still needs the VM front-end option wiring; `pause`
      cannot interrupt the synchronous `continue`.
- [x] **M6.6.2** Additional VM adapters: kr216 and kr232.
- [ ] **M6.6.3** Multi-core scheduler run.

The kr232 adapter is full source-level coverage. The kr216 adapter is
assembly/source-level with no devices and no in-tree fixture or test. See §8.1.

### Gate G6 — Release

- [x] **G6.1** Windows artifact runs; no `SDL2.dll`.
- [x] **G6.2** Linux x64 tarball runs; no bundled SDL2.
  Evidence: `krdbg-0.2.0-linux-x64.tar.gz`; extracted smoke exit 0 with frame
  hash `DE4BCC6064D8B4F7`; `SYSTEM-REQUIREMENTS.txt` names SDL2 2.32.
- [x] **G6.3** ARM64 artifact runs on the Pi.
- [x] **G6.4** Windows/Linux CI release green; ARM64 tester entry recorded.
- [x] **G6.5** Goldens and functional tests pass; ARM64 hash recorded by the tester.
- [x] **G6.6** Docs and checksums present.
- [x] **G6.7** No open BLOCKS or FIX-BEFORE findings.

### 8.1 Post-0.2.0 adapter status

| Adapter | Level | Devices | Source build | In-tree tests | Golden |
|---|---|---|---|---|---|
| KR32 | full | COM, framebuffer, embedded OS | yes | `tests/test_kr32_adapter.cpp`, 7 cases | `goldens/kr32-loaded.hash` |
| KR16 | full | COM; no framebuffer or kernel | yes | `tests/test_kr16_adapter.cpp`, 8 cases | `goldens/kr16-loaded.hash` |
| KR216 | assembly/source | none | no | none | none |
| KR232 | full | COM, framebuffer, kernel+user | yes | `tests/test_kr232_adapter.cpp`, 14 cases; 2 host-build cases in the same binary | `goldens/kr232-loaded.hash` |

The default `windows-msvc` and `linux-wsl` presets build every adapter off.
`scripts/check-two-adapters.ps1` configures kr216 and kr232 and builds
`krdbg_tests`; the Linux gate builds the whole two-adapter tree and runs CTest,
so it also builds `krdbg_kr232_tests`. No gate builds kr32 or kr16. One configure
with all four adapters was built at `3c28e32`; no gate repeats it.

Known gaps:

- kr216 has no fixture, test file or golden. Its adapter is compiled by the
  two-adapter configure but not exercised functionally.
- The host build chain accepts kr32, kr16 and kr232 sources; it rejects kr216
  sources (`src/host/build_chain.cpp`). A kr216 image loads directly. The demo's
  `--target` help still lists kr216 (`apps/demo/main.cpp`).
- `cmake/check-platform-boundary.cmake` scans for kr32, kr16 and krc, not for
  kr216 or kr232. A VM header using either new prefix could enter the UI or core
  without failing the boundary check.

### 8.2 M7 — Working kr232 debugger (G7, post-0.2.0)

**Goal:** the surface debugs a real kr232 program rather than the fake target —
load, source, breakpoints, run/step, inspection, COM/video, kernel+user, and the
multi-file `startrekng` example — on Windows and Linux, headless-tested. Design
and acceptance: `docs/working-debugger-plan.md`, A1–A20. Decisions D1–D6 are
settled there and summarised in `PLAN.md` §8.2.

P0 — the debugger runs:

- [x] **M7.1** Adapter-enabled presets `windows-msvc-kr232` and `linux-wsl-kr232`
      (plus release pairs) with `KRDBG_KR232_ADAPTER=ON`,
      `KRDBG_KR232_ROOT=../kr232` and the compiler prefix.
- [x] **M7.2** `scripts/build-debugger.ps1` / `.sh`: check the tree and the
      package, configure, build, and run a headless smoke load.
- [x] **M7.3** Startup chooser (D2): recent files and fixtures; the fake target
      only under `--fake`; no loaded-looking surface when nothing is loaded.
- [x] **M7.4** Target selection from the image extension, and an explicit target
      for a source build (today it defaults to kr32).
- [x] **M7.5** Keyboard contract: letter keys through `character`, `F9`,
      `Shift+F11`, and the video-window forwarding path.
- [x] **M7.6** Host services: clipboard on Win32 and SDL2, and a Linux file
      dialog (`zenity`/`kdialog`), with a clear error when neither exists.
- [x] **M7.7** Source roots in the load flow and settings; resolve against the
      image directory, the roots and the working directory; show the unresolved
      path instead of an empty pane.
- [x] **M7.8** Ship the D1 artifact (kr232 linked); the adapter-free artifact
      remains the UI-golden baseline.
- [x] **M7.9** `docs/debugging-kr232.md` and README: prerequisites, the one
      command, the fixtures, the startrekng images and the source root.
- [x] **M7.10** CTest smoke: configure with kr232, load `loaded.kr232` headless,
      assert target, PC/line and one step.
- [x] **M7.11** `--kr232` RESET keeps `loaded_image` and `ProgramInfo`, so the
      title and path survive a restart.

P1 — kr232 end to end:

- [x] **M7.12** kr232 kernel+user (D3): CLI pair, host `supports_kernel_load()`,
      KERNEL button, and a RESET that restores both images.
      `--kr232-kernel` + `--kr232-program` load the pair; the
      `krdbg_kr232_kernel_pair` CTest row runs to the user entry and resets it.
- [x] **M7.13** Stop-at-main as a setting, implemented as an owned temporary
      breakpoint on the first tick with a bounded run. `dbg.stop_at_main` is read
      at load; loads record main's first line and the first frame runs to it with
      `run_to_address` (owned breakpoint). Headless renders do the same before
      drawing.
- [x] **M7.14** Run limits and distinct stop reasons (budget, halted, fault);
      RUN stays responsive. Step, run, run-to and tick record `StopResult`; the
      status bar names breakpoint, halt, fault or the instruction limit, and
      `dbg.instruction_limit` is read at run start.
- [x] **M7.15** Breakpoints persist across RESET/rebuild, line breakpoints
      re-resolve, enable/disable state survives, and the panel navigates.
      `kr232_line_breakpoints_survive_restart_and_replace` covers restart and
      `replace_target`; the panel toggles enable/disable and opens the source line.
- [x] **M7.16** Source model: multi-file list, follow vs pin, per-file cache,
      unresolved markers, paths that survive a reload. The dropdown and PIN are
      existing surface behaviour; `load_source` now caches text per source id and
      clears it when the program changes.
- [x] **M7.17** Inspection on all fixtures: locals/globals at frame N,
      aggregates, two-frame unwind, kernel/user memory, variable-length
      disassembly. KRCompiler now emits kr232 type records and sized globals;
      the fixtures were regenerated and `kr232_scenario_globals_and_members`
      expands `points[2]` to two structs and each to its `x`/`y` fields.
- [x] **M7.18** Devices: COM output/input and VIDEO on `session.kr232`, the tab
      rule when both exist, screen focus and function-key forwarding.
      `kr232_scenario_devices` reads the console byte and the committed 800x600
      frame through the session.
- [x] **M7.19** Scripted fixture scenarios A1–A17, headless, in CTest.
      Session rows cover A1/A4–A11/A13; `krdbg_kr232_running_row`,
      `krdbg_kr232_reset_row`, `krdbg_kr232_breakpoint_row` and the startrekng
      golden add A2/A3/A12/A14 surface rows; A6 is covered by the aggregate
      scenario and A17 by `surface_status_text_names_the_stop` and
      `krdbg_kr232_status_row` (`halted: halted with status 7`).
- [x] **M7.20** kr232 step/unwind: synthetic frame at R13 = 0, `InstructionOver`
      across the `ENTER`-updated chain, step-out guard as an explicit stop.
      `unwind()` publishes the current position as frame zero; `InstructionOver`
      treats a function change as entering a callee; step-out from the outermost
      frame reports "no caller frame" instead of running to the guard.
- [x] **M7.21** A `GroupKind::Flags` group with per-bit Z/N/C/V/I/T/K read/write;
      K and I read-only.
- [x] **M7.22** Stop reason in the status line and source autoscroll to the PC.
- [x] **M7.23** Unresolved line breakpoints are marked, not drawn as live.
- [x] **M7.24** Honest kr232 COM status (RX/TX from the machine, overrun
      reported).
- [x] **M7.25** startrekng (D6): script + scenario + golden in every gate.
      The script builds both images; `kr232_scenario_startrekng` checks the
      nine sources, functions, main breakpoint, locals and a step;
      `krdbg_kr232_startrekng_golden` renders the loaded image to a fixed hash
      when the build tree contains the image.

Evidence (2026-11-27): the kr232 presets configure from a clean tree;
`scripts/build-debugger.ps1 -Clean` reports `BUILD DEBUGGER: PASS`; CTest is
8/8 and the unit binary is 117 tests, 0 failures; the headless goldens are
unchanged; the chooser launches with `--frames 3`; `--kr232 … --reset` and
`--load kr232_min.c --target kr232` both exit 0. M7.7 resolves roots on the next
load; an image reload does not re-resolve them until M7.16. M7.21/M7.24:
`kr232_adapter_flags_are_per_bit`, `kr232_com_status_tracks_the_console` and
`kr232_adapter_reset_restores_the_kernel_and_user_pair` pass (20 kr232 tests).
M7.12: `krdbg_kr232_kernel_pair` passes, and the rendered pair shows
`userprint.s` at PC `0x08000008` with per-bit FLAGS. M7.9:
`docs/debugging-kr232.md` and the README entry landed. M7.13/M7.14: startrekng
stops at `main_script.cpp`/`0x000080DC` after the deferred first-frame run, and the
`loaded.kr232` halt renders `halted: halted with status 0` in the status bar.
M7.20: 21 kr232 tests, including `kr232_session_step_out_without_a_caller_stops`.
M7.22: startrekng at 200,000 instructions shows `galaxy.cpp` lines 221–250 with the
PC line in view. M7.23: `--break-line 1` renders `crt0.s:1  (unresolved)` and a dim
gutter square. M7.15/M7.16/M7.18: the five `kr232_scenario_*` CTest rows and the
breakpoint-persistence row pass (27 kr232 tests, 0 failures); source text is
cached per source file. M7.17 stays open: krc emits no KDBG type records, so the
committed `aggregate.kr232` cannot expand its members. M7.25: the startrekng
scenario passes and its loaded-state frame hash is
`EAB8F6EEC580D84F`; CTest is 12/12. M7.17: KRCompiler `ff72fce`/`a9e22a0`
emits kr232 type records and sized globals; the fixtures were regenerated
(29 kr232 tests) and a rendered `aggregate.kr232` shows `GLOBALS (2)` with
`points = [2]`; expanding it returns `x`/`y`. M7.19: CTest is 13/13, including
`krdbg_kr232_status_row` (`halted: halted with status 7`), and `krdbg_tests` is
118; all M7 tasks are checked.

Gate G7:

- [x] **G7.1** The kr232 presets configure and build on Windows and Linux.
- [x] **G7.2** A1–A20 pass headless in CTest on both platforms.
- [x] **G7.3** startrekng builds from a clean `build/` and its scenario passes.
- [x] **G7.4** The D1 artifact loads a kr232 image; the UI-golden artifact is
      unchanged.
- [x] **G7.5** No open BLOCKS or FIX-BEFORE finding remains.

### 8.3 M8 — KR32 parity (G8, post-M7)

Close every row of the parity matrix in `docs/working-debugger-plan.md` §5 that
is still short of KR32, and prove the interaction suite on both platforms.

- [x] **M8.1** Matrix audit: every §5 row marked yes only where a test or a gate
      run proves it; the P3-target rows are the only ones left as future work.
- [x] **M8.2** Settings persistence: the demo host saves the merged settings and
      loads them at start. The user document location resolves as `--settings
      FILE`, then `KRDBG_SETTINGS`, then the platform config path, with a
      deterministic LOCALAPPDATA/XDG-state write fallback and an opt-in
      `<workspace>/.krdbg/user-settings.json` fallback; an explicit path is never
      silently redirected, and the project document is never written. Startup,
      load, save and failure diagnostics name the active path and the reason.
      `--set ID=VALUE` is the headless route. CTest `krdbg_settings_persist`
      covers override precedence, the local fallback, an unwritable primary, a
      malformed document and recent-project persistence; the
      `settings_path_*`/`settings_recent_projects_persist_*` unit rows cover the
      resolver itself.
- [x] **M8.3** Toolbar step/over/out and breakpoint buttons, matching KR32's
      toolbar; layout rects and all UI goldens updated.
- [x] **M8.4** A Build action: the toolbar BUILDs a source program and reloads
      it, separate from RESET (which restarts the current image).
- [x] **M8.5** Hover tooltips for the controls that still lack them (stats,
      toolbar buttons, breakpoint rows), with interaction assertions.
- [x] **M8.6** Interaction suite: synthesize click/key events for the new
      toolbar/Build/tooltip paths, assert panel state and a frame hash.
- [x] **M8.7** kr232 state goldens: loaded, breakpoint set, settings open and
      variables expanded (aggregate array and element).
- [x] **M8.8** G8 gate run on Windows and WSL: full CTest and the bare gates.

Gate G8:

- [x] **G8.1** Every row of the §5 matrix is `yes` on Windows and Linux.
- [x] **G8.2** The interaction suite synthesizes events and asserts state and a
      frame hash; it runs in the gate.
- [x] **G8.3** The four kr232 state goldens are recorded and stable.
- [x] **G8.4** The adapter-free goldens and the two-platform gate pass.
- [x] **G8.5** No open BLOCKS or FIX-BEFORE finding remains.

### 8.4 S1 — Excellent debug symbols (gate GS, post-M8)

The P3 gate names G9/G10 are reserved for DAP and the plugin ABI; this separate
tracker covers the debug-symbol project. Requirements: truthful C++ and assembler
source lines; functions with display names and bounds; parameters and named
locals (including aggregates and register-promoted locals); external and internal
globals; call stacks; a reusable guide; fixtures and cross-platform verification.

- [x] **S1.1** Reference work: `docs/debug-symbols-reference.md` (KR32 record
      contract), `docs/kr232-debug-symbols-gap.md`, `docs/register-promoted-locals.md`
      and `docs/backend-debug-symbols-guide.md` (portable playbook) are committed.
- [x] **S1.2** kr232 producer, phase 1 (KRCompiler `923bca2`): definition line and
      `.debug_line` per instruction before the prologue, per-file source ids for
      header code, `.debug_line 0` for synthesized functions, V for named
      `.addr`/`.addr.N` variables only, W kinds and a function K scope, recorded
      frame slots protected from the dead-store passes, shadowed locals kept in
      slots, kr232 never promotes recorded allocas (ADR 0052).
- [x] **S1.3** krdbg consumer (`e71fabf`): FunctionInfo display name + symbol
      identity from K, KDBG Location/P ranges translated, PC-aware selection
      (register in frame 0, unavailable in callers, home slot outside ranges,
      `<optimized out>`), members through the resolved location, register display,
      duplicate V rows collapsed.
- [x] **S1.4** kr232 producer, phase 2 (KRCompiler `fcbf8f7`): `.debug_function`
      for every lowered function (display name, symbol, frame, result type),
      assembler-emitted F records with per-object hashed range/scope labels,
      G for every `.debug_global` including internal linkage, and shared-linker
      dedupe of repeated F/V/W/G records; epilogue rule documented.
- [x] **S1.5** Symbol fixtures F1–F6 and the session-level CTest matrix are
      committed (`tests/fixtures/kr232/src/`, `symbols_*.kr232`,
      `promoted_o1.kr232`, `tests/test_kr232_symbols.cpp`, CTest row
      `krdbg_kr232_symbols`); 58 cases pass and fixture drift is 11/11.
- [x] **S1.6** Windows and WSL verification: CTest 18/18 on both platforms, the
      symbol row and fixture drift included; the bare gates pass; Windows
      startrekng renders `811261FE3A1C2871` and WSL `507B8E948545F669` from the
      new symbol compiler. A rendered startrekng session shows real header lines,
      display-name frames, `this`, and internal globals.
- [x] **S1.7** kr216/future rollout recipe recorded in
      `docs/backend-debug-symbols-guide.md` (ordered porting checklist and the
      kr216 current-state deltas); applying the fixes to each target is follow-up
      work outside this kr232 goal.
- [x] **S1.8** Tracker and evidence kept current for each completed task.

Gate GS:

- [x] **GS.1** Every line record names a real source line, the definition line maps
      to the function start, and no prologue/cross-function generated-assembly
      line leaks, for C++, C, `.s` and startrekng.
- [x] **GS.2** Parameters and locals (including aggregates) show names, kinds and
      values at frame 0 and frame 1; compiler temporaries are absent; `-O1` keeps
      named locals in their homes; `-O2` is documented as unsupported for variable
      inspection until a P producer exists.
- [x] **GS.3** External and internal globals are listed with types and sizes and
      no cross-TU collisions; call stacks show display names and valid bounds,
      including static functions.
- [x] **GS.4** The symbol fixtures run green in CTest on Windows and WSL, and the
      existing gates and goldens pass.
- [x] **GS.5** No open BLOCKS or FIX-BEFORE finding remains.

### 8.5 S2 — kr216 capability parity (gate GS216, post-S1)

Tracks applying the kr232 debugger and symbol work to kr216. The adapter and
producer slices have landed; the follow-ups are tracked as task-20.

- [x] **S2.1** kr216 adapter parity (`099e56f`): console IComPort, frame-zero
      unwind independent of debug records, reset that rebuilds the machine,
      R0/R1/R11 and fault-window semantics, hex disassembly, committed fixtures,
      14 adapter/scenario tests, seven conditional CTest rows, fixture drift and
      `docs/debugging-kr216.md`.
- [x] **S2.2** kr216 producer symbols (KRCompiler `e2dd57c`): per-object labels
      for internal functions and globals, shadowed `.addr.<n>` locals, no
      recorded-local promotion at `-O2`; 328/328 compiler tests; two-TU static
      ranges and G addresses distinct; 0 out-of-range L records on a real image.
- [ ] **S2.3** kr216 assembler debug bridge for hand-written `.s` (task-20):
      F/G/L records from labels and explicit `.debug_*` directives instead of an
      entirely absent `.kdbg`; crt0 frame named.
- [ ] **S2.4** kr216 same-named static variable identity and the wrapper `main`
      display name (task-20).
- [ ] **S2.5** Per-target defaults for kr216 after the defaults audit and
      settings architecture land; keep kr216 debug builds at `-O0`/`-O1` until
      its location policy is confirmed and never import kr232's `-O2` by default.
- [ ] **S2.6** Combined verification after the settings and follow-up work:
      regenerate kr216 fixtures with the improved producer/assembler, run the
      adapter/symbol tests and full CTest on Windows and WSL, and update the
      guide's kr216 section.

Gate GS216:

- [ ] **GS216.1** A hand-written `.s` image exposes source lines, function and
      data labels and any declared local; the absence of a bridge is honest for
      input that declares nothing.
- [ ] **GS216.2** Two TUs with same-named `static` helpers/globals show distinct
      frames, addresses and inspectable variables.
- [ ] **GS216.3** kr216 fixtures and CTest rows are green with the adapter
      enabled, the fixture drift check matches, and the combined bare gates still
      pass.
- [ ] **GS216.4** The per-target default values for kr216 are reviewed and
      recorded; no global `-O2` default is introduced for targets that promote
      recorded locals.
- [ ] **GS216.5** No open BLOCKS or FIX-BEFORE finding remains.

---

### 8.6 T1 — text display and the DISPLAY tab

The optional text-terminal interface and the DISPLAY device tab are in `main`
(task-23), without wiring any VM adapter:

- `target.h` adds `TextCell`, `TextCursor`, `TextDisplayView`, `TextKey`,
  `TextButton`, `ITextDisplay` and `IDebugTarget::text_display()`, plus
  `TargetLayout::has_text_display`. All default to null/false, so every adapter
  that does not implement a terminal is unchanged; the kr216 and kr232 adapter
  tests assert the null.
- `DebugSession::text_display()` exposes it. The bottom-right device panel is now
  a tab strip of the devices a target provides: `DISPLAY` first and the default
  when present, then `COM1` (debug serial) and `VIDEO`. DISPLAY renders the whole
  grid with the mono font, per-cell XRGB colours and an inverse cursor, scaled to
  fit, and `POP OUT` shows it at natural size in the auxiliary window.
- Guest input routing: clicking the grid grants terminal guest focus; printable
  keys, Ctrl-V paste (CRLF→LF), Backspace 8, Tab 9, Enter 13, Left 0x0102,
  Right 0x0103 and Escape 27 are forwarded as device key values, and a
  cell-coordinate click carries the left/right/middle bit. `Escape` reaches the
  guest and then releases focus. Function keys F5/F6/F9–F11 still reach the
  debugger, and no single-letter debugger shortcut applies while the terminal has
  guest focus. DISPLAY and COM input never share a queue.
- Repaint policy (task-27): `src/ui/display_dirty.h` diffs the cached snapshot
  against the host's next `TextDisplayView` per cell. Only changed cells plus the
  cursor's old and new cells are repainted; rows/cols (or a missing/short span) is
  the only full-rebuild trigger. The diff's changed flag gates
  `present_display_window()`, so an idle display does not rebuild or re-upload a
  frame every UI tick; the pop-out is presented on change, on opening and from
  the presenter's retained copy after a resize.
- Flicker and aspect (task-27): both Win32 windows paint through a retained
  memory bitmap and blit once from it (the video window no longer fills the window
  DC black before drawing a frame, and its class background brush is removed);
  SDL2 keeps its renderer/vsync path and repaints a resized pop-out from its
  retained texture. The popped-out VIDEO/DISPLAY window is aspect-locked to the
  presented frame (640x480 default) with `WM_SIZING` on Win32 and a
  recursion-guarded resize correction on SDL2; the main window is unconstrained.
- Tests: `fake_target` grew an opt-in `FakeTextDisplay` (deterministic
  tic-tac-toe grid plus recorded keys/text/clicks); new unit tests cover the
  optional interface, deterministic rendering, key/paste/click forwarding,
  shortcut isolation, DISPLAY/COM separation and the pop-out; the new
  `goldens/display.hash` captures the DISPLAY tab with the fake grid, and every
  pre-existing golden is unchanged because the fake target's display is opt-in.
- The kr216 and kr232 adapters now wrap their machine's shared `krc::display`
  terminal in `ITextDisplay` (task-26): `frame()` snapshots the grid and cursor,
  `send_key`/`send_text`/`send_click` call the machine's display push helpers,
  `layout.has_text_display` is set, and the adapters' fixture drift and unit
  suites were regenerated against a current KRCompiler prefix (`krc-display`).
- DISPLAY is live in both adapter builds: `display.kr216` and `display.kr232`
  drive text and input through the display ABI (prompt, host-edited line,
  forwarded key and click on kr216) and prove COM carries only the fixture's
  debug-serial marker; the kr216 fixture links fixture-side ABI wrappers instead
  of libc, so its bytes are reproducible on Windows and Linux, and
  `display.kr232` uses the SYS 1/2 stdio path.
  `kr232_scenario_startrekng` now asserts the display grid and empty COM instead
  of the old console stream; both fixtures are committed and covered by the
  drift checks.
- Video-window input (2026-11-29): when the target provides a text display, printable keys pressed while the VIDEO window has guest focus are forwarded through `IDebugTarget::text_display()` so framebuffer guests and terminal guests receive them by the same path; `tests/test_surface.cpp` covers `surface_video_focus_sends_guest_keys_to_the_text_display`. The kr232 adapter also mirrors printable key codes into the machine's keyboard event page, because a framebuffer guest may read that page instead of the terminal key queue. The popped-out VIDEO window path and the adapter keyboard-page mirror are not yet asserted directly; that remains a test gap.
- Video-window input coverage (2026-11-29): the popped-out VIDEO key route now has its own binary, `krdbg_video_input_tests`, because the factory presenter cannot be injected in-process: `tests/test_presenter.*` mimics the null presenter but lets a test deliver the OS events the surface polls, and two tests prove a printable key reaches the target text display with an empty COM queue while F5 stays with the debugger. `krdbg_kr232_tests` also asserts that `send_key` mirrors printable codes into the keyboard event page (one push, one event; the terminal queue still receives it) and that a code at or above 256 is not mirrored. Gates: Windows PASS with the new ctest row in Debug and Release, Linux PASS with 54/54 two-adapter tests.
- `scripts/build-tictactoe-kr216.ps1` / `.sh` rebuild KRCompiler's real
  tictactoe example for kr216 with the current runtime and no getchar/rand shims;
  when the transient image exists, `krdbg_kr216_tictactoe` runs it through the
  adapter and asserts the board, the computer's reply and that stdio never
  reaches COM.
- Re-recorded goldens after the adapters began defaulting to the DISPLAY tab:
  `kr232-breakpoint[-linux].hash`, `kr232-variables[-linux].hash` and the two
  per-platform startrekng hashes in `CMakeLists.txt`; the adapter-free goldens,
  including `display.hash`, are unchanged.
## 9. Evidence log

Record the real command and result. Do not pre-fill expected output.

Rows that name a GitHub Actions workflow record the 0.2.0 release as it ran. The
workflows were removed on 2026-11-23; the scripts are the current gate.

| Gate | Platform | Command / script | Result | Commit |
|---|---|---|---|---|
| G0 | Windows x64 | `scripts/gate-windows.ps1` | PASS — Debug and Release configure/build/CTest; empty `F15B00C153682DF8`, loaded `E47FA2651086D075`; no `SDL2.dll`; `GATE WINDOWS: PASS`. CI run `44733345483` also passed `windows-x64`. | `77c4e00` |
| G0 | WSL x64 | `scripts/gate-linux.sh` | PASS — GCC 15.2.0, Debug and Release configure/build/CTest; the same two hashes; `GATE LINUX X64: PASS`. CI run `44733345483` also passed `linux-x64` on Ubuntu. | `77c4e00` |
| G0 | ARM64 | `scripts/gate-linux-arm64.sh` | PASS — BitWhiz entry 2026-11-20T08:36:36-08:00 for main @ `5fd5196`: Debug and Release configure/build pass; CTest 2/2 with the x64 goldens excluded; empty `F15B00C153682DF8`, loaded `E47FA2651086D075` match x64 | `5fd5196` |
| G0 | CI | `.github/workflows/ci.yml`; `docs/arm64-tester.md` | PASS — run `44830559486` (`85f6221`) after removing the ARM64 job: only `windows-x64` and `linux-x64`, both success; ARM64 evidence is tester entry 2026-11-20T14:30:14-08:00 for main @ `81e1c31` (105 gate checks, 0 failures) | `85f6221` |
| G1 | Windows x64 | `scripts/gate-windows.ps1` | PASS — `GATE WINDOWS: PASS` on `2aee61f`; 50 tests, 0 failures; empty `F15B00C153682DF8`, loaded `E47FA2651086D075`; CI run `44783518343` also passed `windows-x64` | `2aee61f` |
| G1 | WSL x64 | `scripts/gate-linux.sh` | PASS — `GATE LINUX X64: PASS` on `2aee61f`; 50 tests, 0 failures; same hashes; CI run `44783518343` also passed `linux-x64` | `2aee61f` |
| G1 | ARM64 | `scripts/gate-linux-arm64.sh` | PASS — BitWhiz entry 2026-11-20T09:28:28-08:00 for `ba568d0`: Debug and Release, 50/50 checks, boundary 14 UI/public + 10 core/kdbg, hashes unchanged; `2aee61f` follow-up pending and non-blocking | `ba568d0` |
| G2 | Windows x64 | `scripts/gate-windows.ps1` | PASS — `GATE WINDOWS: PASS`; Debug and Release CTest 99 tests, 0 failures; thirteen goldens match (empty `56BCC5339740DCA6`, loaded `3DAD6F9400E135E2`); no `SDL2.dll`; boundary 16 UI/public + 12 core/kdbg clean | `ad4f8dc` |
| G2 | WSL x64 | `scripts/gate-linux.sh` | PASS — `GATE LINUX X64: PASS`; Debug and Release CTest 99 tests, 0 failures; the same thirteen hashes; no `SDL2.dll` | `ad4f8dc` |
| G2 | ARM64 | `scripts/gate-linux-arm64.sh` | PASS (non-blocking) — BitWhiz entry 2026-11-20T10:28:51-08:00 for `ad4f8dc`: Debug and Release, 99 checks, boundary 16 UI/public + 12 core/kdbg, empty `56BCC5339740DCA6` / loaded `3DAD6F9400E135E2` match; `3886d47` is docs-only | `ad4f8dc` |
| G3 | Windows x64 | `scripts/gate-windows.ps1`; adapter ON with `cmake -S . -B build/windows-kr32 -DKRDBG_KR32_ADAPTER=ON -DKRDBG_KR32_ROOT=C:/Users/kevin/source/repos/KR32` then `krdbg_tests` | PASS — bare gate 99 tests, 0 failures, thirteen goldens, no `SDL2.dll`; adapter ON Debug 106 tests, 0 failures, Release 106 tests, 0 failures; real-target golden `19D243A88CB8EF35` | `f349fac` |
| G3 | WSL x64 | `scripts/gate-linux.sh`; adapter ON with `cmake -S . -B build/linux-kr32 -DKRDBG_KR32_ADAPTER=ON -DKRDBG_KR32_ROOT=/mnt/c/Users/kevin/source/repos/KR32 -DKRDBG_PLATFORM=sdl2` then `krdbg_tests` | PASS — bare gate 99 tests, 0 failures, thirteen goldens, no `SDL2.dll`; adapter ON 106 tests, 0 failures; real-target golden matches Windows | `f349fac` |
| G3 | ARM64 | `scripts/gate-linux-arm64.sh` (adapter OFF); extra adapter-ON build with `-DKRDBG_KR32_ROOT=/home/kevinro/repos/kr32 -DKRDBG_PLATFORM=null` | PASS — tester entry 2026-11-20T11:49:04-08:00 @ `9d63589`: gate 99 checks, 0 failures; entry 2026-11-20T11:54:14-08:00 @ `7539b23`: adapter ON **106 checks, 0 failures**, real-target golden `19D243A88CB8EF35`; sibling KR32 `aa120ad` is host evidence, not pinned | `7539b23` |
| G4 | Windows x64 | `scripts/gate-windows.ps1`; adapter ON with `cmake -S . -B build/windows-kr16 -DKRDBG_KR16_ADAPTER=ON -DKRDBG_KR16_ROOT=C:/Users/kevin/source/repos/kr16` then `krdbg_tests` | PASS — bare gate 99 tests, 0 failures; adapter ON Debug 107 tests, 0 failures, Release 107 tests, 0 failures; 16-bit golden `A1F5B45032915A96` | `0c6b246` |
| G4 | WSL x64 | `scripts/gate-linux.sh`; adapter ON with `cmake -S . -B build/linux-kr16 -DKRDBG_KR16_ADAPTER=ON -DKRDBG_KR16_ROOT=/mnt/c/Users/kevin/source/repos/kr16 -DKRDBG_PLATFORM=sdl2` then `krdbg_tests` | PASS — bare gate 99 tests, 0 failures; adapter ON 107 tests, 0 failures; 16-bit golden matches Windows | `0c6b246` |
| G4 | ARM64 | `scripts/gate-linux-arm64.sh` (adapter OFF); extra adapter-ON build with `-DKRDBG_KR16_ROOT=/home/kevinro/repos/kr16 -DKRDBG_PLATFORM=null` | PASS — tester entry 2026-11-20T13:01:18-08:00 @ `dee054e`: gate 99 checks, 0 failures; adapter ON **107 checks, 0 failures**, 16-bit golden `A1F5B45032915A96`; sibling KR16 `b9f7436` is host evidence, not pinned | `0d5a272` |
| G5 | Windows x64 | `scripts/gate-windows.ps1`; adapter ON with `KRDBG_KRC_PREFIX=build/m5-toolchain` then `krdbg_tests`; `krdbg_demo --load ... --toolchain ...` | PASS — bare 105/0; KR16 115/0, KR32 114/0; host builds C/C++/assembly, RESET, KERNEL and settings; clean archive 115/0 | `e4dd179` |
| G5 | WSL x64 | `scripts/gate-linux.sh`; adapter ON with `KRDBG_KRC_PREFIX=build/m5-toolchain-linux` then `krdbg_tests`; source-load demo | PASS — bare 105/0; KR16 115/0, KR32 114/0; host builds C/C++/assembly, RESET and KERNEL | `e4dd179` |
| G5 | ARM64 | tester entry + adapter-ON build | PENDING (non-blocking) — entry 2026-11-20T14:30:14-08:00 @ `81e1c31` records the 105-check gate and a 115-check adapter-ON build, but the host build-chain tests skip without `KRDBG_KRC_PREFIX`; no end-to-end M5 ARM64 run | `81e1c31` |
| G6 | Windows x64 | release workflow; extracted zip smoke | PASS — `228fd03`/`v0.2.0`; `krdbg-0.2.0-windows-x64.zip` 266,124 B, SHA-256 `B8925CCA276D52BD074D16ED32486636AB3DDC09DBA12938DB5C41FDE76F0E55`; license scan and no `SDL2.dll`; extracted run exit 0 | `228fd03` |
| G6 | Linux x64 | release workflow; extracted tarball smoke | PASS — `228fd03`/`v0.2.0`; `krdbg-0.2.0-linux-x64.tar.gz` 454,656 B, SHA-256 `FCCCF912705D03EBD117EB0A51F8E9D21545E6E9E595A16C6E8C7BC48CCFCEEC`; license scan, no bundled SDL2; extracted run exit 0 | `228fd03` |
| G6 | ARM64 | tester log entry + `--arch arm64` tarball | PASS — entry 2026-11-20T22:48:28-08:00 @ `68e56c6`: 105 checks, 0 failures; `krdbg-0.2.0-linux-arm64.tar.gz` 371,240 B, SHA-256 `2AC4D44ACF8CF681A707CE6498894E64922AAFF58B24F1E236B2CE2CC0439A1C`; extracted aarch64 smoke exit 0 | `68e56c6` |
| G6 | CI | release workflow on tag | PASS — run `44877925433` on `v0.2.0` (`228fd03`): `windows-x64`, `linux-x64` and `release` all success; both assets attached to the GitHub release | `228fd03` |

| G7 | Windows x64 | `scripts/build-debugger.ps1 -Clean`; `ctest --test-dir build/kr232-debugger`; `scripts/gate-windows.ps1`; `scripts/build-startrekng-kr232.ps1 -Clean`; `scripts/package-debugger.ps1` | PASS — `BUILD DEBUGGER: PASS`; CTest **13/13** (A1–A20 rows and the startrekng golden `EAB8F6EEC580D84F`); `GATE WINDOWS: PASS` with empty `56BCC5339740DCA6`, loaded `3DAD6F9400E135E2` and no `SDL2.dll`; the staged D1 artifact reports `krdbg 0.2.0` and loads a kr232 image; startrekng rebuilds from a clean `build/` and its scenario passes | `902fa43` |
| G7 | WSL x64 | mirror + `KRG_PREFIX=/home/kevinro/.local bash scripts/build-debugger.sh`; `ctest --test-dir build/kr232-debugger`; `scripts/gate-linux.sh` | PASS — `BUILD DEBUGGER: PASS`; CTest **13/13** (Linux startrekng golden `2AC8CBA5C069DE87`); `GATE LINUX X64: PASS`, 35/35 unit checks, empty/loaded hashes match | `902fa43` |
| G8 | Windows x64 | `scripts/build-debugger.ps1`; `ctest --test-dir build/kr232-debugger`; `scripts/gate-windows.ps1`; kr32/kr16 adapter builds + full suites | PASS — `BUILD DEBUGGER: PASS`; CTest **17/17**; `GATE WINDOWS: PASS` with empty `423637A6E2C8795B`, loaded `B49CBBA4FF776D43`; kr32 adapter suite **129/129**, kr16 **129/129** | `6778957` |
| G8 | WSL x64 | mirror; `scripts/build-debugger.sh`; `ctest --test-dir build/kr232-debugger`; `scripts/gate-linux.sh`; kr32 adapter suite | PASS — `BUILD DEBUGGER: PASS`; CTest **17/17** (Linux startrekng `4DD52E2F73788C72`); `GATE LINUX X64: PASS`, 39/39 checks; kr32 adapter suite **129/129**, same goldens as Windows | `6778957` |

### G7 evidence

Recorded 2026-11-27T10:55:00-08:00 on `902fa43`.

- The kr232 presets configure and build from clean trees on Windows (`scripts/build-debugger.ps1 -Clean`) and in the WSL mirror (`scripts/build-debugger.sh`); both report `BUILD DEBUGGER: PASS`.
- `krdbg_kr232_unit` has 29 tests including the five fixture scenarios, `kr232_scenario_globals_and_members`, `kr232_scenario_startrekng` (Galaxy.cpp breakpoint, `Console::line` with `this`, scripted run to halt with console bytes) and the breakpoint-persistence test.
- CTest rows: `krdbg_kr232_kernel_pair`, `running_row`, `reset_row`, `breakpoint_row`, `status_row` (`halted: halted with status 7`) and `startrekng_golden`; the per-platform golden hash is recorded in CMake because the compiler-built startrekng image differs by host toolchain.
- A1–A20 map to: A1/A2 `krdbg_kr232_app_smoke` + status row; A3 `surface_run_tick_advances_until_the_target_stops`; A4 `surface_breakpoints_panel_toggles_and_opens_menu` + scenario breakpoint; A5/F10–F11 and line stepping in the scenario and surface tests; A6 aggregate scenario; A7 `kr232_adapter_unwinds_two_frames`; A8 `kr232_scenario_registers_memory_and_disassembly`; A9 same scenario; A10/A11 `kr232_scenario_devices`; A12 reset/breakpoint persistence; A13 kernel pair; A14 the CTest rows above; A15 `kr232_adapter_flags_are_per_bit`; A16 step-over/step-out tests; A17 `surface_status_text_names_the_stop` + status row; A18 `build-info.txt` from the clean script and unmodified KRCompiler sources; A19/A20 `kr232_scenario_startrekng`.
- The D1 artifact is staged at `build/release-kr232/krdbg-0.2.0-windows-x64-kr232` (version and headless kr232 load verified); the adapter-free gate still renders `56BCC5339740DCA6` / `3DAD6F9400E135E2`.
### G8 evidence (KR32 parity)

Recorded 2026-11-27T11:01:12-08:00 on `a11666b`/`e389254`.

- The toolbar gained `BUILD` and `OVER IN OUT BP` (hidden below 1100 px), with hover tooltips; BUILD calls the host reload so a source program is rebuilt while RESET restarts the loaded image.
- Every UI golden was refreshed in one reviewed run with `KRDBG_UPDATE_GOLDENS`; Windows and WSL produce the same values: empty `423637A6E2C8795B`, loaded `B49CBBA4FF776D43`, kr32-loaded `5EB8A7A826F1646C`, kr16-loaded `929826FD64486D7F`.
- Interaction tests: `surface_toolbar_build_steps_and_breakpoint` (BUILD calls reload, OVER steps, BP toggles, the group hides at 900 px) and `surface_toolbar_hover_shows_tooltips` (build/run/step/breakpoint/gear), alongside the existing panel tests.
- Four kr232 state goldens: loaded, breakpoint set (`8CE7176F196F3DCD`), settings open (`C36315131719FBAE`) and variables expanded (`91D248C11CC709CA`).
- The parity matrix rows are `yes` except the P3-target rows (DAP, conditional breakpoints/watchpoints, variable writes and expression evaluation), which belong to G9–G10.
- CTest: kr232 preset **17/17** on Windows and WSL; bare gates `GATE WINDOWS: PASS` and `GATE LINUX X64: PASS`.
### G0.4 window captures

- Windows: `shots/g0-4-windows.png` — 1456x939 including the frame (1440x900 client), PrintWindow, non-blank.
- WSL: `shots/g0-4-wsl.png` — 1516x997 including WSLg's frame, PrintWindow, non-blank; command `cd build/linux-wsl && DISPLAY=:0 ./krdbg_demo --state loaded` from `wsl -e sh -lc` (WSLg: `DISPLAY=:0`, `WAYLAND_DISPLAY=wayland-0`, `/mnt/wslg` present).

### M2.1 layout and input evidence

Recorded 2026-11-20T09:50:48-08:00.

- `ctest --preset windows-msvc -V`: `krdbg_unit` **62 tests, 0 failures**; `platform_boundary` passed; boundary **15 UI/public files clean; 10 core/kdbg files VM-clean**.
- `scripts/gate-windows.ps1`: `GATE WINDOWS: PASS`; empty `5B8F7CFA1DDEE5D2`, loaded `BEFD2141466934DD`; no `SDL2.dll`.
- `scripts/gate-linux.sh`: `GATE LINUX X64: PASS`; empty `5B8F7CFA1DDEE5D2`, loaded `BEFD2141466934DD`; no `SDL2.dll`.
- Goldens: `goldens/empty.hash` `5B8F7CFA1DDEE5D2`, `goldens/loaded.hash` `BEFD2141466934DD`, `goldens/running.hash` `BFAE120D47BC0386` (RUN green, status `running` / `F5 PAUSE`).
- `surface_memory_scrolls_by_wheel_track_and_drag`: wheel moved the memory offset `0 -> 3 -> 0`, a track click paged it above zero, and a thumb drag moved it again.

### M2.2–M2.7 panel, settings and video evidence

Recorded 2026-11-20T10:14:10-08:00.

- `ctest --preset windows-msvc`: `krdbg_unit` **99 tests, 0 failures**; `platform_boundary` passed; boundary **16 UI/public files clean; 12 core/kdbg files VM-clean**.
- Goldens: empty `56BCC5339740DCA6`, loaded `3DAD6F9400E135E2`, running `9BC7D0730872AEC1`, video `3DD9817F353B42F9`; Windows and WSL x64 produced the same four values.
- Settings JSON: `settings_schema_json_round_trips`, `settings_snapshot_json_round_trips_typed_values`, `settings_json_rejects_malformed_or_mistyped_input`.
- Settings dialog: `surface_settings_edit_apply_and_layers` (bool/int edits, layer switch, apply) and `surface_settings_apply_error_keeps_the_dialog_open` (transactional failure, `APPLY & RELOAD`).
- COM: `surface_com_processes_output_and_keyboard_input`, `surface_com_paste_is_lf_normalized_and_bounded`, `surface_hides_com_and_video_when_absent`.
- Video: `video_fit_matches_4_3_16_9_16_10_and_portrait`, `video_fit_rejects_empty_dimensions`, `surface_video_tab_fit_popout_and_focus`.
- Panels: `surface_source_gutter_controls_switch_and_pin`, `surface_disassembly_gutter_and_controls`, `surface_state_edits_a_register_value`, `surface_variables_expand_and_open_the_inspector`, `surface_breakpoints_panel_toggles_and_opens_menu`, `surface_call_stack_selects_a_frame`.
- Run/reset: `surface_run_tick_advances_until_the_target_stops`, `surface_reset_preserves_breakpoints_and_clears_stats`, `surface_load_stops_a_running_target`.

### M3.1–M3.3 and G3 evidence

Recorded 2026-11-20T11:42:43-08:00.

- Bare configuration (`KRDBG_KR32_ADAPTER` absent, therefore `OFF`):
  `scripts/gate-windows.ps1` and `scripts/gate-linux.sh` both end
  `GATE ...: PASS`; CTest 2/2; the unit binary is **99 tests, 0 failures**;
  empty `56BCC5339740DCA6` and loaded `3DAD6F9400E135E2`; no `SDL2.dll`.
- Windows adapter ON (Debug): `cmake -S . -B build/windows-kr32 -G Ninja
  -DCMAKE_BUILD_TYPE=Debug -DKRDBG_KR32_ADAPTER=ON
  -DKRDBG_KR32_ROOT=C:/Users/kevin/source/repos/KR32`, then
  `cmake --build build/windows-kr32 --target krdbg_tests`; **106 tests, 0
  failures**.
- Windows adapter ON (Release): same configure with
  `build/windows-kr32-release` and `CMAKE_BUILD_TYPE=Release`; **106 tests, 0
  failures**.
- WSL adapter ON: `cmake -S . -B build/linux-kr32 -G Ninja
  -DCMAKE_BUILD_TYPE=Debug -DKRDBG_KR32_ADAPTER=ON
  -DKRDBG_KR32_ROOT=/mnt/c/Users/kevin/source/repos/KR32
  -DKRDBG_PLATFORM=sdl2`, then `cmake --build build/linux-kr32 --target
  krdbg_tests`; **106 tests, 0 failures**, including the same real-target
  golden.
- Missing-tree failure: configuring with
  `-DKRDBG_KR32_ADAPTER=ON
  -DKRDBG_KR32_ROOT=C:/Users/kevin/source/repos/does-not-exist` stops with
  `KRDBG_KR32_ADAPTER=ON expects the KR32 source tree at
  'C:/Users/kevin/source/repos/does-not-exist' (CMakeLists.txt and
  include/kr32/core/machine.h).`
- Fixture: `tests/fixtures/kr32/m3.kr32` is 5,747 bytes, built from `m3.c` with
  `krc -O0 -c` plus `krld` and KRCompiler's `crt0.s`; `krc --dump-symbols`
  reports KDBG `functions=2 symbols=1 variables=5`; SHA-256
  `84CC57C417A2C4BD3931DC0E996A8CD518057545794F13869E79CC0F52E73AF0`
  reproduces byte-for-byte. `README.md` and `regenerate.ps1` in that directory
  carry the recipe.
- Integration: `tests/test_kr32_adapter.cpp` passes the source breakpoint at
  line 22, line-in to `add:14`, line-over the call to `main:25`, line-out back
  to `main:24/25`, `point.x=3`/`point.y=4` member expansion, caller-frame
  `locals(1)`, `global_counter 7 -> 14`, call stack `add`/`main`, memory read,
  disassembly, COM output `KR32\n`, COM input `A` read back as `65`, restart
  with the line breakpoint preserved, and the embedded OS framebuffer.
- Real-target UI: `goldens/kr32-loaded.hash` is
  `19D243A88CB8EF35`; the deterministic test clock makes Windows and WSL agree.
- OS mode: `load_embedded_os` boots the embedded pair, writes `BootInfo`, and
  returns a non-empty 800x600 framebuffer. The checked-in images carry legacy
  `.debug_info`, so no OS source/locals are available; the KDBG merge branch is
  exercised only when a payload exists.
- G3.4: the existing boundary check reports `16 UI/public files clean; 12
  core/kdbg files VM-clean`; the only KR32 mentions in `src/ui`/`include/krdbg`
  are comments naming the reference UI/palette. `adapters/kr32` is the only
  code that includes a KR32 header.
- G3.5: the adapter resolves `tests/fixtures/kr32/m3.c` from the image directory
  or the repository root; the test asserts the resolved source path exists.
  A clean checkout (`git archive HEAD` extracted under `build/clean-checkout`,
  adapter ON) configured, built and passed the same **106 tests, 0 failures**,
  so the fixture and source path do not depend on the working tree's build
  artifacts.
- Side-by-side: `shots/g3-kr32.png` and `shots/g3-kr32-reference.png` both show
  `main` line 21 at PC `0x10078`, the same disassembly (`LEA R0,[R7+8]`,
  `STORE R0,[R7+16]`, ...), locals `point`/`total`/`input`, and
  `global_counter=7`. KRDBG additionally exposes FPR/tile/control groups and a
  wider source pane; KR32 shows its inline flag row and its own console. The
  differences are presentation, not target behavior.
- G3.2: ARM64 tester entries are recorded. The gate at `9d63589` (adapter OFF)
  passed 99 checks; the extra adapter-ON build at `7539b23` passed 106 checks,
  including `kr32_ui_loaded_state_matches_the_committed_golden`. The extra build
  used `/home/kevinro/repos/kr32` at `aa120ad` and the null presenter, so it is
  host evidence rather than a reproducible gate row.



### M4.1–M4.3 and G4 evidence

Recorded 2026-11-20T12:51:17-08:00.

- Bare configuration: `scripts/gate-windows.ps1` and `scripts/gate-linux.sh`
  both end `GATE ...: PASS`; CTest 2/2; the unit binary is **99 tests, 0
  failures**; no `SDL2.dll`.
- Windows adapter ON (Debug): `cmake -S . -B build/windows-kr16 -G Ninja
  -DCMAKE_BUILD_TYPE=Debug -DKRDBG_KR16_ADAPTER=ON
  -DKRDBG_KR16_ROOT=C:/Users/kevin/source/repos/kr16`, then
  `cmake --build build/windows-kr16 --target krdbg_tests`; **107 tests, 0
  failures**.
- Windows adapter ON (Release): the same configure in
  `build/windows-kr16-release` with `CMAKE_BUILD_TYPE=Release`; **107 tests, 0
  failures**.
- WSL adapter ON: `cmake -S . -B build/linux-kr16 -G Ninja
  -DCMAKE_BUILD_TYPE=Debug -DKRDBG_KR16_ADAPTER=ON
  -DKRDBG_KR16_ROOT=/mnt/c/Users/kevin/source/repos/kr16
  -DKRDBG_PLATFORM=sdl2`; **107 tests, 0 failures**, including the same 16-bit
  golden.
- Missing-tree failure: configuring with
  `-DKRDBG_KR16_ADAPTER=ON
  -DKRDBG_KR16_ROOT=C:/Users/kevin/source/repos/does-not-exist` stops with
  `KRDBG_KR16_ADAPTER=ON expects the KR16 source tree at
  'C:/Users/kevin/source/repos/does-not-exist' (CMakeLists.txt and
  include/kr16/machine.hpp).`
- Fixtures: `tests/fixtures/kr16/m4.kr16` is 2,620 bytes from
  `krc --target=kr16 -O0 -c`; SHA-256
  `D2709C451D4736CBEEFE42D50D2CE65A2EEF45351473AD78AA50CA9008938D58`,
  deterministic. `legacy.kr16` is 1,954 bytes from `kr16 cc -g -O0` + `kr16 ld`;
  SHA-256 `DE35D84DB99BA95012F05F32206ED312B35A24CF86D650B890E832FCE1B132D0`,
  deterministic, and has no `.kdbg`.
- Integration: `tests/test_kr16_adapter.cpp` covers entry PC `0x100`, source
  breakpoint line 18, line-in/over/out across `add`, `point.x=3`/`point.y=4`,
  caller-frame locals, `global_counter 7 -> 14`, call stack `add`/`main`,
  memory, 2/4-byte disassembly, COM status/TX/RX/overrun, output `KR16\n`,
  input `A` read as `65`, restart with the line breakpoint preserved, and the
  legacy `.debug_*` fallback. The legacy fixture maps sources, lines, functions
  and variables.
- UI: `goldens/kr16-loaded.hash` is `A1F5B45032915A96`; Windows and WSL agree.
  `shots/m4-kr16.png` shows four-digit addresses, R0–R4, PC/SP/SR, C/Z/N/V/I,
  COM only, and no `VIDEO` or `KERNEL` button.
- G4.4: the boundary check reports `16 UI/public files clean; 12 core/kdbg
  files VM-clean`; no `src/ui` or public-header source changed. The only KR16
  mentions there are comments naming reference material.
- G4.5: KDBG is preferred and `DebugPath::Kdbg` is reported for the krc-built
  fixture; `DebugPath::Legacy` is reported for the older `.debug_*` image and
  is used only when `.kdbg` is absent.
- Clean checkout: `git archive HEAD` extracted under `build/clean-m4`, adapter
  ON, configured, built and passed the same **107 tests, 0 failures**; the
  fixture source path resolves inside the extracted tree.
- G4.2: ARM64 tester entry 2026-11-20T13:01:18-08:00 @ `dee054e` records the
  adapter-OFF gate at 99 checks and an extra adapter-ON build at **107 checks,
  0 failures**, including `kr16_ui_loaded_state_matches_the_committed_golden`
  (`A1F5B45032915A96`). The extra build used the sibling KR16 tree at
  `b9f7436` and the null presenter, so it is host evidence rather than a
  reproducible gate row.



### M5.2/M5.4/M5.5 evidence

Recorded 2026-11-20T13:49:40-08:00.

- `src/core/tool_settings.cpp` publishes compiler, linker, assembler and debug
  providers; `src/core/settings_host.cpp` prefixes their local ids with
  `cc.`, `ld.`, `as.` and `dbg.` and merges them with a VM provider. The tests
  cover six groups, 19 settings, a dynamic schema refresh, valid apply with
  `reload_required`, invalid value rejection, provider rejection with rollback,
  and schema/value JSON round-trips.
- Windows bare tests: **105 tests, 0 failures**; Windows with the KR16 adapter:
  **115/0**; with the KR32 adapter: **114/0**; WSL bare: **105/0**; WSL KR16:
  **115/0**; WSL KR32: **114/0**.
- `goldens/tool-settings.hash` is `3396C255BD1081B6`; the dialog renders the
  `Build` group (`Defines`, `Include paths`, `Target`) from the aggregate
  schema with no `src/ui` change. Screenshot: `shots/m5-tool-settings.png`.
  The demo host itself uses the aggregate; its settings state is
  `shots/m5-settings.png` (`C36315131719FBAE`).
- `krdbg_settings --describe-settings` emits the aggregated JSON; the schema
  starts with groups `cc.build`, `cc.codegen`, `ld.layout`, `as.output` and
  `dbg.sources` and settings such as `cc.target`, `cc.optimization`,
  `ld.base`, `as.syntax`, `dbg.source_roots`.
- `krdbg_settings --settings build/m5-settings.json`, where the file sets
  `cc.optimization=-O1`, `ld.map=true` and `dbg.instruction_limit=2000`, exits
  0 and prints values `cc.optimization: "-O1"`, `ld.map: true`,
  `dbg.instruction_limit: 2000`.
- KRCompiler `402cfaf` (4.14) is the pin. Its installed package contains
  `bin/krc`, `bin/krld` and `share/krc/sysroot`; `krdbg_host` validates that
  layout and only runs the executables. No KRCompiler build tree is referenced.
- `krdbg_demo --headless --load tests/fixtures/kr16/m4.c --target kr16
  --toolchain build/m5-toolchain` exits 0 and renders the built KDBG source;
  the same path works for `.cpp` and `.s` and for KR32. Direct `.kr16`/`.kr32`
  loads bypass the build chain.
- `host_build_chain_builds_c_cpp_and_s` builds KR16 C/C++/assembly and KR32 C;
  `host_rebuild_preserves_line_breakpoints` rebuilds and retains the line
  breakpoint. `krdbg_demo --reset` exits 0. `krdbg_demo --kernel` loads the
  embedded KR32OS pair; KR16 exposes no KERNEL button.
- Clean-checkout source resolution is G5.7: `git archive HEAD` extracted under
  `build/clean-m5-final` at `3b37999`, configured with the KR16 adapter ON,
  built and passed **115 tests, 0 failures** with the same
  `KRDBG_KRC_PREFIX`; the host built `tests/fixtures/kr16/m4.c` from inside
  the extracted tree.
- G5.1, G5.2, G5.3, G5.4, G5.5 and G5.6 are covered by the commands and tests
  above. G5.2 builds KR16 C/C++/assembly and KR32 C; G5.3's
  `host_rebuild_preserves_line_breakpoints` and `krdbg_demo --reset` cover
  rebuilds; G5.4's `krdbg_demo --kernel` loads the embedded pair; G5.5's
  aggregate dialog is captured in `shots/m5-settings.png`.



### M0.9.1 Doctor output

Command: `.agents/templates/doctor.msvc.ps1` on BigBrain, 2026-11-20T04:06:19-08:00.
Exit code: 0.

```text
msvc      14.51.36231
cl        C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64\cl.exe
studio    C:\Program Files\Microsoft Visual Studio\18\Community
sdk       C:\Program Files (x86)\Windows Kits\10\Include
cmake     cmake version 4.3.1-msvc1 (developer environment)

doctor: this machine can build, but only from the Visual Studio developer environment
        initialise it with: "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
        or run the project build entry point, which does that for you
```

---

### M6.1/M6.2 evidence

Recorded 2026-11-20T22:14:07-08:00.

- Added the root MIT `LICENSE` (`Copyright (c) 2026 Kevin Ross`), byte-identical
  to kr16's (`E388F238157D84C25BDB7D89637A6B286915AB7737F420DD994BC9A257A3C77F`);
  `PLAN.md` §11 records the MIT decision and the artifact license payload.
- Re-vendored `third_party/krc-debug` unchanged from KRCompiler
  `e04b3b27541d62d98d6779e66f4508c77e91a1f6` (KDBG v1.1):
  `include/krc/debug/kdbg.h` and `src/debug/kdbg.cpp`. File SHA-256 values are
  `02846961...39AA` and `F700474A...60A3`; `third_party/krc-debug/README.md`
  records the commit and version, and `docs/licenses.md` records the MIT copy.
- Built the isolated `krc`/`krld` from that KRCompiler commit and regenerated
  `tests/fixtures/kdbg/fake.kr32`, `fake.kdbg` and `fake.krc.json` with
  `tests/fixtures/kdbg/regenerate.py`. The v1.1 `krc --dump-symbols
  build/fixtures-gen/fake.kr32 --json` output matches `fake.krc.json` except for
  the script's final newline. `tests/test_kdbg.cpp` checks the v1.1 `minor`,
  pointer width, `variableInfo` scope and parameter/local/static flags as well
  as the carried v1 fields; the KDBG tests pass.
- Windows release artifact: workflow `44877925433` from tag `v0.2.0`
  (`228fd03`) built `krdbg-0.2.0-windows-x64.zip`: **266,124 bytes**, SHA-256
  `B8925CCA276D52BD074D16ED32486636AB3DDC09DBA12938DB5C41FDE76F0E55`.
  Contents: `krdbg_demo.exe`, `README.md`, `LICENSE`, `LICENSES.md`,
  `OFL-Inter.txt`, `OFL-JetBrainsMono.txt`, `third_party/krc-debug/LICENSE`,
  `release.md`, `VERIFY.txt`, `SHA256SUMS`, `docs/release.md`,
  `docs/licenses.md`. `VERIFY.txt` records `License payload: all required
  files present`, `dumpbin /dependents: no SDL2.dll` and `SDL2.dll in package:
  no`.
- Extracted the release asset to `build/release/workflow-win` and ran
  `krdbg_demo.exe --headless --state loaded --screenshot artifact.ppm` from the
  extracted directory: exit 0, frame hash `DE4BCC6064D8B4F7` at 1440x900.
- Linux release artifact: the same workflow/tag, packaged with
  `scripts/package-linux-tarball.sh --arch x64` as
  `krdbg-0.2.0-linux-x64.tar.gz`: **454,656 bytes**, SHA-256
  `FCCCF912705D03EBD117EB0A51F8E9D21545E6E9E595A16C6E8C7BC48CCFCEEC`.
  Contents: `krdbg_demo`, `README.md`, `LICENSE`, `LICENSES.md`,
  `OFL-Inter.txt`, `OFL-JetBrainsMono.txt`, `third_party/krc-debug/LICENSE`,
  `release.md`, `docs/release.md`, `docs/licenses.md`,
  `SYSTEM-REQUIREMENTS.txt`, `VERIFY.txt`, `SHA256SUMS`.
- Extracted the release asset to `build/release/workflow-linux` and ran
  `./krdbg_demo --headless --state loaded --screenshot artifact.ppm`: exit 0,
  frame hash `DE4BCC6064D8B4F7` at 1440x900. `VERIFY.txt` records
  `System SDL2: 2.32 required; not bundled`, `License payload: all required
  files present` and `Bundled SDL2: no`.
- Tests after the version consumer: Windows/Linux release gates passed with
  `krdbg_unit` **106 checks, 0 failures**, plus the `krdbg_version` CTest entry.
  The local KR16 adapter run reports **116/0**. The KR32 adapter build was not
  rerun; its sibling checkout now requires `krc-toolchain`.

- **2026-11-26T16:29:41-08:00** — Parallel jobs follow the processor count. `gate-linux.sh` keeps the x86_64 rows at two jobs because GCC 15 in this WSL image intermittently segfaults while garbage-collecting, and takes every processor on ARM64; `gate-windows.ps1` passes the count to `ctest`.

- **2026-11-26T23:10:15-08:00** — **The two-adapter suite runs on Linux and the kr232 golden is re-recorded.** The kr232 subproject's kernel and fixtures are guest code built by krc and krld, and `KR232_BUILD_KERNEL` was forced off before `add_subdirectory`, so the nested suite had no images to read. The force is now conditional: a caller that asks for the kernel build and names the toolchain gets it, and a compiler-less krdbg build still configures with it off. The Linux gate passes `-DKR232_BUILD_KERNEL=ON` with the `krc`/`krld` it finds on PATH. That left one failure, `kr232_adapter_loaded_state_matches_the_golden`: it hashes the PC, all sixteen registers, the FP registers and the flags of a loaded image, and kr232's `807c691` made R0 and R1 read as their constants (R1 previously read 0), which moves that hash. The machine's reset is otherwise unchanged and the null page is unreadable on every host, so the value is host-independent: `99707B647AAD39BD` becomes `D994DEA43900F620`, recorded after the fix rather than against the old model.
- **2026-11-26T23:38:18-08:00** — **The kr232 fixtures are host-independent.** `regenerate.ps1` and `CheckFixtureDrift.cmake` compiled with absolute source paths, which the image embeds in its debug data, so a fixture recorded on one machine could not be reproduced on another: the ARM64 host failed the drift row that the x64 host called clean. Both now run each compile from the root that owns its source and name the source relative to it, and the five containers are regenerated with those paths. The drift row passes on Windows and the images match byte for byte when built elsewhere.
- **2026-11-26T23:48:58-08:00** — **The adapter expectations follow the regenerated fixtures.** With the fixtures rebuilt from today's compiler, `session.kr232` executes 1171 instructions (the floor was 2000) and the guarded local sits at `-12` rather than `-4` in both the unwind and the variable-location rows: the IR pass that stopped forwarding a computed store changed kr232's code for every target, so the recorded images and the numbers derived from them moved together. The three rows now assert the new values and the two-adapter suite is 28 of 28.
- **2026-11-27T04:44:35-08:00** — The repository points at the family build guide. `AGENTS.local.md` now opens with a Family build guide section naming `docs/kr-build-instructions.md` (or the sibling path in a WSL mirror), so a session that starts a build finds the preset names, gate flags, prefixes and the generated test images before configuring. Documentation only: no build.
- **2026-11-27T07:26:27-08:00** — **Documentation reviewed against the code.** `README.md` now gives the configure-time package prefix and names Developer PowerShell for VS 18; `docs/toolchain.md` records the same configure requirement; `krdbg-newtarget.md` gains kr232's `target_id 5`, the signed frame-offset rule and the link-a-core adapter pattern; `AGENTS.local.md` records the shell and the configure prefix and no longer claims the vendored KDBG copy makes a bare checkout build. Also noted: `scripts/gate-linux.sh:84-85` caps the x86_64 rows at eight jobs, not the two in the 2026-11-26T16:29:41 entry above. Documentation only: no build, no test run.
- **2026-11-27T08:07:44-08:00** — **The approved formal edits are in.** `PLAN.md` now matches the headers and the surface: §4.2 calls `read_section(container, out, error)`, §4.3 carries `variable_instruction_length`, §4.8 takes `bool fit` and records the verified video-window opening rule, §4.9 states the `krc-debug`/`krc-toolchain` configure requirement, §6.1/§6.2/§6.6/§6.8 record the initial tab, implemented keys, video-window behaviour and settings footer, §7.4 records containers-only loading and copied frame offsets, and §12 records the kr216/kr232 status. `implementation.md` §3 pins the vendored pair at `e04b3b2`, and the `kr232_adapter.h` load comment matches the container-only check. Documentation only: no build, no test run.
- **2026-11-27T08:17:10-08:00** — **ARM64 direct-tester path retired; handoff removed.** The family gate on BitWhiz (`../kr232/scripts/check-arm64.ps1`) runs `scripts/gate-linux-arm64.sh` and reports `ARM64 CHECKS`; it never writes `docs/arm64-test-log.md` or commits, so the log and the tester protocol were retired: the log is deleted (its entries remain in git history), `docs/arm64-tester.md` is a pointer to `docs/ci-arm64.md`, and `docs/ci.md`, `docs/ci-arm64.md`, `docs/release.md`, `AGENTS.local.md`, `PLAN.md` and this file's current-state rows name the family gate. `handoff-2026-11-19.md` is deleted; it was superseded and named the old checkout path. Documentation only: no build, no test run.
- **2026-11-27T09:27:01-08:00** — **startrekng builds for kr232 and loads in krdbg.** `scripts/build-startrekng-kr232.ps1` (and the `.sh` twin) built KRCompiler's `examples/startrekng` from `../krcompiler` without modifying that tree: twelve objects with `krc 0.2.0` / `krld 0.2.0` (revision `80960f0`), then `startrekng_script.kr232` (2,602,226 B) and `startrekng.kr232` (2,601,316 B) in `build/startrekng-kr232/`. The kr232 emulator ran the scripted image to completion (`--max-steps 200000000 --transcript`, exit 0, mission-end transcript). A kr232-enabled krdbg configure (`build/kr232-check`, `-DKRDBG_KR232_ADAPTER=ON`) loaded the scripted image headless with `--source-root ../krcompiler`: after 2,000 instructions the source followed to `galaxy.cpp`, VARIABLES held `this/i/x/y/s`, CALL STACK held `Galaxy::reset → Game::ctor_0_value → main → _start`, and disassembly and registers tracked `PC 0x32EA`. At the initial `main` stop the locals were empty because the frame is built by `ENTER` (M7.20). No gate ran.
- **2026-11-27T09:36:48-08:00** — **G7 folded in as M7.** `PLAN.md` §8 gains M7 and §8.2; `implementation.md` §1, §8.2 and this log record it; decisions D1–D6 are settled in `docs/working-debugger-plan.md` §11. Documentation only: no build.

- **2026-11-27T10:05:00-08:00** — **M7 P0 executed and the first P1 slice landed.** Commits: `c14d31d` (kr232 flags, COM status, reset pair), `1d95ef7` (letter shortcuts, clipboard, Linux picker), `7a255bd` (kr232 presets, build-debugger, package-debugger, app smoke), `3aef7cb` (target and source settings, RESET path), `0cec45e` (startup chooser). Verification: `scripts/build-debugger.ps1 -Clean` PASS; CTest 7/7; 117 unit tests 0 failures; headless goldens unchanged; chooser launches; `--kr232 startrekng_script.kr232 --reset` and `--load kr232_min.c --target kr232` exit 0. P1 remains open: kernel+user CLI, stop-at-main setting, limits and stop reasons, breakpoint persistence, source model, devices, A1–A17 scenarios, step/unwind, status/autoscroll, unresolved breakpoints, and the startrekng golden.

- **2026-11-27T10:09:10-08:00** — **Kernel+user and the kr232 page.** `eb608bb` adds `--kr232-kernel`/`--kr232-program`, a pair-preserving RESET, the adapter's reported entry, and a CTest row that loads the pair, runs to the user entry and resets. The documentation commit adds `docs/debugging-kr232.md` and the README pointer. Verification: CTest 8/8, 117 and 20 unit tests at 0 failures, the pair renders `userprint.s` at PC `0x08000008`.
- **2026-11-27T10:13:28-08:00** — **Deferred main stop and stop reasons.** `d3095b0` records main's first line at load and runs it on the first frame when `dbg.stop_at_main` is on (an owned temporary breakpoint), then names the stop reason from `StopResult` in the status bar and applies `dbg.instruction_limit` at run start. Verification: CTest 8/8, 117 unit tests at 0 failures; startrekng stops at `main_script.cpp`/`0x000080DC`; `loaded.kr232` run through surface ticks renders `halted: halted with status 0`.
- **2026-11-27T10:17:19-08:00** — **Step semantics, source follow and unresolved breakpoints.** `63c8d4b` fixes kr232 step-over across ENTER-built frames, publishes a synthetic frame before ENTER, and makes step-out report `no caller frame`; `7421ee9` follows the PC in the source pane and marks unresolved line breakpoints; `5e473bc` makes the panel name short and adds `--break-line` for scripted screenshots. Verification: CTest 8/8, 117 and 21 unit tests at 0 failures; screenshots show `galaxy.cpp` lines 221–250 and `crt0.s:1 (unresolved)`.
- **2026-11-27T10:20:35-08:00** — **Scenario suite, breakpoint persistence and source cache.** `tests/test_kr232_scenarios.cpp` adds five session scenarios (breakpoint/step, frames/locals, registers/memory/disassembly, COM/video, kernel+user) to `krdbg_kr232_tests`; a persistence test covers restart and `replace_target`; `load_source` caches per source id. Verification: 27 kr232 tests, 0 failures; CTest 8/8.
- **2026-11-27T10:22:41-08:00** — **Aggregate fixture; M7.17 blocked on KDBG types.** `tests/fixtures/kr232/aggregate.kr232` (6,858 B, crt0-only) carries `struct Point points[2]` and `int total`. `krc --dump-symbols --json` reports zero type records for every kr232 fixture, and krdbg's globals list is empty for the aggregate, so M7.17 is BLOCKED on KRCompiler emitting C/M type records and sized data symbols; §10 records the prerequisite. The documentation review, the M7 plan and the startrekng scripts were committed in the same pass. Tests: 27 kr232, 117 unit.
- **2026-11-27T10:27:58-08:00** — **startrekng scenario and golden; headless surface rows.** `819d0ae` adds `--no-stop-at-main` (a run makes the header's instruction rate time-dependent, so the loaded frame is the reproducible one), `kr232_scenario_startrekng`, the startrekng golden row and headless run/RESET/breakpoint rows. Verification: CTest 12/12 including `krdbg_kr232_startrekng_golden` (`EAB8F6EEC580D84F`); 28 kr232 tests, 0 failures. M7.25 is checked; M7.19 remains partial because A6 needs the KDBG type records tracked in §10.
- **2026-11-27T10:40:00-08:00** — **KR232 KDBG types and globals.** KRCompiler `ff72fce` emits `.debug_type` T/C/M/A/R records and typed `.debug_var` names from the kr232 backend; the assembler forwards them, emits F only for text functions and G for data symbols with type/size. `a9e22a0` deduplicates merged members. The six fixtures were regenerated (`46ada06`), `members()` now stores array-element bytes, and `kr232_scenario_globals_and_members` passes. Verification: `krc_tests` 313/313; krdbg CTest 12/12, 117 and 29 unit tests, 0 failures; a rendered `aggregate.kr232` shows `GLOBALS (2)` with `points = [2]` and expands to `x`/`y`.
- **2026-11-27T10:47:00-08:00** — **Status text and the last M7 task.** `cd303e4` adds `DebuggerSurface::status_text()` (read-only, documented in PLAN.md), a `--print-status` headless flag and the `krdbg_kr232_status_row` CTest row, plus `surface_status_text_names_the_stop`. Verification: CTest 13/13, `krdbg_tests` 118/0, `krdbg_kr232_tests` 29/0. M7.19 is checked; every M7 task M7.1–M7.25 is now checked. The G7 gate run itself (A1–A20 on Windows and Linux with the D1 artifact) is next.
- **2026-11-27T10:51:06-08:00** — **P2 starts: settings persistence, kr232 state goldens.** `96d84a3` makes the demo host save the merged settings to `%APPDATA%\krdbg\settings.json` / `$XDG_CONFIG_HOME/krdbg/settings.json` and load them at start; `--set ID=VALUE` applies one typed value before loading. `krdbg_settings_persist` proves the write and reload. The `kr232-breakpoint` (`83932902B6DE5E18`) and `kr232-settings` (`C36315131719FBAE`) goldens are CTest rows; the parity matrix rows that M7 closed are marked yes. CTest 16/16. M8.2 is checked; M8.1 and M8.3–M8.8 remain.
- **2026-11-27T11:01:12-08:00** — **G8 passed; P2 complete.** `a11666b` adds the toolbar BUILD/OVER/IN/OUT/BP controls, hover tooltips, the interaction tests and refreshed every golden (Windows and WSL agree). `e389254` completes the tooltip coverage and the Linux startrekng hash. CTest **17/17** on both platforms; `GATE WINDOWS: PASS`, `GATE LINUX X64: PASS`; kr32 adapter **129/129** on Windows and Linux; kr16 adapter **129/129** on Windows. The four kr232 state goldens are recorded. M8.1–M8.8 and G8.1–G8.5 are checked; P3 (G9–G10) remains.
- **2026-11-27T16:40:00-08:00** — **Debug symbols phase 1 and the krdbg consumer.** KRCompiler `923bca2` emits truthful kr232 source lines (definition line before the prologue, per-file/per-line directives, `.debug_line 0`), filters V to named source variables, adds W/K, protects recorded slots from dead-store passes and never promotes recorded allocas. krdbg `e71fabf` adds function display-name/symbol identity from K, KDBG Location ranges with PC-aware register/home/optimized-out selection, register display, duplicate-row collapse and tests. Verification: krc_tests 318/318 (4230 assertions); krdbg_tests 126/0; krdbg_kr232_tests 29/0; CTest 17/17 with the standard startrekng image. The fixed-compiler startrekng image (hash `54AF0EB34AADA0B9`) is kept at `build/startrekng-kr232-fixed` for manual line-stepping tests; the committed golden still follows the installed family prefix. S1.2/S1.3 are checked; S1.4–S1.7 and GS.1–GS.5 remain.

- **2026-11-27T16:52:23-08:00** — **Debug symbols phase 2.** KRCompiler `fcbf8f7` emits `.debug_function` for every lowered function, assembler-emitted F records with per-object hashed range/scope labels, G records for internal-linkage globals, shared F/V/W/G dedupe, and the documented inline-epilogue range rule. Rebuilt startrekng: 373 functions with 0 missing F, 0 inverted/overlapping ranges, static functions named and their line records retained, 67 G symbols including internal globals; two-TU static helper/counter have distinct ranges and addresses. Verification: krc_tests 321/321 (4358 assertions); krdbg_kr232_tests 58/58 and krdbg_tests 126/126 with the concurrent fixture work; the new startrekng image renders `811261FE3A1C2871`. S1.4 is checked; S1.5–S1.7 and GS.1–GS.5 remain.

- **2026-11-27T17:05:00-08:00** — **Debug symbols complete for kr232.** The kr232 producer (`923bca2`, `fcbf8f7`) and krdbg consumer (`e71fabf`, `883e328`) are committed with the fixture suite (`49b76e2`, `962968d`) and both startrekng hashes (`a10ca13`). Verification: Windows CTest **18/18**, WSL CTest **18/18**, `krdbg_tests` 126/0, `krdbg_kr232_tests` 58/0, fixture drift **11/11**, `krc_tests` 321/321 (4358 assertions), `GATE WINDOWS: PASS`, `GATE LINUX X64: PASS`; the new startrekng images render `811261FE3A1C2871` (Windows) and `507B8E948545F669` (WSL). The rendered startrekng session shows `weapons.hpp` line 13, `Game::Game`/`main`/`_start` frames, `this`, and 64 globals including internal-linkage symbols. S1.1–S1.8 and GS.1–GS.5 are checked; kr216/future rollout is follow-up using the guide.

- **2026-11-27T17:45:00-08:00** — **Function-entry debug-location fix.** Manual stepping showed a constructor's member initializers attributed to a previous inline destructor's header line (`Game::Game` prologue mapped to `weapons.hpp:13`), so source stepping jumped to unrelated files. KRCompiler `c02c123` resets the IR builder's debug location to the function definition before entry code; regenerated fixture images `a39a232`. `krc_tests` 321/321 (4370 assertions), `krdbg_kr232_tests` 58/0 and CTest 18/18 still pass; the startrekng image now maps the whole `Game::Game` entry to `game.cpp:10` before advancing to 11/12/13. The guide's failure section records the pitfall (6.4).

- **2026-11-27T18:20:00-08:00** — **Source/disassembly usability.** The source file dropdown widens to the longest path inside the window and keeps the right side of an overlong path; the disassembly pane decodes a 512-byte window (centered for fixed-width targets, from the function start for variable-width targets), has a scrollbar with wheel/drag, and while following keeps the PC between 20% and 80% of the viewport; hover sets the keyboard target, and Up/Down/Page Up/Page Down scroll the source and disassembly panes (one row / 80% of the viewport). Manual scroll stops following until the next step. Tests: 129/0 unit, CTest 18/18, goldens re-recorded for the changed disassembly layout.

- **2026-11-27T18:30:00-08:00** — **Path separators and inspector placement.** Source paths are normalized to the host's preferred separator for display and file opening (producers can mix drive prefixes and forward-slash include paths). The variable inspector opens just to the right of the Variables panel and grows upward from the panel's bottom edge, sized to its member list within the available space, instead of covering the variables list. kr232 goldens re-recorded for the disassembly layout change; CTest 18/18, unit tests 129/0.

- **2026-11-27T20:10:00-08:00** — **kr216 adapter and symbol parity landed.** krdbg `099e56f`: console IComPort, frame-zero unwind independent of debug records, reset that rebuilds the machine, R0/R1/R11/fault-window fixes, hex disassembly, committed fixtures and 14 adapter/scenario tests (ctest 22/22, fixture drift matches); docs/debugging-kr216.md. KRCompiler `e2dd57c`: per-object labels for internal functions/globals, shadowed locals, kr216 no-recorded-promotion at -O2; krc_tests 328/328 (5368 assertions), ctest 1012/1012, two-TU statics distinct and 0 out-of-range L on a real image. Follow-ups recorded as task-20 and S2.3–S2.6: the kr216 assembler still emits no bridge for hand-written `.s`, and same-named static variable identity needs the symbol shape. The combined rebuild is pending the per-VM settings work because the settings tree was mid-edit during the kr216 verification.

- **2026-11-29T22:16:00-08:00** — **KDBG v1.2 indirect variable locations consumed; kr232 fixtures regenerated.** The vendored `krc-debug` pair is refreshed to KRCompiler's v1.2 pair (tag 19 `VariableIndirect`, minor 2, ADR 0067) and is byte-identical to the compiler's working-tree files. `src/kdbg/kdbg.cpp` translates the records to `LocationKind::IndirectFrameOffset`: `DebugInfo::variables` carries both direct and indirect rows, the `W` record joins by function/name, and the signed frame displacement is preserved. `read_variable_storage` reads a target-width, target-endian pointer at `frame_base + offset`, treats zero as unavailable (address zero is never read) and reads the object at the dereferenced address; `DebugSession` renders an unwritten slot as `?`/unavailable instead of `{...}`, and member expansion uses the record's element type. The KR16 and kr216 adapters negate the indirect offset with the same bridge convention they already apply to direct offsets. Tests: `test_kr232_symbols.cpp` is unchanged and its three indirect-parameter cases pass (`kr232_symbols_cpp_aggregate_parameter`, `kr232_symbols_cpp_no_compiler_temporaries`, `kr232_symbols_pair_frame1_locals`); `test_variables.cpp` adds dereference, zero-pointer and object-size cases; `test_session.cpp` adds the readable and zero-slot session cases; `test_kdbg.cpp` adds the v1.2 translation, a v1.1 payload with no `I` record, and a v1 payload (minor 0). Fixtures regenerated with `tests/fixtures/kr232/regenerate.ps1` (aggregate, symbols_cpp and symbols_pair changed); `krdbg_kr232_fixtures_match_source` passes 1/1. Goldens: `kr232-variables.hash` re-recorded `FB6236A70DE08143` and `kr232-variables-linux.hash` `9815332B74B521DD`; `kr232-breakpoint-linux.hash` is unchanged at `820ADD226672F56E`, and `kr232-breakpoint.hash` was already stale from the earlier fixture regen (committed `C8268F2A912DACD6`, current `A35915BEE7A8E6A0`) and is re-recorded here. Verification: Windows `GATE WINDOWS: PASS` (Debug and Release CTest 5/5 each; `krdbg_tests` 172/0, `krdbg_kr232_tests` 61/0, `krdbg_kr216_tests` 16/0 in the two-adapter build; empty `423637A6E2C8795B`, loaded `C323AA8BBC71F45D`); WSL `GATE LINUX X64: PASS` (Debug and Release CTest 5/5 each; two-adapter ctest 54/54; the same two hashes). The stale transient `build/startrekng-kr232` image (built 2026-11-28 with an earlier compiler) does not match its recorded hash; it is a build artifact, not a committed fixture, and is not part of this change.

### 2026-12-02 UI batch evidence

- **Settings presentation and font size (G-213/G-214).** `ui.font_scale` then defaulted to 115% (it is 100% since the 2026-12-04 scale split, below) and the surface reads every `ui.*` preference at startup and after APPLY; rows, the status bar, the settings dialog and its footer are metric-driven. Evidence: `settings_presentation_preferences_are_shared` covers the new descriptor, `canvas_font_scale_changes_the_metrics` covers the canvas reload, and all 23 krdbg rows plus the six gate configurations pass with regenerated goldens.
- **Gutter context menus.** A right-click on a source line or disassembly row opens the same dynamic menu in the source, disassembly and breakpoints panels: toggle existence, enable/disable, and run to the line/address. Evidence: `surface_context_menu_opens_and_closes`, `surface_context_menu_can_disable_a_breakpoint`, `surface_breakpoints_panel_toggles_and_opens_menu`, plus the context-menu golden. The handlers return breakpoint views by value; the old reference into a temporary `session->breakpoints()` vector was undefined behaviour.
- **State panel.** The kr32 adapter exposes tile T0 as its real 4x4 `f32` matrix (16 floats), and FLAGS render as one horizontal strip of independently clickable cells. Evidence: `kr32_adapter_exposes_the_tile_as_a_4x4_matrix`, the regenerated key-lab goldens, and all six gates.
- **Variables to memory.** A left click on a pointer/struct/class variable resolves its storage or pointee address and points the memory panel there; an address-like register click does the same. `session_char_pointer_shows_the_ascii_string` covers the 8-bit pointer string display (`i8`/`u8`/`char` share the width; KDBG carries no char-vs-signed-char distinctness). Evidence: `surface_variable_click_targets_the_memory_panel`, the session test, and all six gates.
- **Timer interrupts and the debugger.** With `timer_init()` enabled, the kernel reaches `shell_run()` in 872,129 reset steps; the apparent boot halt was the debugger stopping on the first hardware IRQ delivery at `trap_timer` (vector 16). The kr32 adapter now treats delivered hardware interrupts (vectors 16..31) as `Retired` for the debugger, while software `INT` vectors (32..255) still stop. Evidence: `kr32_adapter_timer_interrupts_do_not_stop_the_debugger` runs 500,000 OS instructions to a `Budget` stop, `kr32 dbg os` no longer pauses at `trap_timer`, and G-217 is marked fixed.
- **Memory panel.** The `^`/`v`/PTR controls and the PTR-follow mode are retired; an editable hex start address sits to the right of MEMORY, and byte hit-testing uses the rendered glyph metrics (`memory_byte_prefix_width`/`memory_byte_cell_width`) instead of the old fixed 18 px. Evidence: `surface_memory_address_editing_commits_a_new_base`, `surface_memory_scrolls_by_wheel_track_and_drag`, `surface_video_pixel_jumps_to_memory`, and the regenerated memory-panel goldens.
- **Source band.** Stepping keeps the current line between the top 20% and bottom 80% of the source pane and recentres it near 50% when it leaves, rather than only scrolling when the line is off-screen. Evidence: the source-panel goldens and the compiled `run 100000`-to-line-32 capture.
- **KR32 disassembly lengths.** The kr32 adapter now advertises `variable_instruction_length` with a 4-byte alignment, so the disassembly list advances by the decoded 4/8-byte instruction length instead of stepping every 4 bytes. Before the fix, the extension word of `MOV Rn,#imm`/`JCC`/`JMP` was listed as its own instruction (`MOV R0,R0`/`MOV R0,R1`), which made correct generated code look like emission errors. Evidence: `kr32_adapter_reports_extended_instruction_lengths` (decodes an injected `MOV R1,#0x00000400` at length 8), the layout assertion, and the regenerated kr32 screenshot goldens on both hosts.
- **DISPLAY pop-out size.** The pop-out was created at a fixed 640x480 even though the text grid is `cols × cell width` by `rows × cell height`; at any font scale above the default the presenter fitted the larger grid back down, so the Font scale setting had no visible effect on the terminal. It now opens at the natural grid size and stays aspect-locked. Verified at the then-shared 115% scale: 720×570 on the balanced-tree session (720 = 80 × 9, 570 = 30 × 19), with the terminal text at the 19 px cell height; resizing the window scales it further. The 2026-12-04 split below gives the DISPLAY its own scale, so the same natural-size rule now follows `ui.display_font_scale`.
- **Pop-out client size.** `IVideoWindow::create` names a client area; the Win32 implementation passed that number straight to `CreateWindowExW`, which interprets it as the outer size, so the client was a border smaller and the natural display grid was fitted down. Win32 now calls `AdjustWindowRectEx` and creates the frame around the requested client. Verified at 150% font scale: the display pop-out is 978x827 outer / 960x780 client, with the full 80x30 grid and 12x26 px cells. Resizing is aspect-locked and snaps to whole-frame multiples (960x780, 1920x1560, ...), so GDI never performs a fractional scale and glyph edges stay on pixel boundaries; `pop_out_resize_snaps_to_whole_frames` covers the snap.
- **kr232 source-load full runtime.** A kr232 source that uses malloc/printf/stdio now builds through the debugger chain: the chain still links the small startup/package set first, and on a kr232 link failure it retries with the staged `debug-runtime/libc_full.c` + `fileio_full.s` (and `eh.s`), compiling the program and the large runtime with `--far-calls`. The sources are installed in `sysroot/kr232/lib/debug-runtime` by `krc/CMakeLists.txt`, so an installed prefix carries the fallback. Evidence: `host_build_chain_falls_back_to_the_full_kr232_runtime` (fixture `host_build_malloc.c`) builds and loads; `kr232 dbg --load vm/kr232/examples/balanced-tree.cpp` loads to main and the built image runs to `halted status 0` in 238,575 steps.
- **KR232 variable-byte strip.** The byte strip used `max(4, instruction.length)`, so a kr232 2- or 3-byte instruction printed the following instruction's bytes and the next row appeared to start mid-word. It now prints exactly the decoded length, pads the column to the listing's widest width, and keeps the 32-bit grouping only for instructions longer than four bytes. The 0x80F row is a genuine six-byte `sub r6, #0x94` (`F9 B6 94 00 00 00`, next row 0x815), not four bytes plus another instruction; the independent `kr232 dis` output agrees. CLI goldens kr232-breakpoint/variables were re-recorded on both hosts; the 23 krdbg rows pass.
- **Disassembly byte strip.** The byte renderer clipped every row to a fixed 82 px, so a four-byte instruction lost its last byte and an eight-byte extended instruction showed only three; it now reserves columns for the widest instruction in the listing, prints all bytes, and groups an extended instruction as two 32-bit words (`781E0000 78563412`) so the mnemonic still fits a narrow pane. Evidence: `build/ui-byte-test` rendered an `MOV R0,#0x12345678` row with all eight bytes, and the kr32/kr232 screenshot goldens were re-recorded on both hosts.

### 2026-12-04 Independent debugger and DISPLAY font scales

- **Two scales, one Canvas.** `ui.font_scale` is the debugger's own text
  (toolbar, panel rows, status bar, settings dialog, source/disassembly code) and
  stays live; it now defaults to **100%** (was 115%). A new shared
  `ui.display_font_scale` defaults to **130%** and is the guest DISPLAY
  terminal's scale. Both rows are in the Presentation group, accept 50-200% in
  5% steps, and need no restart. `Canvas` gained an explicit
  `FontScope{Ui, Display}`: `text`, `text_width` and `text_height` take a scope
  (default `Ui`), and each scope has its own cached face set, so changing one
  scale never reloads or measures through the other. No display-scale state
  leaks into debugger rendering.
- **What the display scale drives.** `display_cell_width()`/`height()`, the
  offscreen display canvas glyphs, the natural pop-out client size, the panel
  image mapping and the display cell hit-test all use `FontScope::Display`. A
  live APPLY that changes the display scale marks the offscreen canvas stale
  (the cell snapshot is unchanged, the cell metrics are not) and forces a
  rebuild/full repaint plus a pop-out re-present.
- **Defaults, migration and validation.** The 115→100 move changes only the
  code default: settings documents are sparse, and an explicitly stored
  `ui.font_scale` (115 or any other accepted value) keeps its value, while the
  new display scale is synthesised from its own 130% default. Both descriptors
  validate the same 50-200% range the Canvas clamps to, so a stored or edited
  value cannot reach the rasterizer out of range. Tests:
  `settings_presentation_preferences_are_shared` (defaults 100/130, independent
  apply, both ranges),
  `settings_old_stored_font_scale_keeps_its_value` (old explicit 115 survives
  the new default; a stored 100 is still a user value),
  `surface_presentation_font_scales_default_to_100_and_130`,
  `surface_display_font_scale_applies_live_without_moving_the_ui`,
  `surface_ui_font_scale_changes_layout_but_not_the_display_metrics`
  (display-scale change leaves the UI pixel-identical on the COM tab, UI-scale
  change leaves display metrics untouched),
  `surface_display_click_hit_test_uses_the_display_metrics`,
  `canvas_font_scale_changes_the_metrics`,
  `canvas_font_scopes_measure_and_draw_independently`, and the CTest
  `krdbg_settings_persist` section for `--set ui.font_scale=115` /
  `ui.display_font_scale=150` and the out-of-range refusal. The pop-out window
  size is asserted end-to-end through the test presenter's recorded `create()`
  size (`surface_display_popout_opens_at_the_display_scale_size`).
- **Measured metrics.** At the new defaults (UI 100 / display 130) a MonoSmall
  display cell is **10x22 px**, so an 80x30 terminal opens at **800x660**; the
  old shared 115% gave 9x19 / 720x570, and display 100% gives 7x17 / 560x510.
  UI 100 MonoSmall/Mono line heights are **17/19 px** (115% was 19/22).
- **Verification.** Windows Debug from `build/team-font-scale`: `krdbg_tests`
  **338/0** (six new rows), `krdbg_video_input_tests` **3/0** (new pop-out size
  row), and the focused CTest run
  `ctest -C Debug -R krdbg -E fixtures_match_source` **30/30**. WSL Debug from
  the `~/mirrors/kr` ext4 mirror (node scripts/kr-mirror.sh + linux-gcc-debug):
  `krdbg_unit`, `krdbg_video_input`, `krdbg_settings_persist` and the three
  kr232 demo-golden rows **6/6**, with the Linux `.hash` files generated by
  `KRDBG_UPDATE_GOLDENS=1` and copied back.
- **Goldens (deliberate re-record, 30 test-driven render hashes + 3 CMake demo
  hashes).** The UI default move changes every rendered frame, and the DISPLAY
  rows also move to the 130% display scale. Key values:
  `display.hash` = `74056E5E0467FEFD` (`display-linux.hash` the same) — the
  DISPLAY rendering golden; `settings.hash` = `857A987D82426EA4` and
  `tool-settings.hash` = `0480B7DCF6CAED1E` on both hosts;
  `kr232-settings.hash` = `5D6316EA22C2AF79` on both; `kr232-breakpoint.hash`
  Windows `DE8B0B2A7176ED96` / Linux `96296C7723E7994B`;
  `kr232-variables.hash` Windows `EE255F2F5757798B` / Linux
  `5B02456C48177E1A`; `empty`/`loaded`/`running`/`variables`/`kr32-loaded` are
  Windows=Linux (`B2732F5EE4A13973`, `15F02CDB39F14841`, `EEC68C0901C496DA`,
  `7F171D5FE6AE6B1E`, `875552CE2BF46843`). Windows and Linux agree everywhere a
  recorded source path does not make them differ (wizard-project,
  kr232-breakpoint, kr232-variables). The legacy fixed-hash
  `krdbg_kr232_startrekng_golden` row and its Windows/Linux constants are
  retired (2026-12-29); no compiler-built startrekng golden is required.
- **Limits.** The standalone VM presenters (`<vm> --display`) have no
  font-scale control; these are debugger presentation preferences. The
  `<vm> dbg` in-process path is covered because it runs this same surface.

### 2026-12-04 Canonical bin refresh automation

- **The collections have a safe final refresh and a stamp.** `scripts/refresh-canonical-bins.ps1` and its Linux twin `.sh` configure and build the requested Debug/Release preset in `build/refresh-canonical/<preset>` with `KR_BIN_COLLECT=OFF` (so `kr_bin` never writes the collection while a binary may be running), build only the five executables plus `krc_stage_sysroot` and the staged runtimes, stage the whole set beside `<repo>/bin` or `<repo>/bin/debug`, and replace it with a backup/rollback. Each collection now carries `.revision`: the git revision (from the built `krc --version` stamp, compared with HEAD), configuration, compiler version, platform, the SHA-256 of each executable and the hash/count of the sorted sysroot manifest. `-Check` recomputes all of it and fails when the stamp names a revision other than HEAD unless `-AllowStaleRevision` is passed.
- **Lock handling.** Windows: a `FileShare.None` open plus a `Win32_Process` image-path match. Linux: `/proc/<pid>/exe` plus an `ETXTBSY` write attempt. A locked collection without `-StopRunning` fails after naming the owning process and PID, and before anything is replaced (checked once before the build and again before the swap). With `-StopRunning`, only processes whose image is one of the five collection executables are stopped, with a release timeout; any other holder is reported and never stopped. See `scripts/README.md` for the workflow.
- **Verification.** Focused fake-build/locked-file tests: `pwsh -NoProfile -File scripts/tests/test-refresh-canonical-bins.ps1` **PASS (8 scenarios)** on Windows, and `sh scripts/tests/test-refresh-canonical-bins.sh` **PASS (8 scenarios)** in WSL Ubuntu 26.04 (scratch tree under `/tmp`, `--in-place`). The scenarios cover a fresh refresh, a tampered executable, a stale revision with/without `-AllowStaleRevision`, a running collection executable (fails with its PID and leaves the previous set byte-identical), `-StopRunning` (stops that process, refreshes), and a missing stamp.
- **Real run at HEAD `f042e9a`.** `pwsh -NoProfile -File scripts/refresh-canonical-bins.ps1 -Configuration Debug,Release` refreshed `bin` and `bin/debug` to `f042e9a1f95eed6cac09066df5dec44f7d3ec99b`, 74 sysroot files each; a `-SkipBuild` refresh from those same build directories with the final script, and `pwsh -NoProfile -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release`, are also green. The refreshed tools report it: `bin/krc.exe` → `krc 0.2.0 / build Release, revision f042e9a`, `bin/debug/krc.exe` → `build Debug, revision f042e9a`, and `bin/kr32.exe --version` / `bin/debug/kr232.exe --version` print the surface-2 lines. `-Check` now identifies the collections as HEAD's; the previous `bin` was `ec51f79` and `bin/debug` `cfc5fff`.
- **Scope and limits.** No VM, debugger-surface, `krcm` or CMake behaviour changed; `kr_bin` and `cmake/CopyConfigBinaries.cmake` are untouched. The Linux script and its test are exercised in WSL, but a real Linux refresh (from the ext4 mirror) was not run; its build path is the same preset/target sequence the gate already uses. The swap is transactional against failure (the previous set is restored) but not atomic against a reader during the brief rename window; the lock check keeps collection processes out of it. A lock held by a non-collection process is reported as unidentified rather than stopped.

### 2026-12-04T23:41:38-08:00 Settings error popup and editor usability

- **Settings Apply & Reload failures use the complete error popup.** A failed
  host rebuild now keeps the Settings dialog and its changed, still-editable
  snapshot on screen and opens the existing read-only, word-wrapped BUILD ERROR
  popup with the complete compiler/linker text (COPY puts the whole string on
  the clipboard; a host without a clipboard says so and keeps the text).
  Escape/CLOSE closes only the popup and returns to the dialog. A rejected
  APPLY validation lists every `field: message` from
  `SettingsApplyResult::errors` in the same card under a `SETTINGS ERROR`
  heading, instead of the previous one-line `settings_error`. The error popup
  now owns keyboard and mouse input ahead of the settings dialog (it is drawn
  above it), so an Escape or a click cannot dismiss the dialog behind it. The
  popup heading is context-aware (`build_error_heading()`), the copy notice is
  no longer build-specific, and the toolbar ERROR entry still reopens the
  retained text. Tests:
  `surface_settings_apply_reload_failure_opens_the_complete_error_popup`,
  `surface_settings_validation_failure_opens_the_complete_error_popup`,
  `surface_settings_project_apply_reload_failure_opens_the_popup`
  (single-source, validation, and project-session reload).
- **Every project-editor exit asks about unsaved changes.** DEBUG, CANCEL,
  Escape, the window's close button and (should it ever become reachable) a
  project switch all route through the same dirty-close SAVE / DISCARD / CANCEL
  card. A window close is now consumed while the card is up; DISCARD or a
  successful SAVE closes the editor and answers the window close in the same
  event (`quit_requested`), CANCEL clears the pending close, and a clean editor
  closes and lets the window quit. The startup chooser, OPEN PROJECT and NEW
  PROJECT are not reachable while the editor is modal, so no project-switch
  path exists to prompt (recorded as an audited, intentionally-left gap rather
  than new UI).
- **Build history and target survive the editor session.** A retained
  per-project record (keyed by root + project file) keeps the last build's
  per-target result rows, status, `build_error`, last-good-image map and the
  complete log, plus the selected target. Reopening the editor restores them
  (the log overlay starts closed, the Build tab's LOG button opens the complete
  text), so a failed build stays inspectable after leaving the Build tab and
  after DEBUG/CANCEL/close; opening a different project starts clean. With no
  image loaded the last selection is restored; the machine on screen
  (`active_target()`, including a Build All fallback load) always wins, so the
  reopened editor after DEBUG names the loaded target. Tests:
  `surface_project_editor_window_close_prompts_for_a_dirty_draft`,
  `surface_project_editor_window_close_can_save_and_quit`,
  `surface_project_editor_window_close_exits_a_clean_editor`,
  `surface_project_editor_retains_the_last_build_error_across_reopen`,
  `surface_project_editor_preserves_the_selected_target_across_reopen`,
  `surface_project_editor_reopen_after_debug_reflects_the_loaded_target`.
- **Files.** `debugger/include/krdbg/surface.h`,
  `debugger/src/ui/surface.cpp`, `debugger/tests/test_surface.cpp`,
  `debugger/tests/test_scene.h` (a `close_window()` helper), and
  `debugger/tests/test_golden.cpp`. Docs: `docs/toolchain.md`,
  `docs/settings.md`, `docs/projects.md`, `PLAN.md` (apply semantics, golden
  list, editor/settings tests).
- **Goldens.** New `settings-error.hash` (Apply & Reload failure popup over the
  dialog) and `project-editor-retained.hash` (reopened editor Build tab showing
  a failed build's rows and LOG button); Windows and Linux record the same
  values (`7C5DF59584E2E717` and `E2CF7FE3B4F94D91`) with `-linux` variants
  present. All committed UI hashes are unchanged.
- **Tooling gap found and partially fixed.** `write_golden()` in
  `debugger/tests/test_golden.cpp` wrote the hash in text mode, so a documented
  `KRDBG_UPDATE_GOLDENS=1` run on Windows left CRLF `*.hash` files: `git status`
  then showed line-ending-only modifications and a copied file would not compare
  byte-for-byte in the Linux mirror. It now opens the file in binary mode and
  writes `<hash>\n`. The shared
  `debugger/tests/test_framework.h::write_golden()` used by the settings-host and
  kr32-adapter hash rows still opens in text mode; that header is outside this
  task's write scope, so it is reported as a remaining tooling gap.
- **Verification.** Windows MSVC Debug and Linux GCC Debug: focused
  `surface_settings`/`surface_project_editor`/`golden` filters pass, and the
  canonical `ctest -R krdbg_unit` row passes 378/378 on both hosts (run from the
  test's `debugger/` working directory via ctest). Windows build dir
  `build/team-editor-usability`; Linux via the ext4 mirror. No commit or push.

## 10. Blocked or external prerequisites

These are not krdbg implementation tasks. A gate that depends on one stays open.

| Prerequisite | Needed by | Owner | Status |
|---|---|---|---|
| Git remote URL | M0.0 / G0 | User | `[x]` `https://github.com/kevinwross/krdbg.git`; origin configured, initial commit `6106cfe` pushed |
| ARM64 gate on `BitWhiz` (Raspberry Pi on the local network) | G0 / G6 | kevinwross | `[x]` BitWhiz is driven by `../kr232/scripts/check-arm64.ps1`, which invokes `scripts/gate-linux-arm64.sh` and reports `ARM64 CHECKS`. There is no in-repository test log. There is no GitHub Actions runner and none is planned. |
| `krc::debug` export/install | M1 / G1 | KRCompiler | `[x]` KRCompiler at `e04b3b2` exports `krc::debug` (`include/krc/debug/kdbg.h`, `krc-debug.lib`, `krc-debug-config.cmake`); krdbg vendors the exact pair and still requires the installed package to configure (`PLAN.md` §4.9). |
| KDBG v1.1 records (locations, base, arrays, scopes, 64-bit, target id) | G3 / G4 parity | KRCompiler | `[ ]` |
| KDBG type records and sized data symbols for kr232 | M7.17 / A6 aggregate and global expansion | KRCompiler | `[x]` resolved in KRCompiler `ff72fce`/`a9e22a0`; `krc` emits T/C/M/A/R and G records, and the six fixtures were regenerated |
| `.kdbg` in the KR16 `.kr16` writer or sidecar | M4 / G4 | KRCompiler | `[x]` `write_kr16_image` carries `.kdbg` as an unallocated debug section; older images use the legacy parser. |
| `krc`/`krld` usable from the host | M5 / G5 | KRCompiler | `[x]` The installed `402cfaf` package provides `bin/krc`, `bin/krld` and the target sysroots; the 0.2.0 build and the host-build tests use it. |

If a prerequisite is unavailable, use the documented fallback (vendored KDBG,
legacy KR16 debug info, fake target) and mark the gate check `BLOCKED`; never
claim the prerequisite is met.

---

## 11. Review checklist for this file

- [x] The user approves `implementation.md`.
- [x] The user approves repository initialization and supplies a remote.
- [x] The user approves the platform gate policy and golden policy.
- [x] The user approves M7 and its G7 gate, folded in 2026-11-27.
- [x] The user confirms the ARM64 tester path and its owner.
- [x] The milestone order and estimates are acceptable.
- [x] The first task to execute is M0.0.1.

Approval is recorded at 2026-11-20T03:04:50-08:00. M0–M6 are complete and
released as 0.2.0; post-0.2.0 adapter work is recorded in §8.1, and M7 (working
kr232 debugger) was approved on 2026-11-27 and is open in §8.2. The ARM64 verifier
is the gate on `BitWhiz`, a Raspberry Pi on the local network owned by
kevinwross, driven by `../kr232/scripts/check-arm64.ps1`; `docs/ci-arm64.md`
describes the path and there is no in-repository test log.
There is no GitHub Actions runner.
- **2026-12-03T18:42:00-08:00** — **kr232 STATE pane FP/EFP labels.** R13 now renders as `FP` with the frame-pointer role and R12 as `EFP` with the other role, matching kr216 and the unwind contract. Added adapter assertions for both registers and re-recorded the four Windows/Linux breakpoint/variables frame hashes; settings and loaded hashes are unchanged. Focused adapter and golden rows pass on both hosts.
- **2026-12-03T22:24:00-08:00** — **kr216 debugger labels and source mapping.** kr216 fixtures now record checkout-root-relative paths and regenerate from the in-tree compiler/runtime; the demo source pane resolves fixture sources. Added an optimized `session_o1.kr216` fixture, direct/LEA frame-label assertions, stripped/ambiguous-slot refusals and a source-resolves regression test. Focused kr216 debugger rows pass.
- **2026-12-03T22:55:00-08:00** — **kr216 SSA coalescing, kr232 oracle and tooling.** kr216 coalesces 23 representative/56 breadth store-only SSA allocas; kr232 dead-store/frame oracle is per-function and stats now uses the emitted layout. Fixture sources for kr32/kr232 are root-relative, goldens read at test time, and code-size measurement has a checked baseline. Focused and full Windows/Linux Debug rows green at 1222.
- **2026-12-03T23:40:00-08:00** — **Debugger VM memory-usage view.** The State panel gains a compact MEMORY group and the Memory pane a MAP/HEX view; `--dump memory` prints the same summary. A shared `MemorySpan`/`StackUsage` model has safe fallback derivation from TargetLayout and SP, while each adapter reports image code/rodata/data/BSS spans, stack bounds and current stack use, MMIO, and kr32OS heap windows. Unknown used/peak values remain explicit. Added model/UI/adapter tests, three memory-dump rows, refreshed both-platform goldens and documented the markers/limits. Full Windows and Linux Debug suites pass at 1226/1226.
- **2026-12-04T00:50:00-08:00** — **Settings target and build-option cleanup.** One `cc.target` selector now covers kr32/kr216/kr232, the loaded image is authoritative, retired `vm.target` is migrated and stale `kr16` values are rejected with diagnostics. Define/include paths and supported linker/assembler options reach the actual krc/krld commands; unsupported warning/debug-info/strip/syntax settings are removed. The dialog hides empty groups, explains D/U/P and the restart marker, locks the loaded target, and marks read-only capabilities. Schema, migration, persistence, command-line and dialog tests pass; both-platform settings goldens refreshed.
- **2026-12-04T05:58:00-08:00** — **LOAD picker filters.** The native file dialog now defaults to the active model's image type (kr32/kr216/kr232), then offers C/C++/assembly sources (`.c`, `.cc`, `.cpp`, `.cxx`, `.s`), all machine images, and all files. Windows builds the ordered Win32 filter list from the active target; Linux uses the same order through zenity with a kdialog fallback. Source and image loading paths are unchanged.
- **2026-12-04T07:40:00-08:00** — **Project manager Phase 1.** Added the folder-rooted `project.krproj` model/parser/writer with one-project-per-root discovery, relative/external path rules, per-target profiles and versioned diagnostics. Added the project build engine for native multi-unit compile/link with automatic kr32/kr216/kr232 runtime selection, isolated `.krdbg/build/<target>/<config>/` artifacts, external argv build commands behind explicit trust, and `--project`/`--build`/`--trust-external-build`. Added the `stng` project manifest using its external `build.cmake`; the pilot builds, loads, resolves all 11 units and stops at breakpoints in two files. Five project CLI rows added; full Windows/Linux Debug gates 1240/1240.
- **2026-12-04T08:22:00-08:00** — **Project manager Phase 2.** Added the startup project chooser (OPEN PROJECT, NEW PROJECT, recent-project rows and inline refusals), folder picker on Win32/SDL2/null, user-settings recent-root persistence, and the three-page New Project wizard (folder, source scan/selection, kr32/kr216/kr232 targets, review/create). Creation writes `project.krproj` through the Phase-1 model, validates fields, and records the new root. Added picker/host/wizard interaction and golden tests; full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T09:00:00-08:00** — **Project manager Phase 3.** Added the project editor opened from the loaded surface/chooser: General/Sources/Targets/Libraries/Build tabs, source add/folder/remove/reorder, per-target overrides, automatic/manual library display, Save/Save As with root-relative validation, dirty-close prompts, build/clean status and last-good-image preservation. The host now carries project open/save/build actions through the IHostServices hooks. Added six editor goldens and interaction tests; full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T09:40:00-08:00** — **Project manager Phase 4.** The editor now exposes editable manual runtime/library lists with per-group link order, an external-build confirmation flow that shows expanded argv and requires explicit trust before execution, and automatic image loading on successful native or external builds. Added a conservative project-build object cache keyed by target/flags/inputs/toolchain/sysroot identity, corruption fallback and target/config-only clean; a 12-unit project measured ~617 ms full vs ~308 ms cached build. Extended the stng manifest with a native kr232 profile; native and external builds both run with the same display hash, and breakpoints work in main.cpp and game.cpp. Added editor interaction/golden tests and executed stng native parity; full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T09:55:00-08:00** — **Fix New Project wizard crash on large source folders.** The SOURCES page clamps its visible rows to the fixed ten-row array (a folder with more than ten sources overran the array during draw/hit-testing), adds a source scroll offset, keeps the keyboard cursor visible, and maps visible rows back to the full source list. Added a 12-source regression test covering page transition, rendering, keyboard navigation and toggling beyond the first visible window. Full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T10:25:00-08:00** — **Enlarge startup card and wrap diagnostics.** The chooser card now uses a much wider and taller modal footprint, reserves space for two/three-line messages, and wraps long recent-project save errors instead of clipping them at the card edge. Added a regression test with a full settings-path error and refreshed the Windows/Linux chooser goldens. The full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T18:30:00-08:00** — **Build log view and full diagnostics.** `ProjectBuildStatus` now carries the complete compiler/linker/external process output, and a failed native or external build opens a read-only, word-wrapped BUILD LOG overlay with PageUp/PageDown/Home/End scrolling. COPY (or Ctrl+C) places the complete log on the platform clipboard; build failures no longer hide diagnostics behind a clipped one-line error. Added a 12-source-style interaction test for log visibility, copying and closing, plus a project-editor-log golden. Full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T18:45:00-08:00** — **Fix kr232 full-runtime retry startup object.** The retry path recompiled the staged full runtime and program units with wide calls but reused the first plan's narrow `runtime-crt0.kro`; a project with the default `far_calls` setting still hit relocation overflow and kept the original undefined-symbol error. The retry now recompiles `crt0` wide, replaces the startup input in the retry link, and reports the retry's own failure when it cannot recover. Added an executed kr232 regression (full runtime needed, default far_calls) and verified the StartrekNG copy builds. Full Windows/Linux Debug gates pass at 1240/1240.
- **2026-12-04T19:46:00-08:00** — **Copyable single-source BUILD ERROR popup.** A failed single-source BUILD now keeps the complete host error plus compiler/linker output and opens a read-only, word-wrapped BUILD ERROR popup with PageUp/PageDown/Up/Down/Home/End scrolling, COPY, CLOSE and Ctrl+C copy. COPY sends the exact retained text through `IHostServices::set_clipboard_text`; a host without a clipboard reports the failure in the popup without losing the text. The status bar keeps the failing tool's one line, a toolbar ERROR button reopens the popup after CLOSE, and a successful BUILD/LOAD/RESET clears the retained text. A source LOAD/RESET rebuild that returns diagnostics opens the same popup; a plain one-line refusal stays in the status bar. Added five interaction tests and a build-error golden (3B6C02B52A5E8F3A, identical on Windows MSVC and Linux GCC Debug), documented in `docs/toolchain.md`. Windows Debug and Linux GCC Debug `^krdbg` rows pass at 33/33, and `krdbg_unit` at 344/344 on both.
- **2026-12-04T20:35:00-08:00** — **DISPLAY pop-out tracks grid changes and resizes by cells.** A guest `display_set_grid()` changed the offscreen frame but the open pop-out kept its old client size, so the presenter merely stretched the new grid. The surface now calls the window's `resize_client()` with the new natural display size whenever the grid or display font scale changes, and text-display pop-outs set their manual-resize unit to one display cell (video pop-outs keep whole-frame snapping). An unlocked display grid now follows a window drag in whole cells; a guest-locked grid keeps its geometry, disables user resizing, and snaps a drag back to the locked natural size. Added the fake text display's mutable grid and lock state, a resize observation channel and tests for cell snapping, grid-driven pop-out resize and locked-grid rejection; Windows/Linux Debug gates pass at 1246/1246.
- **2026-12-04T21:15:00-08:00** — **Independent DISPLAY edge resizing.** The unlocked display pop-out no longer aspect-locks its resize: dragging the right edge changes columns and dragging the bottom edge changes rows in whole display cells, with the host grid and guest `display_get_grid()` following. Guest-locked grids still disable resizing and snap back to the locked natural size; video pop-outs remain aspect-locked. Added the window aspect-lock control and platform plumbing; Windows/Linux Debug gates pass at 1246/1246.
- **2026-12-04T21:35:00-08:00** — **Project image auto-load and source roots.** A project-build image loaded from an interactively opened project now adds the project root to the adapter source roots, so relative KDBG paths resolve instead of showing unresolved source names. A successful build auto-loads the preferred active target, falling back to another successful requested target when the active target failed. Updated the project docs; Windows/Linux Debug gates pass at 1246/1246.
- **2026-12-04T21:45:00-08:00** — **LOAD accepts a project document.** The LOAD/OPEN IMAGE path now recognizes `.krproj`, opens the project, chooses the active enabled target (falling back through the other enabled targets for native builds), builds it, and loads the image through the normal adapter path with the project root as the source root. File pickers expose a Project files filter. The loaded project is recorded like any other open. Windows/Linux Debug gates pass at 1246/1246.
- **2026-12-04T22:20:00-08:00** — **Robust settings-file location and persistence.** The user settings document location is now resolved deterministically from `--settings FILE`, `KRDBG_SETTINGS`, the platform user path, a LOCALAPPDATA/XDG-state write fallback and an opt-in `<workspace>/.krdbg/user-settings.json` (never a project document). An explicit path is used exactly as given and is never silently redirected; a user-path write that cannot be created falls through the chain, and the file that accepted the write becomes active, with a warning naming the failed path, the reason and the file now in use. Startup, load, save and failure diagnostics name the active path. A malformed user document is reported by name and startup continues (the project layer and recent-project history still load). Added resolver unit rows and extended `krdbg_settings_persist` with override precedence, fallback, unwritable-primary, no-writable-location, workspace opt-in and malformed-document cases plus recent-history persistence.
- **2026-12-04T22:45:00-08:00** — **Project editor per-target source overrides.** The Targets tab gains a TARGET SOURCES section for the selected target: additions (ADD FILE / ADD FOLDER / REMOVE / MOVE UP / MOVE DOWN), exclusions (EXCLUDE / INCLUDE), and the effective source set the project build derives, in draw order, with conflict and stale-exclusion markers, a `showing a-b of n` scroll window and keyboard navigation/activation. The section edits only `targets.<id>.sources.add`/`.exclude`; the shared SOURCES list is never touched, conflicting additions are refused with a `field: message` diagnostic, and outside-root picker results keep the external-path rule. Save/Save As persist both lists through the existing writer and round-trip; the draft is validated by the shared model on every change. Added five interaction tests and a `project-editor-target-sources` golden (B98CFD63CB083FDF identical on Windows MSVC and Linux GCC), refreshed the Targets golden; focused Windows and Linux `krdbg_tests` suites pass at 360/360.
- **2026-12-04T23:01:00-08:00** — **Project LOAD external trust and loaded-target coherence.** LOAD/OPEN of a `.krproj` whose project declares an external build command now stops at the editor's trust boundary instead of silently failing: the demo host resolves the document and expanded argv without running anything, records the waiting load, and reports it through `pending_project_load()`; the surface shows the same TRUST & RUN / CANCEL argv card over the chooser or debugger. `confirm_project_load()` records the trust through `confirm_project_external_build()` and re-runs the load so the external command builds and loads; `cancel_project_load()` (button or Escape) runs nothing and leaves the loaded program untouched. A direct `load_path()` still refuses the unconfirmed command because the builder does. The LOAD branch also resolves the document before mutating the session, so a cancelled confirmation does not open a project or switch targets. Build All auto-load now keeps the loaded image and UI coherent: a fallback to another successful target updates the active target via `note_active_target()`, selects it in the editor's Target row, and the build status names the loaded target (`loaded <target> <path>`); a successful selected target keeps the existing image-only status and never switches. The editor also starts on `active_target()` when it opens, and interactive project actions resolve the launch `--toolchain` prefix. Added five LOAD interaction tests, the fallback/no-switch assertions, a `load-external-confirm` golden (Windows 643A1D9929A8921C) and a direct `load_path` refusal smoke against the stng project (the host reports the trust failure and runs nothing). Focused Windows Debug `krdbg_tests` rows and the project CLI rows pass; the golden frame carries no platform-specific path, so Windows and Linux rasterize the same hash (docs/memory-usage-model.md) and no `-linux` variant is committed — only the Windows run was executed here.
- **2026-12-05T00:20:00-08:00** — **DAP endpoint (M6.6.1).** `krdbg --dap` now serves the Debug Adapter Protocol over stdio on the same `DebugSession` the GUI renders: Content-Length framed JSON, launch/attach (the launch handler reuses the demo's single load path for an image, a source build or a project), line breakpoints, continue, line/instruction `next`/`stepIn`/`stepOut`, threads, stack frames, Locals/Registers/Globals scopes, variable and member expansion, `source`, `evaluate` (integer literals, registers, variables and member paths), `readMemory`, and disconnect/terminate with `exited`/`terminated` events for a halted guest. The protocol layer names no VM type: the JSON reader/writer and server live in `debugger/src/dap` and are registered on `krdbg_host` so every embedded entry that compiles `apps/demo/main.cpp` links them without a per-VM list; `debugger/include/krdbg/dap.h` is the public surface. Added `tests/test_dap.cpp` (13 cases: JSON round trips and malformed input, framed-output validation, initialize, breakpoint/continue/stack/scopes/variables, evaluate, launch handler, step in/out, halt/terminate, unknown requests, source roots and malformed framing) and the real-binary CTest rows `krdbg_dap_kr232` (launch from the request, run to a clean halt) and `krdbg_dap_kr32` (attach to a command-line image), driven by `tests/check_dap.cmake` with the breakpoint line looked up from the fixture source by token. Windows Debug in `build/team-dap`: `krdbg_unit` 392/392 and all 36 `krdbg*` CTest rows pass (the two new DAP rows included; fixture-drift rows pass after building the staged runtimes). Gaps recorded in `docs/dap.md`: `pause` cannot interrupt the synchronous `continue`; `<vm> dbg --dap` needs the surface-2 model row plus three `vm/krN/src/app.cpp` pass-through lines (the debugger side, `DebugOptions::dap`/`command_arguments`, is done); `args`/`cwd` are accepted but unused; no conditional breakpoints, writes or restart.

- **2026-12-13T10:50:00-08:00** — **kr216 cloned C++ functions get distinct debug identities.** The kr216 producer used the source display name as the `V`/`W` identity, so source-level clones such as the three `BalancedTree::insert` copies all shared one identity and the debugger had to refuse every frame-slot label as ambiguous. Clones that share a display name and definition location now use the existing per-object debug id in `K`/`V`/`W`; unique functions keep the display-name identity, preserving wrapper-`main` behavior. Added a compiler regression covering three cloned `Base::insert` functions and regenerated the kr216 debugger fixtures. The kr216 disassembly now shows the same `; this`, `; node`, `; data` frame-slot labels as kr232; all focused compiler and kr216 adapter tests pass.

- **2026-12-13T11:15:00-08:00** — **kr32 disassembly frame-slot labels.** The kr32 adapter returned only rendered text to the shared disassembly panel, so `InstructionView::has_frame_offset` was always false and the kr32 debugger could not show the `; this`/`; node`/local decorations that kr216 and kr232 already have. The adapter now decodes each row with the ISA decoder and publishes frame operand, branch target and absolute-memory fields; base-R7 frame accesses resolve through the same `instruction_comment` helper. Added a fixture scan that requires at least one named frame slot and re-recorded the `kr32-loaded` Windows/Linux golden (3275AB7142A18E2F).

- **2026-12-13T11:45:00-08:00** — **Built-in Linux file picker and real cancellation.** When neither zenity nor kdialog was installed, the SDL2 host returned false and LOAD reported `no file picker in this host`; the same string also hid a cancelled Windows/Linux dialog. Added `has_file_picker()`/`has_folder_picker()`, a display-independent `PickerState` browser with a directory-first sort and folder mode, and an in-process SDL2 modal (960x600, keyboard navigation, click/double-click, wheel, Esc/Backspace) used when no desktop tool exists. LOAD now treats a false result on a picker-capable host as cancellation with no error. Added picker-state tests.

- **2026-12-13T12:00:00-08:00** — **Line breakpoints arm every cloned function.** A breakpoint on `balanced-tree.cpp:92` never hit on kr32 because the compiler emits three clones of `insert` (one per derived type) and the session resolved a line to only its first line record; the base clone was unreachable. A line breakpoint now collects one location per containing function range, so all clones stop, while a single function's repeated line records still use only its first location (otherwise a step would re-trigger the same line). `BreakpointView` carries all locations and DAP's `hitBreakpointIds` maps the actual stop. Added a clone-location session test and replayed the kr32 balanced-tree breakpoint, which now stops at 0x11210 with locals visible. Windows Debug/Release and Linux gates pass.

- **2026-12-15T03:45:00-08:00** — **LOAD picker default filter and target-aware kdialog.** One shared filter model in `include/krdbg/file_filters.h` now drives Win32, zenity and kdialog in the same order. The default row is `<vm> images and sources` — the active VM's image extension plus `.c`, `.cc`, `.cpp`, `.cxx`, `.s` (with no active target: `Machine images and sources`, all machine images plus those sources) — followed by `<vm> images` (or `Machine images`), `Source and assembly files`, `Project files`, `All machine images` and `All files`. kdialog's first filter is the target-aware default, so it no longer opens on Project files. Added picker tests for the shared list, the Win32 NUL-separated multi-string (all-files `*.*`), and the zenity/kdialog command strings for kr32/kr216/kr232 and the unknown-target fallback. The 407-test `krdbg_tests` suite now builds and loads C, C++ and assembly sources for all three VMs through the host chain: a raw `.s` program is passed to `krld` with `--target=<vm>` (without it krld assembles `.s` input as kr32 and kr216/kr232 assembly failed on its first instruction); the new `host_build_chain_builds_every_source_extension_for_every_vm` case covers all nine combinations, and a krdbg_demo smoke built and loaded `.c`, `.cpp` and `.s` for kr32, kr216 and kr232. Docs updated in `docs/toolchain.md`, `docs/debugging-kr216.md`, `docs/debugging-kr232.md` and `docs/projects.md`.

- **2026-12-15T03:45:00-08:00** — **KR32 CORE FP row removed; R7 is the marked frame pointer.** Decision: remove the duplicate CORE `FP` row (`read_value`/`write_value` CORE index 2 previously aliased `machine_.reg(7)`). Evidence: it was the only CORE entry on KR32 that repeated a GPR row, while kr216's CORE is a special-register view with PC/SP/FP/EFP/FLAGS rows alongside machine counters and kr232 has no CORE group at all, so family CORE uniformity does not require it; no in-tree consumer addresses KR32 CORE index 2 (KDBG register locations use `gpr`/`fpr`; the STATE pane and DAP iterate the layout). R7 remains GPR index 7 with id `r7` and role `RegisterRole::Fp`, now labeled `FP` like kr216/kr232's frame pointer; a real-binary DAP probe resolves `$FP`, `$fp`, `$R7` and `$r7` to the same GPR register. CORE is now `pc`, `sp`, `ticks`, `tsp`, `mctl`, `ptbr`, `far`; `write_value` follows the new order and `ticks` remains read-only. Added `kr32_layout_marks_r7_as_fp_without_a_duplicate_core_row` and re-recorded `goldens/kr32-loaded.hash` and `goldens/kr32-loaded-linux.hash` to `8514A7A755D29425` (the same value on both hosts). Windows `krdbg_tests` 407/407, `krdbg_kr232_tests` 75/75 and `krdbg_kr216_tests` 26/26 pass; Linux `krdbg_tests` 407/407 passes in the mirror.

- **2026-12-15T10:40:00-08:00** — **KR32 disassembly decorations tolerate overlapping runtime ranges and name members.** The full-runtime `members.kr32` image carries overlapping weak/strong KDBG `F` ranges (`__krc_eh_terminate`, `__krc_run_atexit`) that bracketed every user function; the disassembler's first-match resolver attributed user instructions to the runtime function, so frame locals rendered without names. It now uses the innermost function resolver and suppresses labels for interior addresses of overlapping ranges. The KR32 adapter records conservative member provenance for frame/aggregate variables, member `ADD`/`LEA` addresses, pointer-member chains and hidden address spills; `instruction_comment` prefers the adapter-resolved member expression. Ambiguous unions/offsets, indirect branches, unknown joins and vtable-slot loads stay undecorated. Added disassembly/member tests, a host-build `members.cpp` test run by `krdbg_kr32_members`, `debug-symbols-reference.md` §3.7, and re-recorded `kr32-loaded` goldens (`45256234D9A6EB00` on both hosts).

- **2026-12-15T11:20:00-08:00** — **KR32 stdio renders on DISPLAY, not the debug serial.** `balanced-tree.cpp` and `krc/examples/helloworld.cpp` looked blank on KR32's DISPLAY while kr216/kr232 showed output; kr32's adapter routed SYS 33 putchar to `com_output_` (the COM1 debug serial) instead of the common `TextDisplay` that `text_display()` exposes and the panel renders. SYS 33 now calls `display_.put(...)`; the COM tab stays a separate debug serial stream. The host `kr32 vm` path mirrors putchar into `Host::display()` as well while still echoing stdout. Added `kr32_adapter_display_stdio_matches_the_family`, a minimal `helloworld_krc_cxx` image test and the `balanced_tree_cxx` output test in `test_adapter_display.cpp`, plus host/unit coverage; docs updated in `guest-display-adapters.md` (and KR32's abi/host/reference docs).

- **2026-12-15T11:55:00-08:00** — **Guest sleep yields to the debugger instead of freezing it.** Running a KR232 `printf`+`sleep` program (`krc/examples/sleep-print.cpp`) appeared to hang the debugger: SYS 64 ran the machine's blocking `sleep_milliseconds` inside one `step_instruction`, and the surface's 100,000-instruction slice contained all eleven sleeps (5.5 s), so the UI thread did not repaint and Windows reported the window as not responding; lines only appeared after the whole slice. Added `include/krdbg/sleep_gate.h` and machine sleep hooks (`kr232::Machine`, `kr216::Machine`; KR32's adapter handles SYS 64 itself): a guest sleep now records its deadline and returns a `Budget` stop with message `"sleep"`; the adapter waits at most 20 ms per subsequent frame and returns `"sleep"` while the deadline is pending, so the surface repaints each line before its pause and stays responsive. Direct `target.run()` callers keep the blocking contract, DAP continue loops through sleep frames (so clients do not stop per sleep), and headless `--run` does the same. Tests: `sleep_gate_yields_in_slices_and_completes`; KR232/KR216 machine handler tests; `kr32_unit_test_host_sleep` drives `step_instruction` and observes the yield; new `krdbg_kr232_sleep` row builds `krc/examples/sleep-print.cpp` with the host chain and asserts "Slept for 0" is visible before line 100 and "Slept for 100" appears before the next sleep. Row counts become 1405 default / 1403 sanitize (`krdbg_` 42). Focused rows pass; non-debugger `vm` sleep keeps its blocking host wait. Deferred: single-stepping a sleep instruction stops at its `"sleep"` budget frame; long sleeps are chunked by 20 ms frames rather than a wall-clock timer.

- **2026-12-15T14:45:00-08:00** — **Debugger default source root follows the installed prefix.** A release laid out as `kr/{bin,examples,runtime,kros,share/krc/sysroot}` resolved no sources because `embed::project_root()` looked only for `CMakePresets.json`/`migration.md` and fell back to the executable directory (`kr/bin`). It now first returns the ancestor recognised by the toolchain check (`bin/krc` + `share/krc/sysroot`), then keeps the development-tree markers and executable-directory fallback. Verified in the `C:\kr` release-layout trial: `kr32/kr216/kr232 dbg` resolve `examples/helloworld.cpp` to `C:\kr\examples\helloworld.cpp` from both `C:\kr` and an unrelated cwd; `members` runtime breakpoints resolve `runtime/kr32/libc.c`, `runtime/kr216/libc.c` and `runtime/kr232/libc_full.c`; `kr232 dbg kros/kr232/images/kernel.kr232` resolves `kros/kr232/kernel/kernel.s`. Dev-tree default is unchanged.

- **2026-12-15T15:20:00-08:00** — **SleepGate yields for sub-millisecond remainders (Linux x64 gate finding).** The Linux x64 gate at `ed51793` failed `krdbg_unit` deterministically in `sleep_gate_yields_in_slices_and_completes`; Windows had only a rare flake. `wait_slice()` converted the remaining time with `duration_cast<milliseconds>`, so a remainder under 1 ms became a zero wait that returned `true` without sleeping; the test's 100-slice cap tripped at 39/40 ms, and uncapped the loop needed hundreds to thousands of iterations. It now sleeps `min(remaining, slice)` in the clock's native duration, so every slice yields and the 40 ms request completes in about eight 5 ms slices. The test itself is unchanged; the fix is the gate's contract. Verified: Linux x64 all four rows at b879bed/41bf64f; ARM64 Bitsmack all four rows at b879bed and Bitscratch debug at b879bed (the later Bitscratch release finding was a separate GCC 12 -Wrestrict issue fixed in 15dec44).

- **2026-12-15T17:50:00-08:00** — **KR216/KR232 debugger fixtures refreshed after the sub-word cast fix.** The cast lowering change altered generated code in `debugger/tests/fixtures/{kr216,kr232}`, so the `display`/`session`/`session_o1` (KR216) and `display`/`session` (KR232) images were rebuilt via their `regenerate.ps1` scripts. Fixture-drift rows, debugger units, memory dumps and breakpoint/variables goldens pass on Windows. `kr232-breakpoint.hash` is now `A9644C29C84E0E15`; `memory-kr232.txt` is `code 456/573`. `kr232-breakpoint-linux.hash` remains stale because Linux host builds are deferred; re-record it when the deferral lifts. The clean Windows gate at `c8610be` is 1414/1414 in Debug and Release.

- **2026-12-16T22:46:00-08:00** — **EOL-tolerant source rendering, the shipped `<vm> dbg --dap` rows and the unhandled-SYSCALL stop message (task-187).**
  **Source line endings.** The source pane read files with `std::ifstream` in text mode: the Windows CRT stripped CR, Linux kept it, so the same fixture rendered different frame hashes from CRLF and LF checkouts and the Linux kr232 goldens recorded at `31b12b8` were CRLF-state artifacts. `include/krdbg/source_text.h` now provides `strip_source_line_cr()` and `normalized_source_text()`; `src/ui/surface.cpp` reads the file in binary mode and strips a trailing CR per line, and `src/dap/dap_server.cpp` serves `source` content with CRLF and lone CR folded to LF. `kr232-variables-linux.hash` = `B5AAB2C7E8A7D07B` (matches the Windows hash; already the `b879bed` LF-clone result) and `kr232-breakpoint-linux.hash` = `A9644C29C84E0E15` (LF-state value of the Windows hash after the `8e35a97` fixture refresh). The Linux values were **not** executed on Linux (host builds deferred; last Linux x64 evidence 41bf64f); they are LF-state derivations and must be confirmed at the next Linux gate. New x64 row `krdbg_kr232_source_eol` (`tests/check_source_eol.cmake`) writes raw-checked LF and CRLF copies of `session.kr232`'s four sources, renders both and requires the golden from each; `tests/test_dap.cpp` covers CRLF `source` normalization.
  **DAP.** `tests/check_dap.cmake` gained an optional `-DFRONTEND=<vm>` mode that runs the shipped `<vm> dbg --dap` binary (attach image positional, settings via `KRDBG_SETTINGS`); three rows drive it: `krdbg_dap_kr32_vm` (attach), `krdbg_dap_kr216_vm` (attach, `symbols_cpp.kr216`), `krdbg_dap_kr232_vm` (launch). The existing `krdbg_dap_kr32`/`krdbg_dap_kr232` demo rows are unchanged. `docs/dap.md` and `docs/KRDbgUserGuide.md` describe the rows and the LF-normalized source response.
  **SYSCALL with no kernel handler.** The kr232 adapter's `to_stop` now maps `Stop::Trapped` to an explanatory fault: `SYSCALL with no kernel handler (vector 9)` for vector 9, `trap N with no handler` otherwise; PC remains the zero handler word (the architectural state). Adapter case `kr232_adapter_unhandled_syscall_reports_no_kernel_handler` runs `userprint.kr232` without its kernel and checks the message and PC 0; `docs/KRDbgUserGuide.md` adds the troubleshooting row. The CLI report (`vm/kr232/src/vm_run.cpp`) and `KR232ProgrammersReference.md`/`vm/kr232/debug-instruments.md` carry the matching `trap 9 (system call) with no kernel handler` wording.
  **Evidence.** `build/team-release-hygiene` Debug: all 88 `krdbg_`+`kr232_` CTest rows pass (including the three new VM DAP rows, both KR232 goldens, `krdbg_kr232_source_eol`, `krdbg_unit` 8.96 s, `krdbg_kr232_unit` 5.48 s); `krdbg_unit` covers the CRLF DAP source case. Not run: Linux/ARM64 rows (deferred), full gate.


- **2026-12-20T00:53:00-08:00** — **Project workflow, Home, editor cards, kernel-aware build and memory map (`4041fc4`).** Current state is documented in [`docs/projects.md`](docs/projects.md), [`docs/settings.md`](docs/settings.md), [`docs/toolchain.md`](docs/toolchain.md) and the guides; the implementation contract is [`docs/project-workflow-implementation.md`](../docs/project-workflow-implementation.md). The debugger now has: installed target catalogs; single-target v2 project files and legacy v1 migration with `.bak`; recents-first Home with Continue/Locate/Remove, unified Open File, catalog examples, cross-model badges and locked-host target context; one scrolling editor (Project, Sources, Runtime & Libraries, Boot, Build), PROJECT always after BUILD, SAVE/SAVE AS target retargeting, dirty guard and RETURN TO DEBUGGER / BACK TO HOME; Build compile-only vs Build & Debug load-and-stay, kr232 kernel pairs with the catalog user-base default, and the Build-card Memory Map plus full-map modal; catalog-driven ProjectBuilder and ImageMap. Final clean gates at `4041fc4`: Windows x64 Debug 1720/1720, Linux x64 gcc-debug 1720/1720; Release build-only on both hosts; Linux canonical check PASS. Goldens refreshed intentionally for the approved layouts; krdbg_unit 439/439. Deferred scope is G-263; tests/gate evidence is in `krc/implementation.md`.


- **2026-12-20T11:25:00-08:00** — **Follow-up feedback: model-filtered Home, file-picker Open Project, direct New Project card, slimmer toolbar, register editing, 16-byte memory rows and descriptive instruction help (`8c0760f`).** Current behavior is in `docs/projects.md`, `docs/KRDbgUserGuide.md`, `docs/debugging-kr216.md`, `docs/debugging-kr232.md` and `docs/project-workflow-implementation.md`; evidence is in `krc/implementation.md`. Home hides other-model/unresolved recents on locked VM hosts (visible-row counts), Open Project is a model-project file filter plus separate Legacy row, New Project opens the wizard with an empty folder and a `<folder>/<name>.<target>.proj` preview, and only CHOOSE FOLDER uses the folder picker. The top toolbar no longer has OVER/IN/OUT/BP while pane controls/shortcuts stay. Registers use exact-character label/value targets: left-click sends integer values to memory, right-click a value edits a writable register with prefilled caret editing; read-only registers/flags are dimmed, tooltip-marked and never edited/toggled (KR232 R0/R1 included). Memory dumps show 16 bytes per line ×16 rows (256 bytes) and page by 64. Every emitted kr32/kr216/kr232 mnemonic has a three-line actual / canonical signature / description tooltip from the shared instruction-help table. Final clean gates at `8c0760f`: Windows x64 Debug 1720/1720, Linux x64 gcc-debug 1720/1720, ARM64 gcc-debug/gcc-release 1717/1717 each (no clang/sanitize), Release build-only on both x64 hosts; canonical Windows/Linux refreshed and `C:\kr` restaged/gated. Row counts unchanged; krdbg_unit 466/466; residual G-265.


- **2026-12-20T16:20:00-08:00** — **ASCII-safe debugger UI text (`0648865`).** Replaced rendered `·`, `—`, `…`, `×` and `≡` with `-`, `-`, `...`, `x` and `::` because the Canvas font cache is ASCII 32-126 only (each non-ASCII UTF-8 byte rendered as `?`). Refreshed Windows and Linux goldens; Windows x64 Debug 1720/1720 (code tip `53aea97`), Linux x64 Debug 1720/1720 and Release build-only PASS at `0648865`; canonical Windows/Linux refreshed and `C:\kr` restaged/gated at `0648865`. Row counts unchanged; no residual for this issue.


- **2026-12-20T17:10:00-08:00** — **Second follow-up: two-page metric wizard + Build-map auto-scroll/scrollbar (`27c7ef5`).** New Project is PROJECT (with compact/fixed target selector and target-dependent filename preview) → SOURCES+REVIEW/CREATE; the separate TARGET page is gone. Wizard geometry and wrapping follow Canvas scaled metrics at 100%, 120% and the minimum window (no ADD FILES/SOURCES overlap, no out-of-card text; tests cover both scales). Successful BUILD/BUILD & DEBUG auto-scroll to the Build-card Memory Map; failures stay at error/log/Build; added visible editor scrollbar (click/drag), MEMORY MAP anchor, and tall-map section capping with full-map retention. Final gates at `27c7ef5`: Windows Debug full 1720/1720, Linux x64 gcc-debug 1720/1720 (unit 470/470), ARM64 gcc-debug/release 1717/1717 each, Release build-only on both x64 hosts; canonical Windows/Linux refreshed; `C:\kr` restaged and gated; docs/implementation log updated. Residuals unchanged (G-263..G-265).


- **2026-12-20T18:20:00-08:00** — **Wizard live redraw + ADD-FILES-only sources (`8482b05`).** Fixed cached-frame repaint so NAME/DESCRIPTION/project-file preview update immediately on typing/focus/target changes. CHOOSE FOLDER now sets only the root/name/preview and performs no source scan; Sources starts empty and ADD FILES adds exactly the selected in-root files (different folder clears prior sources; same folder keeps them); empty page hint and new `wizard-sources-empty` golden. Windows Debug 1720/1720, Linux x64 Debug 1720/1720 (unit 473/473), ARM64 gcc-debug/release 1717/1717 each, Release build-only PASS; canonical Windows/Linux refreshed; `C:\kr` restaged/gated at `8482b05`; docs/log updated. Residuals G-263..G-265 unchanged.


- **2026-12-21T03:40:00-08:00** — **Mandelbrot user-mode rewrite and `user` runtime (`0e50658`).** Both example copies now render into user RAM, `gfx_upload`/`gfx_present`, `fb_width/height` and `cons_puts/cons_getc`; no aperture/MMIO or kernel-only display SYS5. kr232 catalog gains runtime `user` (`crt0_user.s`, `libc_user.c`, `syscall.s`) for the minimal kernel; catalog test checks 3 runtime items. Verified headless exit 0 + frame/framebuffer hashes and project build/load at 0x08000000. Gates: Windows Debug 1720/1720; Linux x64 Debug 1720/1720 (unit 473/473) + Release build-only; ARM64 debug BitWhiz 1717/1717 and release BitSplit 1717/1717; canonical Windows/Linux refreshed; `C:\kr` restaged at `0e50658` with the user’s project updated to runtime user, libs cons/fb/gfx/syscall6, kernel minimal, and gated (backup `C:\kr-backup-20261221-0334`). No goldens changed; residuals unchanged G-263..G-265.


- **2026-12-21T04:40:00-08:00** — **kr232 UPLOAD destination fix; Mandelbrot visible (`3750cb0`).** Corrected the preceding `0e50658` claim: its frame hash was a blank frame because UPLOAD destination 0 was absolute and wrote the old FRONT, so FLIP showed the untouched BACK. `vm/kr232/src/devices.cpp` now makes UPLOAD destination offsets relative to the selected target surface; new device test covers zero-destination upload to default BACK; kernel call/package frame hashes updated; docs updated. Post-fix project-built Mandelbrot run exits 0, frame `71b338c5a79b1685`, framebuffer `b3de6ceaebd4c0d7`, screenshot shows the plot (374,560 non-black pixels). Gates at `3750cb0`: Windows Debug 1720/1720; Linux x64 Debug 1720/1720 (unit 473/473) + Release build-only; ARM64 debug BitWhiz 1717/1717 and release BitSplit 1717/1717; canonical Windows/Linux refreshed; `C:\kr` restaged at `3750cb0` with the user project preserved (backup `C:\kr-backup-20261221-0410`) and gated. No golden changes; residuals G-263..G-265 unchanged.


- **2026-12-21T14:35:00-08:00** — **Display viewport ABI v4 (`5f2881e`).** `SET_VIEWPORT`/`GET_VIEWPORT`/`RESET_VIEWPORT` (15–17), kAbiVersion 4; absolute rectangle default full grid; viewport-local clear/wrap/scroll/tab/backspace/CR/LF, cursor and line-editor bounds, CURSOR rejection, SET_GRID follow/intersect, reset full; shared state also bounds kr232 terminal page. Guest `display_viewport` APIs + wrappers and kr216/kr32 marshalling; docs + ADR 0084. 20 parity viewport cases (34→54) across all four bindings and new host/wrapper tests. Gates: Windows Debug 1720/1720; Linux x64 Debug 1720/1720 (unit 473/473) + Release build-only; ARM64 debug BitWhiz 1717/1717 and release BitSplit 1717/1717; canonical Windows/Linux refreshed at `5f2881e`; `C:\kr` restaged at `5f2881e` (backup `C:\kr-backup-20261221-1425`) with the Mandelbrot project preserved and gated. No golden changes; rows unchanged; residuals G-263..G-265.

- **2026-12-22T16:49:10-08:00** — **R4 debugger review remediation (DBG-01/-02/-03/-04/-06; DBG-05/-07 withdrawn).** (1) `host/process.cpp`: Windows argument quoting now follows the C runtime `CommandLineToArgvW` rules (empty argument quoted; backslashes before quotes and trailing backslashes doubled; embedded quotes escaped), exposed as `quote_windows_argument` for a cross-platform table test. `run_process` drains pipes non-blockingly while waiting, treats child exit (not pipe EOF) as completion so an inheriting grandchild cannot hang the build, reaps with an opt-in timeout (the default zero waits without a deadline, so production krc/krld/external builds are never killed by a routine long compile; a positive timeout exits 124 plus a `timed out` diagnostic and terminates the child's process group/job tree), uses poll() readiness on POSIX rather than relying on fcntl(F_SETFL), and on POSIX resets signal dispositions and the signal mask in the forked child before `execv`. (2) `core/session.cpp`: `run_to_line` checks the temporary breakpoint's `resolved` state before running; an unresolved file/line removes the temporary breakpoint and returns new `StopKind::Unresolved` with `no executable address for <file>:<line>` and zero instructions retired. `run_to_address` deliberately has no such check. (3) `platform/sdl2/window.cpp`: each SDL window owns one SDL video reference; destroy releases it with `SDL_QuitSubSystem` (never process-global `SDL_Quit`), every create failure path cleans up, and `SdlVideoWindow` now destroys on destruction. (4) `dap/dap_server.cpp`: frame and variable reference tables are cleared on continue/step and capped at 1,024 entries each (oldest evicted), documented in `docs/dap.md`. Tests added: `tests/test_process.cpp` + `tests/process_helper.cpp` (quoting table, real child argv, grandchild-held pipe, large output, opt-in timeout, descendant termination, POSIX ignored-signal reset), `session_unresolved_run_to_line_does_not_execute`, `dap_frame_and_variable_references_expire_on_resume`, `dap_variable_references_are_bounded_while_stopped`, `dap_frame_references_are_bounded_while_stopped`, and the Linux/SDL2 `krdbg_sdl2_ownership` executable built only when `KRDBG_PLATFORM=sdl2` (`tests/test_sdl2_window.cpp`, dummy video driver). Per the lead's split no build or test was run in this task; root runs the focused suites and updates row counts (`krdbg_sdl2_ownership` is a new Linux row).

- **2026-12-22T18:15:05-08:00** — **DBG-05 owner ruling: unknown-context fallback is now a loud invariant failure.** The protocol-collision defect is withdrawn, but `Server::Impl::thread_id_for` no longer returns thread 1 for a context id absent from `session.contexts()`. It writes `krdbg: DAP thread_id_for: unknown context <id>` to stderr and calls `std::abort()`, so the breach is visible in Debug and Release (an `assert` would disappear under NDEBUG). Known-context mapping is unchanged (1-based index in the context list; kr32's context 1 and kr232's context 0 still both map to thread 1). Documented in `docs/dap.md`; no new unit test (the failure mode is process abort, and callers only pass listed/selected contexts).

- **2026-12-23T19:53:52-08:00** — **G-272 project-editor external sources (task-19).** The editor's SOURCES card now accepts out-of-root files through the owner-approved workflow. ADD FILES (and ADD FOLDER) stage selected files as project-relative paths (`../...`, portable `/`) and, when any staged path escapes the project root without an existing `external` entry, open a modal reason prompt; the reason is required and trimmed, empty/whitespace reasons stay in the prompt with a validation error, and CANCEL/Escape discards the whole pending selection. Confirming adds each new source plus its explicit `{path, reason}` entry in `draft.external`; duplicates and already-covering entries are not re-added, a listed source with a missing entry is repaired without duplicating the source, and unsupported/duplicate/unrepresentable selections keep the existing diagnostics. An **EXTERNAL SOURCES** block appears in the card once entries exist, listing path and reason; selecting a row enables EDIT PATH, EDIT REASON and REMOVE ENTRY. Edits use the same prompt modal and the shared validator (empty reason/path refused, edits normalized, invalid drafts show the model diagnostic and block SAVE); removing an entry leaves its outside source uncovered and blocks SAVE until the source is removed or the entry restored. Documented in `docs/projects.md`, `docs/KRDbgUserGuide.md` and `docs/project-workflow-implementation.md`. Tests added to `tests/test_surface.cpp`: `surface_project_editor_external_sources_add_and_save` (prompt/empty-and-whitespace reason/trimmed save/reload/duplicate/cancel/outside ADD FOLDER), `surface_project_editor_external_sources_edit_remove_validate` (reason edit + empty rejection, invalid path validation/save block, restore/save, remove entry -> validation/save block -> remove source -> save), and the existing multiselect test now covers mixed in-root/out-of-root ADD FILES through the prompt. Verification: isolated MSVC `/Zs` syntax checks (with `/W4 /WX`) passed for `src/ui/surface.cpp` and `tests/test_surface.cpp`; no CMake configure, linked build, or test run was performed (per the lead's no-shared-build instruction), so runtime counts are for the root gate.

- **2026-12-23T20:12:34-08:00** — **G-263 subitem (f): automatic Home Continue (task-25).** `ui.auto_continue` is a new shared `PresentationSettings` boolean, default **true**, exposed by `PresentationSettingsProvider` (schema, values, apply) and read by the surface with the other presentation settings. `DebuggerSurface::tick` consumes a one-shot startup latch on its first interactive call; only then, with Home visible, no program loaded, the setting on, and `home_continue_index >= 0` (the newest compatible recent, target-locked/demo filtering included), it calls the existing `home_continue_recent`. That preserves build & debug/load behavior, migration and external-project trust prompts, LOCATE for a missing newest (never an older fallback), and failure reporting on Home. The latch is consumed even when disabled, when the first tick is a direct load/editor/wizard, or when no compatible recent exists, so failures are not retried and returning to Home later never retriggers; headless rendering and DAP never call the interactive tick and direct-cli loads have `program.loaded` on the first tick. `TestScene` gains an optional `auto_continue` constructor argument for Home/golden UI tests that must keep Home visible; the two Home goldens and the locked Home UI test opt out, while new tests cover default-on one-shot behavior, locked compatibility, missing-newest LOCATE without fallback, failure no-retry, setting-off, direct-load/return-to-Home and headless. `settings_presentation_preferences_are_shared` checks the bool descriptor/default and the aggregator round-trip to false. Docs updated in `docs/settings.md`, `docs/projects.md`, `docs/KRDbgUserGuide.md`, `docs/project-workflow-implementation.md` and `gaps.md` G-263 (remaining subitems open). Verification: isolated MSVC `/Zs` `/W4 /WX` syntax checks passed for `surface.cpp`, `tool_settings.cpp`, `test_surface.cpp`, `test_golden.cpp` and `test_settings_host.cpp`; no linked build/test run (root gate).


- **2026-12-25T19:00:00-08:00** — **External sources auto-mapping + project-folder pickers.** Outside files selected in the project editor or New Project wizard are accepted immediately (no EXTERNAL SOURCE REASON prompt): stored as project-relative `../...` paths with auto-created exact-file external entries using `Selected from outside the project folder`; absolute path fallback for other drives; covering entries reused, duplicates skipped; includes and custom objects receive the same entries; hand-edited uncovered paths still fail validation. Builder passes relative external inputs from the project-root cwd and `--record-absolute-paths` for external builds, so KDBG records the portable relative spelling (verified `../shared/ext.c` in a kr232 image). Editor/wizard picker hooks carry an `initial_directory` and DemoHost forwards the project folder to platform file/folder dialogs. Docs updated (`projects.md`, `KRDbgUserGuide.md`, `project-workflow-implementation.md`); tests updated/added (`test_project.cpp`, `test_project_builder.cpp`, `test_surface.cpp`, `test_scene.h`). Verification: Windows Debug full build PASS; `krdbg_unit` PASS; Debug ctest 1793/1796 with three pre-existing kr232 golden hash mismatches reproduced on baseline `main`; Windows Release full build PASS, Release `krdbg_unit` PASS; real kr232 outside-source build PASS.


- **2026-12-25T19:55:00-08:00** — **Wrapped runtime/library descriptions + separate default User runtime.** Library/runtime card rows now word-wrap each catalog description to the available pixel width and grow the row height dynamically (layout and drawing share the same wrap/height calculation), so runtime choice text is no longer clipped; the stale custom-object hint was updated to explain automatic external entries. Eleven project-editor goldens were refreshed. The kr232 runtime UI now renders `standard`/`full` plus a separate default-on User runtime row. Added catalog `user_units` support, user-mode full C/C++ runtime bindings (`fileio_user.s`, `eh_user.s`), a user-mode display trampoline, minimal-kernel forwarding of SYS 3/5, and the separate user-runtime group; builder composes user units per runtime tier and migrates legacy `runtime:user`. Verified krwintest builds/runs in user mode with Full runtime and renders krwin; Debug/Release krdbg_unit pass. Full Windows Debug build pass; Debug ctest 1796 tests had only the fixture-drift failure caused by the changed kernel fixture (regenerated, then PASS) plus the same three pre-existing kr232 golden mismatches reproduced on baseline main at 75915d7. Settings persistence now treats an existing parent directory as success rather than failing directory creation; created the missing `AppData\Local\krdbg` fallback directory on this machine and verified both settings locations are writable.


- **2026-12-25T20:00:00-08:00** — **Interactive settings fallback for restricted shells.** When AppData writes are denied to a native child process, interactive no-project startup (`kr232 dbg`) now uses the current directory as a last-resort workspace candidate (`<cwd>/.krdbg/user-settings.json`); headless/DAP and explicit-workspace resolution are unchanged. Verified with redirected unwritable APPDATA/LOCALAPPDATA: the warning names both failed profile paths, the workspace file is created, and the value persists. `docs/settings.md` updated.


- **2026-12-25T22:20:00-08:00** — **Debugger interaction fixes: variables scrollbar, pointer inspector, source freshness, line stepping.** (1) Panel scrollbars are now hit-tested before row content, so the VARIABLES thumb can be grabbed and dragged (other panels gain the same priority). (2) Pointer-to-aggregate `*` members now carry the pointed bytes (`DebugSession::members`), and the INSPECTOR right-click on a pointer such as `this: ptr<krwin>` lists the pointee's members directly. (3) The SOURCE pane detects external edits/rebuilds by comparing path mtime+size on each render, re-reads even a pinned file, and no longer serves stale per-source cache entries; switching files always reads fresh text, and `set_program_info` still reloads source 0. (4) Line/instruction stepping was reworked: call detection no longer treats a kr232 ENTER depth rise as entering a call; it tracks function bounds/callee stack to handle stops at function entry, return-line step-over, LEAVE-before-RET, frameless/framed callers, recursion, leaf functions and shared epilogues. Step-out from pre-ENTER callee entry now stops in the caller; outermost entries still report no caller frame. Tests added: `surface_variables_scrollbar_drags_thumb`, `surface_source_pane_reloads_after_external_edit`, `session_line_stepping_from_a_kr232_enter_entry`, `session_instruction_stepping_from_a_kr232_enter_entry`, `session_line_stepping_over_a_function_return_reaches_the_caller`, `session_step_out_from_a_kr232_enter_entry`, `session_step_out_from_the_outermost_entry_still_stops`, and nested pointer member expansion in `session_locals_globals_and_members`. Docs updated in `KRDbgUserGuide.md`. Verification: Windows Debug `krdbg_unit`, `krdbg_kr232_unit`, `krdbg_kr216_unit` pass; Release `krdbg_unit` passes; full Debug ctest **1793/1796**, only the three pre-existing kr232 breakpoint/source-EOL/variables golden hash mismatches remain (reproduced on baseline); Windows Debug and Release full builds pass. Stepping also verified end-to-end by DAP on the symbols_cpp fixture: `next` 54→55→56→57→59→60→61→62 and `stepIn`/`stepOut` 59→sum_vec:47→main:59.


- **2026-12-25T23:59:00-08:00** — **Narrow disassembly hover + recursive struct/pointer expansion.** The instruction hint now appears only over the rendered mnemonic+arguments text (clipped as drawn), using a shared `disasm_columns()` calculation; address, byte columns, symbol comments and empty row space no longer trigger it. Variable trees now expand recursively: pointer variables to aggregates/pointers set `has_children`, `members(MemberView)` follows arrays and pointers via a shared `expand_stored_members`, struct pointer fields carry the pointer bytes and `has_children`, and `variable_rows()` recursively emits expanded members at any depth. Verified with new `session_member_pointer_and_nested_aggregates_expand_recursively` (Holder.point: Point* → * → x/y), pointer-view `has_children`, and the existing pointer members test. Thirteen main-screen goldens were refreshed for the new expandable-pointer markers. Docs updated in `KRDbgUserGuide.md`. Verification: Windows Debug `krdbg_unit` (536 tests) pass; Release `krdbg_unit` pass; full Debug ctest 1793/1796 with only the three pre-existing kr232 golden mismatches; full Debug/Release builds pass. User's updated `krc/targets/common/krwin.cpp` and `krc/sysroot/include/krc/krwin` were copied to `bin\share` and `bin\debug\share` (hashes verified; user edits remain uncommitted).


- **2026-12-26T14:40:00-08:00** — **Debugger display: clip glyph overhang to its cell.** The one-pixel marks after line-ending characters in the guest DISPLAY pop-out were stale glyph-overhang pixels, not display-cell contents: `refresh_display_canvas()` paints each cell with `Canvas::text` at the cell origin, and glyphs with ink beyond their advance spilled into the neighbouring cell. Full repaints overwrote that overhang with the next cell background, but incremental dirty-cell repaints leave a changed glyph's overhang in an unchanged blank cell, where it stayed after scrolling. `Canvas::text` now accepts an optional `Rect clip` and confines both scale==1 and scaled fills to it; the display cell draw passes the cell rectangle. New `canvas_text_clip_keeps_glyph_ink_inside_the_cell` checks every printable glyph with and without the clip and asserts the overhang existed. Debug `krdbg_unit` and Release build-tree `krdbg_unit` pass. `bin\debug\kr232.exe` rebuilt; the Release preset built but its final `kr_bin` install could not overwrite `bin\kr232.exe` because the user's running `kr232 dbg --load krwintest.kr232proj` process holds it open.

- **2026-12-28T20:26:39-08:00** — **G-273 fault context and compact `/v1/io` line mode (next update).** `StopResult` now carries an optional normalized `FaultInfo` (`pc`, `reason`, optional fault `address`); KR32, KR216 and KR232 populate it on trap stops and cache fault-time frame chains for `unwind()`, using the pre-trap PC/SP where the vector handler has reset them. `/v1/state` exposes `fault` and uses the faulting PC for `pc`/`source`; `/v1/stack` and locals use the cached fault frames, while `/v1/registers` still shows post-trap machine state. `/v1/io` now defaults to `mode=lines` (newline or 128-byte chunks, merged stdout/stderr+display records when text/instructions/pc agree, byte-exact cursors/ranges/tails and caps); `mode=events` or `verbose=1` keeps the original per-character stream. Guides, embedded skills, `next-update.md`, and `gaps.md` G-273 updated. Tests added/updated in `krdbg_tests` (line chunks, merging rules, caps, fault state/stack via FakeTarget) and `krdbg_kr232_tests` (real synthetic address-error trap and unhandled-syscall fault context). Verification: `krdbg_tests` 548/548, `krdbg_kr232_tests` 91/91, `krdbg_kr216_tests` 26/26; full Windows Debug CTest **1839/1839** in 725.59 s. The full build hit a transient MSBuild `LNK1235` on incremental `krdbg_host.lib`; a clean rebuild of that library followed by the full build passed.


- **2026-12-29T03:09:14-08:00** — **Breakpoint line records now skip exception-cleanup rows and select normal exit cleanup entries.** `LineInfo` carries `breakable` from KDBG v1.3; `DebugSession::resolve()` skips non-breakable rows before its first-breakable-record-per-function selection. Normal return and closing-brace cleanup entries stay breakable and are attributed before destructors run; EH cleanup rows remain for stack/source display. Added resolver regression, KDBG/assembler tests, ADR 0092, and updated guides. Verified live: scope probe closing `}` -> `0x3e48`, return -> `0x3e85`; WhackAMole line 224 -> `0x54b6` direct. `krdbg_tests` 549/549; full Windows and Linux GCC Debug runs green after the KR32 fixture refresh.

- **2026-12-29T14:16:42-08:00** — **G-265 finished: adapter `InstructionView::help` raw-text assignments removed (task-44).** Tooltips already render the shared three-line instruction-help table from `mnemonic`/`operands`; the old per-adapter raw-text `help` field assignments were dead. Removed the KR32 disassembly assignment in `vm/kr32/src/adapter/kr32_adapter.cpp` and both KR216 assignments (normal and `.byte` fallback) in `vm/kr216/src/adapter/kr216_adapter.cpp`; KR232's adapter already had none, and no adapter now populates `InstructionView::help`. The legacy `krdbg_kr232_startrekng_golden` row/hashes remain retired from `e411b05`. Verification in an isolated Windows x64 Debug build (`build/task44-msvc-debug`): `krdbg_tests` 554/554, `krdbg_kr216_tests` 26/26, `krdbg_kr232_tests` 91/91; adapter, tooltip and display filters all exit 0; focused CTest rows `krdbg_unit`, `krdbg_kr216_unit`, `krdbg_kr232_unit` 3/3 passed.
