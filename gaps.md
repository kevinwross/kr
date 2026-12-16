# Gap register — findings from the migration and CLI design

**Status:** living document, updated 2026-12-16 against the merged tree.

**Owner principle added 2026-12-02 — uniformity.** Each VM's user-facing operations
should work in the same way wherever its machine allows it: the same option names, the
same device semantics, the same report and output formats, the same exit codes and the
same diagnostic shapes. A machine's unique attributes stay as narrow, documented
differences (a BIOS, self-addressed images, fixed memory, text-only display), never as
accidental divergence. A gap that exists because one VM drifted is closed toward the
family behaviour, not by documenting the drift as a second convention. G-212 makes the
matrix explicit.

**How to use it**

- One row per gap, one ID. IDs are never reused or renumbered; a closed gap keeps its row
  and gains `fixed YYYY-MM-DD (<commit or phase>)` in its status.
- A gap is a *finding*, not a decision. `next step` says what would close it and which
  workstream owns it.
- Every gap carries evidence (file:line, measured count, or a document).
- Series: **G-0xx** CLI and machine capability (surface 2), **G-1xx** build, tests, tree,
  **G-2xx** cross-cutting.
- **Workstreams:** **A** kr32, **B** kr216, **C** kr232, **D** debugger UI, **R**
  root/integration (the root owns `krcm/src/surface2/`, the schema golden,
  `cli-contract.md`, `scripts/row-counts.tsv` and this file; workstream owners never edit
  those).

**Status values:** `open` · `accepted` (decided, awaits implementation) · `deferred` ·
`n/a` (not a defect; recorded so it is not re-raised) · `fixed <date>`.

---

## 0. Decisions log

| Date | Decision |
|---|---|
| 2026-12-01 | **kr16 is out of scope.** The project covers kr32, kr232 and kr216; kr16 stays in its own repository in its current form. |
| 2026-12-01 | **kr16 target support is dropped from `krc` as well.** No future use is expected; the backend, assembler, linker image writer, descriptor, runtime, sysroot and its rows are deleted (G-119). |
| 2026-12-01 | No backward compatibility. Surface 2 replaces surface 1; the deprecated aliases are deleted, not carried. |
| 2026-12-01 | Folders `krc/` (compiler) and `krcm/` (vmcli, display, presenter, app); namespaces follow. Wire strings unchanged. |
| 2026-12-01 | `main()` lives in `krcm` (`krcm::app_entry`); a VM supplies an `App` and typed options, distributed once at the composition root. |
| 2026-12-01 | Every VM accepts the entire family option table (`cli-contract.md` P9). A missing capability is a numbered gap with a named diagnostic, never `unknown option`. |
| 2026-12-01 | `--serial-input` stays separate from `--console-input`: kr32 has two distinct devices. |
| 2026-12-01 | CLI §8 decisions: `kr32 os` is a command sharing the old `--os` path; **no `shell`**; `--dump` takes a fixed declared set of kinds; `size` on all three machines; the driver formats `--stats`. |
| 2026-12-01 | **G-008 is required work** (closed). **G-022 is required and soon.** **G-021 is required too**, with the 64 KiB risk acknowledged. |
| 2026-12-02 | **Uniformity is the governing principle for resolving gaps** (owner): same operations, names, formats, exit codes and diagnostics across the three VMs; unique machine attributes are narrow documented differences. Where a gap leaves a format or semantic open, the resolving work decides it and records the decision here and in `cli-contract.md`. |
| 2026-12-05 | **KR32 embedded OS/BIOS loading is retired.** The configure no longer builds or embeds the KR32OS images; `kr32` has no `os` command, `dbg os`, `--bios`, `--embedded`, `--kr32-os`, `--kernel` or KERNEL action. `vm/kr32/kr32os/` and the OS-facing headers remain in-tree, unbuilt, for future OS work. |
| 2026-12-04 | **Canonical bin collections are stamped and refreshed transactionally.** `<repo>/bin` (Release) and `<repo>/bin/debug` (Debug) carry a `.revision` stamp: git revision, configuration, compiler version, platform, and the SHA-256 of each executable and of the sorted sysroot manifest. `scripts/refresh-canonical-bins.ps1` / `.sh` build with `KR_BIN_COLLECT=OFF` in their own build directory, refuse to replace a collection whose executables are held by running processes unless `-StopRunning` explicitly stops those processes only, swap the set with a backup/rollback, and verify the stamp with `-Check` (a stamp older than HEAD fails unless `-AllowStaleRevision`). The root `kr_bin` target stays the build-time collector. |

**Retired with kr16** (IDs not reused): G-001 (kr16 display), G-007 (kr16 console input),
G-013 (kr16 `build`), G-016 (per-VM budget unit), G-018 (kr16 pacing), and the kr16
build/test rows G-101–G-105. They live on in the old repository's history.

---

## 1. CLI and machine capability gaps (the `—` cells that are work)

A `✓` in `cli-contract.md` §4 is implemented. Each open row here is a cell that needs
machine or front-end work.

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-002 | kr32 had no display presentation: `--display`, `--screenshot`, `--display-source` were gap cells and the engine only wrote a headless transcript. | `vm/kr32/src/display.{h,cpp}` present the FramebufferDevice through `krcm::presenter`; `vm/kr32/src/{app,vm_run}.cpp` wire the options; rows `kr32_display_screenshot`, `kr32_dump_frame_hash`, `kr32_display_window_smoke`. | **fixed 2026-12-02 (workstream A)** — 63/63 kr32 rows in the integration build | — |
| G-003 | kr216 had no trace output, so `--trace`/`--dump` trace kinds had no format. | `vm/kr216/src/trace.{h,cpp}` prints the family five kinds at 16-bit width; the one narrow difference is that kr32 trailing `code=` field is absent because kr216 trap record has no code word. Rows `kr216_trace`, `kr216_stats`. | **fixed 2026-12-02 (workstream B)** | — |
| G-004 | kr216 reported no execution totals, so `--stats` was empty. | `kr216::stats_for` fills instructions/steps from `retired`, cycles from the free-running counter, and traps on a trap stop; the driver prints the family shape. Row `kr216_stats`. | **fixed 2026-12-02 (workstream B)** | — |
| G-005 | kr216 had no `size` command and no introspection path. | `vm/kr216/src/commands.cpp:77` (`run_size`); row `kr216_size_command`. | **fixed 2026-12-02 (P2.2)** | — |
| G-006 | `--dump disassembly` was absent on kr232. | `krcm/src/surface2/spec.cpp` kr232 dump values include `disassembly`; `vm/kr232/src/{app,commands,vm_run}.cpp` map it to the family listing shape. | **fixed 2026-12-02 (workstream C)** — row `kr232_vm_disassembly`, 32/32 kr232 rows in the integration build | — |
| G-008 | kr232's console/keyboard devices were unwired. | Closed row. | **fixed 2026-12-02 (d172189, db3d6b2)** | — |
| G-009 | `--display-dump`/`--transcript` were two names for one concept. | `src/app.cpp` dump handling on both VMs. | **fixed 2026-12-02 (P2.1/P2.2)** | — |
| G-010 | Shipped `-dis` executables instead of a command. | No `kr216-dis`/`kr232-dis` target in the tree; `dis` rows on both. | **fixed 2026-12-02 (P2.2/P4, 55ed9a9)** | — |
| G-011 | Three front ends and three diagnostic dialects. | `krcm::surface2` + `krcm::app`; `cli-contract.md` in force. | **fixed 2026-12-02 (P2.1–P2.3)** | — |
| G-012 | Bare command-less invocation and executable-level help. | Every VM requires the command; `krcm::app_entry` owns `main()`. | **fixed 2026-12-02 (P2.1–P2.3)** | — |
| G-014 | Compiler rows built VM command lines by hand and pointed at `kr232-dis.exe`. | `krc/cmake/BuildAndRun*.cmake`, `Run*Image.cmake`; `KRC_KR232_DIS` deleted. | **fixed 2026-12-02 (P4, 55ed9a9)** | — |
| G-017 | krdbg's launcher hard-codes option lists instead of reading the schema. | The user-facing launcher is now `<vm> dbg`, built from the surface-2 model and typed `Reader`; `krdbg_demo` keeps only harness flags. | **fixed 2026-12-02 (D3, 716714c)** | — |
| G-019 | kr232 built its kernel and fixtures twice: `kr232_kernel` with `krc image`, `BuildKr232Fixtures` with `krld`. | `vm/kr232/CMakeLists.txt`; `cmake/BuildKr232Fixtures.cmake`; `cmake/CheckKr232FixtureDrift.cmake`. | **fixed 2026-12-02 (workstream C)** — one `krc image` builder; `kr232_fixture_drift` rebuilds and SHA-compares every image including the kernel | — |
| G-020 | kr32 had a keyboard device but exposed no `--keyboard-input` path. | `vm/kr32/src/input_encoding.{h,cpp}` implements the kr232 text-to-event convention; the engine injects events; rows `kr32_keyboard_input`, `kr32_keyboard_input_file`, `kr32_keyboard_encoding`. | **fixed 2026-12-02 (workstream A)** — a guest-level delivery fixture needs a kernel-mode/paging image, recorded as follow-up, not a CLI gap | — |
| G-021 | kr216 had no host filesystem; SYS 0-5 were console/display, so `--fs-*` could not match kr32, and the 64 KiB address space is a fit risk for stdio. | `vm/kr216/src/host_fs.{h,cpp}` plus SYS 35 open / 36 close / 37 read / 38 write / 39 seek (trampolines in `krc/targets/kr216/runtime/syscalls.s`); containment/quota/read-only match kr32; rows `kr216_fs_read`, `kr216_fs_write`, `kr216_fs_quota`, `kr216_fs_read_only`, `kr216_fs_sandbox_escape`; the guest C wrappers `open`/`close`/`read`/`write`/`seek` live in `krc/targets/kr216/runtime/libc.c` and forward to those trampolines; `kr216_guest_file_io` opens/writes/seeks/reads a file under a temporary `--fs-root` and checks contents, EOF and errors. | **fixed for the file API and guest C wrappers 2026-12-02 (workstream B); guest stdio deferred - see §5** | Fit a minimal stdio if a later slice can prove it within 64 KiB; the file API is the shipped surface. |
| G-022 | kr232 had no block device or host filesystem; guest file calls answered -1 and `--fs-*` could not match kr32. | `vm/kr232/src/host_fs.{h,cpp}`, page-1 block device at `0xFFF01000`, SYS 35-39/52-57 through `kernel.s` + `fileio_full.s`; sandbox identical to kr32; rows `kr232_fs_read`, `kr232_fs_write`, `kr232_fs_quota`, `kr232_fs_read_only`, `kr232_fs_sandbox_escape`. | **fixed 2026-12-02 (workstream C)** - 32/32 kr232 rows in the integration build; the model cells are implemented and the last numbered-gap row is retired | — |
| G-023 | kr32 had host framebuffer presentation but no common `<krc/display.h>` guest display/input device, so the family display ABI existed only on kr216/kr232. | kr32 reserves SYS 60 for the family: R0 command/result, R1 canonical-block address, R2 byte length. `krc/targets/kr32/runtime/display.c` + `display_call.s` implement every v3 wrapper; `vm/kr32/src/vm/display_bridge.cpp` dispatches through `krcm::display::DisplayService` with guest-memory range checks for both `kr32 vm` and the `kr32 dbg` adapter (which owns a `TextDisplay` and a DISPLAY view); `LinkRuntime.cmake`/`krc_image` stage `display.kro`/`display_call.s`; `--display-input`/`--display-inputfile` feed the line editor and key queue; `--dump display` prints the common grid. KR32OS user programs reach the same device through the kernel: user vector 79 (`SYSCALL_DISPLAY`) validates the canonical block and its guest buffers against the user page tables and then issues SYS 60 from kernel mode (`kr32os/kernel/syscall.c`, `kr32os/libc/syscall.S`, `<kr32/sys.h>`). Rows `kr32_display_device`, `kr32_display_line_editor`, `kr32_display_input_keys`, `kr32_unit_test_adapter_display`, `kr32_os_display_syscall`, `kr32_os_display_screen`, `krc_link_kr32_display`, `krc_run_kr32_display`; binding documented in `vm/kr32/docs/display-abi.md`. | **fixed 2026-12-04** — 91/91 kr32-named rows on Windows Debug and Linux GCC Debug; `krdbg_unit` green on Windows and the kr32 DISPLAY golden row green on both; the two previously deferred modes are served and the kernel reserves only vector 79 | — |
| G-212 | There was no asserted uniformity matrix: shared options were tested per VM, so the same option could drift in output shape, default or diagnostic without a failing row. | `family_uniformity` row (`cmake/CheckFamilyUniformity.cmake`); `cli-contract.md` §9 records the guarantees and the only intended differences. | **fixed 2026-12-02 (R)** - the row runs in all six gate configurations; Windows Debug/Release and Linux gcc Debug/Release/clang Debug/sanitize are green at 1220/1218 rows | Keep the §9 table honest when a machine difference changes; extend the row when a new family surface appears. |

**Structural non-applicability** (recorded so it is not reopened; **named rejections
confirmed by the owner, 2026-12-01** — `migration.md` Q15): `--bios` on kr216/kr232 (no
BIOS), `--base`/`--flat` on kr216 (self-addressed image), `--user` on anything but kr232,
`--serial-input` on kr216/kr232 (kr32-only device), `--ram` on kr216/kr232 (fixed memory),
`--display-source` on kr216 (text only), `--keyboard-input` on kr216 (line editor only).
`--fs-*` is deliberately **not** in this list: kr216 (G-021) and kr232 (G-022) both implement
the host filesystem behind the family SYS surface and behave like kr32.

---

## 2. Build, test and tree gaps

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-106 | kr32 dead code: `threads.cpp`, unreferenced `cmake/Run*.cmake`, `tools/font8x16`, unreferenced examples. | `threads.cpp` gone; the two `Run*.cmake` files are used; the stale OS wrapper is deleted (G-107); the orphaned `tests/boundary/bad_ui.cpp` and the 11 unbuilt `examples/` files from `migration.md` §5.4 are deleted; the 13 buildable examples remain registered. `tools/font8x16` is deliberately retained as the provenance generator for the live `font10x20.h` but is no longer buildable (its font input was dropped). | **fixed 2026-12-02 (workstream A)** - the dead fixture/examples are removed; `font8x16` is deliberate retention, recorded as unbuildable | — |
| G-107 | kr32os `CMakeLists.txt` passed `-Kr32`, a parameter `build.ps1` no longer has (`-Krc`). | Stale standalone wrapper deleted; the root `vm/kr32/CMakeLists.txt` is the one OS build entry. | **fixed 2026-12-02 (workstream A)** | — |
| G-108 | kr32 OS images embedded physical source paths, so bytes varied by checkout location. | `kr32os/build.{ps1,sh}` pass `--source-root`; row `kr32_os_images_no_build_paths`; determinism row unchanged. | **fixed 2026-12-02 (workstream A)** | — |
| G-109 | kr216 dead check, exported config omissions, no `project(VERSION)`. | `cmake/CheckDisassembly.cmake` deleted; merged component has a version; config imports krcm::presenter. | **fixed 2026-12-02 (P2.2/P3)** | — |
| G-110 | kr216 had its own drifting gate with a missing doctor. | One gate for the tree (`scripts/gate-*.{ps1,sh}`); per-repo gates retired. | **fixed 2026-12-02 (P5, ab86063)** | — |
| G-111 | kr232 used undeclared options and a dead rebuild-compare check. | `KR232_BUILD_KERNEL` declared; drift rows use the in-tree tools. | **fixed 2026-12-02 (P3/P4)** | — |
| G-112 | Path-mapping and warnings policy was kr232-only. | Path map at each VM component and the shared per-component warning interfaces. | **fixed 2026-12-02 (P1/P2)** | — |
| G-113 | Compiler rows vanished without prebuilt VMs. | Root sets `KRC_*_VM` to in-tree generator expressions; configure fails if a VM is missing. | **fixed 2026-12-02 (P4, 55ed9a9)** | — |
| G-114 | Five package configs over one export set. | `krcm`/`krc` split with their own exports. | **fixed 2026-12-02 (P1)** | — |
| G-115 | `include/krc/version.h` includes generated `krc/version_stamp.h`, which was not installed and lacked the per-configuration `KRC_BUILD_TYPE` fallback. | `krc/CMakeLists.txt` installs the stamp and it defines `KRC_BUILD_TYPE` when no compiler definition is present. | **fixed 2026-12-02 (R)** - row `krc_install_version_header` installs a prefix, includes `krc/version.h`, compiles and runs it | — |
| G-116 | Vendored `krc-debug` duplicated the compiler decoder; per-adapter forced options; no DAP endpoint. | Vendored copy and option forcing are gone; the decoder is `krc::debug`. | **fixed 2026-12-02 (P3, 3910a85)**; a DAP endpoint remains a non-goal (owner Q4) | — |
| G-117 | Component test names collided. | Every row is component-prefixed (`kr216_*`, `kr232_*`, …); row table asserts it. | **fixed 2026-12-02 (P1/P5)** | — |
| G-118 | Row counts drifted across docs. | One measured table (`migration.md` §7.2) and `scripts/row-counts.tsv`, asserted by both gates. | **fixed 2026-12-02 (P5)** | — |
| G-119 | `krc` still carried the kr16 target. | No kr16 backend/asm/linker/runtime/sysroot rows; ADR 0076 records the removal. | **fixed 2026-12-02 (P1, 3959ff1)** | — |

---

## 3. Cross-cutting gaps

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-201 | Four LICENSE files were the same MIT text. | One root `LICENSE` (MIT) and `THIRD_PARTY_NOTICES.md`. | **fixed 2026-12-02 (P1, 7651521)** | — |
| G-202 | Duplicated third-party copies: doctest in `krc` and `vm/kr32`, stb_truetype in `debugger` and `vm/kr32`, fonts in three places, `font8x16`. | The unused `vm/kr32/third_party/stb` copy is deleted (and its provenance entry); the copies that remain exist because each component builds standalone, and `third_party_consistency` asserts doctest, the JetBrains Mono font, and the OFL licence texts are byte-identical across their copies. `font8x16` stays because `docs/terminal.md` and the P0 corpus cite it. | **fixed 2026-12-02 (R)** - drift is now impossible without a failing row | — |
| G-203 | `.gitattributes` disagreed on EOL. | One root `.gitattributes`; the component copy is deleted. | **fixed 2026-12-02 (R)** | — |
| G-204 | Huge duplicated doc/tracker history. | `docs/README.md` indexes the root documents; `krc/docs` and `debugger/docs` are imported history except the current `KrcKrldUserGuide.md`, `KRDbgUserGuide.md` and their task owners (P7). | **fixed 2026-12-02 (P7, e7f8fa6)** | — |
| G-205 | DevTemplate versions diverged and subtree precedence outranked a root file. | No `.dev-template.json` remains; component `AGENTS*.md` files are part of the quarantined imported trees. | **fixed 2026-12-02 (P7)** | — |
| G-206 | Hardcoded sibling and absolute paths. | No build file, script or test names a sibling checkout; historical docs are quarantined. | **fixed 2026-12-02 (P4/P7)** | — |
| G-207 | Linux gates built from `/mnt/c`. | One mirror tool (`scripts/kr-mirror.sh`); the Linux gate re-executes from the mirror. | **fixed 2026-12-02 (P5)** | — |
| G-208 | ARM64 gate: the old per-repository driver did not know the merged tree. | The merged presets are arch-neutral, and a native BitWhiz run at `9d43ed2` (with the `05cb983` ARM64 section-selection fix) passed `linux-gcc-debug` **1266/1266**, `linux-clang-debug` **1266/1266** and `linux-sanitize` **1264/1264** on a native checkout. The ARM64 table omits only the two x64-only path/font goldens (`krdbg_kr232_breakpoint_golden`, `krdbg_kr232_variables_golden`); `krdbg_unit` on ARM64 still runs the functional checks with goldens excluded. | **fixed — native ARM64 checks recorded in `krc/implementation.md` §Gate verification** | No code port was needed. Re-run the same three presets after a future boundary change; the two x64-only visual goldens stay x64 checks. |
| G-209 | kr32 was not on the shared CLI. | `vm/kr32/src/app.cpp` is the surface-2 app; kr32 ships `vm`/`dis`/`size`/`dbg`. | **fixed 2026-12-02 (P2.3, 617e587)** | — |
| G-210 | ISA docs were inconsistently named. | `vm/kr216/kr216-isa.md` and `vm/kr232/kr232-isa.md` share the VM-prefixed shape; `docs/README.md` indexes the tree. | **fixed 2026-12-02 (P7)** | — |
| G-211 | Guest paths were recorded against the old component root. | The staged builds pass `--source-root`/`--root-map`; the parity corpus and path rows are green. | **fixed 2026-12-02 (P4)** | — |
| G-213 | The krdbg settings panel edited and persisted values, but the presentation preferences did no useful work: the surface never read them. | Fixed by reading `ui.com_scrollback`, `ui.com_input_cap`, `ui.video_popout_width/height`, `ui.video_fit` and the new `ui.font_scale` at surface startup and after APPLY; the hard-coded 5000/4096/640x480 constants and local `video_fit` are gone. `vm.env` was retired (no guest environment exists). | **fixed 2026-12-02 (workstream D)** - the presentation provider row, the canvas font-scale row and the golden/screenshot rows cover the pipeline | — |
| G-214 | The krdbg UI font was too small: the four canvas faces were fixed at UI 14, UI bold 14, mono 15, mono small 13 px with no setting, and one font scale drove both the debugger and the guest DISPLAY. | `ui.font_scale` now sizes the debugger faces only (default 100%, range 50-200%); `ui.display_font_scale` sizes the guest DISPLAY grid, offscreen canvas, pop-out and display hit-testing independently (default 130%, range 50-200%). Both are shared, live Presentation settings; layout metrics follow the UI scale. Rows `canvas_font_scale_changes_the_metrics`, `canvas_font_scopes_measure_and_draw_independently`, `settings_presentation_preferences_are_shared`, `settings_old_stored_font_scale_keeps_its_value`, `surface_presentation_font_scales_default_to_100_and_130`, `surface_display_font_scale_applies_live_without_moving_the_ui`, `surface_ui_font_scale_changes_layout_but_not_the_display_metrics`, `surface_display_click_hit_test_uses_the_display_metrics`, `surface_display_popout_opens_at_the_display_scale_size`. | **fixed 2026-12-02 (workstream D); independent scales 2026-12-04** - settings dialog and main surface re-rendered; Windows/Linux goldens re-recorded | Keep standalone VM presenter font scaling separate; it has no font-scale control |
| G-215 | At `-O2` KR32 loop-carried named locals kept their frame homes, so simple loops emitted store/load round trips and one frame slot per SSA value. | The same-block forwarding pass removes repeated reads, and the new KR32 backend pass pins a proved loop shape (constant seed, linear body, single latch, no calls) in a callee-saved R8/R9/R10, saves/restores it, and emits a bridge `P <function> <name> R<n> <header> <exit>` location while every assignment still stores the frame home the `V` record names. `walk` frame 72->56 bytes, asm 49->45, counter-slot loads 3->0, locations 0->1; `setup_user_pages` index reads 3->0, image boots and runs bulkcheck. Range edges are exact: `W` bit 2 stays clear because the seed precedes the header and the latch store precedes the exit. Tests: `krc_link/run/dump_recorded_loop_local` rows plus range-edge/refusal unit cases. | **fixed 2026-12-02** | — |
| G-216 | KR32 compares against 1024 = 2^10 through a register because the inline immediate is signed 11-bit (-1024..1023); the compiler kept `index < 1024` instead of the equivalent `index <= 1023`, which fits. | `krc/src/backend/kr32_backend.cpp` now canonicalises an out-of-range compare literal one step in its predicate order when the neighbour fits (unsigned `x < 2^n` -> `x <= 2^n-1`, signed/negative forms guarded), in both ICmp and folded-CondBr paths; same-width integer `BitCast` constants fold in `krc/src/ir/passes.cpp`. Tests in `krc/tests/unit/test_toolchain.cpp`; pre-fast_WordFill paging loop goes from `MOV R1,#0x400; CMP R0,R1; JCC` to `CMP R0,#1023; JLS`, and fitting literals keep their form. `-O0` unchanged. | **fixed 2026-12-02** | — |
| G-217 | `kr32 dbg os` appeared to halt after `timer_init()`: the debugger stopped on the first hardware timer interrupt (vector 16, `trap_timer`) even though the kernel handled it. The kernel itself reached the shell with the timer enabled. | `vm/kr32/src/core/machine.cpp:1007-1019` delivers hardware IRQ line n as vector 16+n; `vm/kr32/src/adapter/kr32_adapter.cpp:560-575` treated every `FaultDelivered` as a debugger fault. Timer check: the timer-enabled OS reaches line 27 (`shell_run`) in 872,129 steps. | **fixed 2026-12-02** | The adapter maps a hardware-interrupt delivery (vector 16..31, `FaultKind::SoftwareInterrupt`) to `StopKind::Retired`; a software `INT` (32..255) still stops. `kr32_adapter_timer_interrupts_do_not_stop_the_debugger` runs 500,000 OS instructions and expects `Budget`, and `kr32 dbg os` no longer pauses at `trap_timer`. |
| G-218 | KR32 had no guest-visible generic bulk-memory operation: `memcpy`/`memset` were guest byte loops, and the graphics page only offers rectangle/surface commands. | Host now services SYSCALL **77 `mem_copy(dest, src, count)`** and **78 `mem_fill(dest, pattern, count, element_size)`** before the kernel vector table. The VM validates the whole virtual range page-by-page through the emulated MMU (caller mode/page tables) before moving anything; invalid ranges answer `-EFAULT`, bad element size/overflow answer `-EINVAL`, copy is memmove-safe and fill repeats the low 1/2/4 bytes. `krc/targets/kr32/runtime/libc.c` uses the calls above 64 bytes; `vm/kr32/docs/host.md` is normative. Rows: `kr32_unit_test_bulk_memory`, `kr32_run_c_bulk_memory`, `kr32_os_bulk_memory`; the bare-VM frame move runs in 17,793 ticks. | **fixed 2026-12-02** | — |
| G-219 | KR232's host blitter already performs generic copy/fill, but it was kernel-only and no guest hypercall exposed it; kernel `memcpy`/`memset` and the C runtime remained byte loops. | SYSCALL **25 `blit_copy(dst, src, len)`** and **26 `blit_fill(dst, value, len, unit)`** now validate both user ranges (including wrap) before programming the page-11 blitter; refused calls answer -1 and move nothing, accepted calls return the blitter STATUS. `libc_user.c` routes `memcpy`/`memmove`/`memset` through them above 32 bytes; kernel-mode `libc.c` programs page 11 directly. `vm/kr232/kr232-devices.md` §10/§14 record the ABI; rows `kr232_kernel_blit` (1.9 MB through one call) and `kr232_blit_kernel` cover it. | **fixed 2026-12-02** | — |
| G-220 | KR32 had a complete LL/SC/FENCE VM and ISA but no compiler/assembler surface: `krc` did not assemble 0x46–0x48, rejected `_Atomic`, shipped an `#error` `<stdatomic.h>`, and could not compile `kr32/thread.hpp`; the gap was absent from this register. | `krc/src/asm/kr32_{encoder.h,assembler.cpp}` now assemble `LL`/`SC`/`FENCE`; `krc/src/ir/ir.{h,cpp}` and `krc/src/backend/kr32_backend.cpp` provide raw LL/SC/FENCE, seq_cst atomic, runtime-lock and syscall intrinsics; `krc/src/frontend` + `krc/src/irgen` implement `_Atomic`, `__builtin_ll/sc/fence`, `__atomic_*`, `__builtin_kr32_syscall`, `<stdatomic.h>` and C++ `<atomic>` for 1/2/4/8-byte integers, 4/8-byte floating types and 4-byte pointers; `krc/sysroot/kr32/include/kr32/thread.hpp` and `vm/kr32/include/kr32/thread.hpp` are byte-identical krc-compatible copies; runtime lock helpers are in `krc/targets/kr32/runtime/libc.c`. Rows: `krc_asm_kr32_atomics`, `krc_run_kr32_atomics`, 11 atomic C/C++ link/run pairs plus `atomic_syscall_compile`, and `krc_tests`/`krdbg_kr32_unit`; `migration.md` §7.2 records 1294 default / 1292 sanitize rows. | **fixed 2026-12-14 (D-061, ADR 0079)** — all 1294 Windows Debug rows, Linux gcc/clang and sanitize plus ARM64 GCC gates green. | — |
| G-221 | Aggregate atomic objects were rejected: `_Atomic struct`/`union`, C++ `std::atomic<aggregate>` and `_Atomic` fields whose type exceeds 8 bytes had no supported-atomic-type path, and `<atomic>` had no aggregate specialization. | `krc/targets/kr32/runtime/libc.c` adds the byte load/store/exchange/compare-exchange helpers under the existing hash lock; `Sema::is_supported_atomic_type` admits trivially copyable records; IRGen lowers aggregate atomics to those helpers (`is_aggregate_atomic_ir_type`, `emit_atomic_byte_call`), derives a compare bit-mask from Sema's member layout (`atomic_compare_mask`, `mark_atomic_record_bits`) so compare-exchange ignores whole-byte, bit-field and union trailing padding, maps a union's IR type to one coverage field (`map_record`), and handles union initializers/constant images; `<atomic>`'s primary template is the aggregate instance with explicit scalar specializations and a pointer partial specialization. Rows `krc_link/run_atomic_aggregate_kr32`, `krc_link/run_atomic_padding_kr32`, `krc_link/run_cxx_atomic_aggregate_kr32`, `krc_c_atomic_aggregate_fetch_rejected`, and the `test_irgen.cpp` aggregate and padding-mask cases. | **fixed 2026-12-14 (ADR 0079)** | ADR 0079 decisions 3 and 4; all 41 atomic CTest rows, 668/668 `krc_tests`, the 380-row broad record/call set and the full Windows Debug suite (1388/1388) pass; sanitize unit 668/668 and atomic+`record_return_member` rows 45/45 pass with no leak report. Aggregate fetches stay rejected by design; union interior bytes and padding bits inside scalar members stay conservatively compared, and cast/assignment pointer-expression fallbacks remain (ADR 0079 limits). |
| G-222 | Three C++ `<atomic>` standard deviations remained: `std::atomic<long double>` was absent (a multi-word full specialization did not match), copying an `std::atomic<T>` was not deleted, and `atomic_flag` members and the free helpers shared one mangled symbol so emission order was load-bearing. | Class-template specialization heads keep token spacing and match by resolved type; conversion operators derive their return type from the name (`Sema::adjust_conversion_return_type`); the header's copy constructor and copy assignment are deleted and selected/diagnosed by constructor and assignment ranking; `mangle_method` emits `atomic_flag` members as `atomic_flag__test`/`_test_and_set`/`_clear`. Rows `krc_link/run_cxx_atomic_long_double_kr32`, `krc_cxx_atomic_copy_ctor_deleted`, `krc_cxx_atomic_aggregate_copy_ctor_deleted`, `krc_cxx_atomic_copy_assign_deleted`, `krc_cxx_atomic_aggregate_copy_assign_deleted`, the `test_irgen.cpp` atomic_flag symbol case, and the `cxx_atomic.cpp` pointer conversion checks. Sema's trivial-copyability check (`record_is_trivially_copyable`) now follows the user-provided/eligible rules: converting constructors and assignments and defaulted or deleted same-record copy/move members are accepted, while user-provided same-record copy/move members and user-provided or deleted destructors are rejected; tests in `test_sema.cpp`, the `Convertible` cases in `cxx_atomic_aggregate.cpp`, and the `krc_cxx_atomic_user_copy_rejected` row. | **fixed 2026-12-14 (ADR 0079)** | ADR 0079 decisions 4, 7 and 8; see `krc/sysroot/include/atomic` for the primary/scalar/pointer split and the updated `cxx_atomic.cpp`, `cxx_atomic_long_double.cpp`; residual conservative cases are listed in ADR 0079 limits. |
| G-223 | Atomic access detection was conservative: calls through function pointers, member calls on call-result bases, overloaded methods whose return types differ and `T*&` reference-to-pointer returns could lower non-atomically; only declared bindings, members, pointer returns, reference returns and direct pointer/reference casts were recognized. | `krc/src/irgen/c_irgen_expressions.cpp` resolves the call-result frontend type through `call_result_frontend_type`, `record_of_expression`, `expression_frontend_type` and `references_atomic_pointer` before choosing an atomic or a plain access. Sema now caches every call expression's result type while analysing it (`expression_types_`), and `call_result_frontend_type` asks that cache first, so a call through a local functor's `operator()` also resolves; the shape-based resolver remains the fallback for call nodes Sema did not analyse. The positive and negative cases are pinned by `test_irgen.cpp` "Atomic access follows function pointers, call-result bases and overloaded returns" (including a `Functor` read and write and plain pointers staying plain loads/stores). | **fixed 2026-12-14 (ADR 0079)** | ADR 0079 decision 6. The four shapes named here and functor calls are resolved; a call node Sema never analysed, or a pointer expression whose type still cannot be derived, falls back to a plain access. |
| G-224 | A failed class-template instantiation leaked its Type/RecordInfo graph under ASan. It surfaced when the aggregate atomic rejection test instantiated `std::atomic<Pair>`. A failed instantiation inside a function returned before code generation, so `break_cycles` never ran, and `~Sema` cleared only record members; the record's method types kept the RecordInfo cycle alive. A successful local instance was also missed by the scope walk in `break_cycles` once its tag scope was popped. | `Sema::~Sema` clears every record's members, methods and base; `break_cycles` walks every live record in `record_infos_` rather than live scope tags. The failed-instantiation regression is `krc/tests/fixtures/c/atomic_nontrivial_aggregate.cpp` (`std::atomic<Owned>` inside a function) and the `test_irgen.cpp` failed-template check, alongside the restored positive `std::atomic<Pair>` compile test in the same case. Sanitize evidence: `linux-sanitize` `krc_tests` 660/660 with no leak report; reverting the teardown reproduces `AddressSanitizer: 139244 byte(s) leaked in 810 allocation(s)` through `instantiate_class_template`. | **fixed 2026-12-14 (ADR 0079)** | ADR 0079 decision 8. A successful local instance also releases its record at teardown; the leak probe is recorded in ADR 0079 Evidence. |
| G-225 | KR216 polymorphic class layout hardcoded a four-byte vptr: `member_offsets`/`size_of`/`align_of` in `krc/src/frontend/sema.cpp` placed the first data member at offset 4 even though KR216 pointers and its vptr are two bytes. A base class with a data member therefore stored `code` outside the object and over its saved frame pointer; the full C++ exception fixture trapped in `__krc_eh_walk` at `0x02B1` (exit 126) with and without GC. | `krc/src/frontend/sema.cpp` now derives the polymorphic vptr size and alignment from `profile_.pointer_bits / 8`; KR32/KR232 (4-byte pointers) are unchanged. Row `krc_run_kr216_exceptions` runs the full fixture on KR216 and expects 42. | **fixed 2026-12-14** | Any other layout code assuming a four-byte vptr should use the target pointer size; see G-226 for the remaining project-builder fallback issue. |
| G-226 | KR232 debugger/project full-runtime fallback linked prebuilt narrow package objects into a large far-call image; native stng failed with a rel16 overflow from `.text.cons_putc` to `__kr232_syscall6`, while the external `build.cmake` recipe compiled packages with `--far-calls` and passed. | `krc/CMakeLists.txt` stages seven far-call package copies under `kr232/lib/debug-runtime/far` and the install rule carries them; `project_builder.cpp`/`build_chain.cpp` switch to those packages for the full-runtime fallback only, keeping narrow packages for the fileio-first attempt. New rows `krdbg_kr232_stng_native` and `krdbg_kr232_stng_external` build/load both paths; native image 1,297,849 B with `.text.cons_putc` at 0x13664 and `__kr232_syscall6` at 0x3a0. Removing the far directory makes the native row fail. | **fixed 2026-12-14 (task-121)** | Prefixes must be refreshed to carry `debug-runtime/far`; an old prefix still falls back to narrow packages. `BuildAndRunKr232` full-fixture rows stay on the narrow package directory because they do not overflow. |
| G-227 | Data member access on a record returned by a call miscompiled: `make().b` or `slot.load().first` read the wrong word and could fault, although member calls on call-result bases worked. The atomics work resolved call-result bases for atomic lvalue detection but did not repair ordinary member loads/stores. | `emit_member_lvalue`'s `CallExpression` base branch treated a by-value record result as an address and cast the returned struct value to a pointer, so the member was read through the first word; IRGen's `emit_lvalue` already materialises a by-value call (or overloaded operator) result into `call.temp`/`operator.temp` and returns the referent's pointer for a reference-returning call (ADR 0036). The member base now goes through `emit_lvalue`, so direct calls, member calls returning records, member calls on call-result bases, nested record members, reference-returning calls and function-pointer calls returning a record or its reference all address the right object (`emit_lvalue` unwraps a reference-returning function-pointer call from the frontend result type, since its callee has no AST binding for `reference_result`). Unit case `test_irgen.cpp` "Member access on a call-returned record reads the value's temporary"; fixtures `record_return_member.c` and `cxx_record_return_member.cpp`; the atomic shape `slot.load().first` is covered in `cxx_atomic_aggregate.cpp` and the aggregate unit case. Rows `krc_link/run_record_return_member_kr32` and `krc_link/run_cxx_record_return_member_kr32`. | **fixed 2026-12-14** | `krc/src/irgen/c_irgen_expressions.cpp` member base lowering; ADR 0036 amended 2026-12-14. 661/661 unit cases (7919 assertions), 42/42 G-227+atomic rows, 320/320 broad record/call rows and 1340/1340 full Windows Debug rows pass; sanitize unit 661/661 and G-227+atomic 42/42 pass with no leak report. A member base that is neither an lvalue nor a call/operator result (e.g. a by-value cast) still has no address; that remains a front-end-level limitation, not a wrong read. |
| G-228 | Conditional-expression bit-field result does not carry width promotion: on KR216 `~(cond ? x.ub : y.ub)` with `y.ub = 2` returns 65533 instead of -3, because the conditional result type comes from Sema's declared type. | Reproducer in the Batch 1 residual notes in `krc/implementation.md` (task-176); bit-field unary/inc direct operands are fixed. | open | Carry bit-field width metadata through conditional/Select result typing and promotion; compiler workstream. |
| G-229 | Non-atomic floating `++`/`--` fails the IR verifier with `integer constant has a non-integer type` (pre-existing; Batch 1 covered bitfields and C `_Bool` only). | task-176 residual notes in `krc/implementation.md`; no fixture yet. | open | Add a floating increment/decrement lowering or reject it with a front-end diagnostic; compiler workstream. |
| G-230 | Sema binary-expression typing still uses the pre-existing simplified mixed signed/unsigned `usual_arithmetic` rule, while the constant evaluator now uses exact C conversions (`integer_common_type`). | Batch 1 task-177 residual notes; unary/promotion paths are correct. | open | Unify Sema binary typing with the exact common-type logic; compiler workstream. |
| G-231 | `argument_type()` lacks unary over binary/conditional operands and direct non-unary member arguments (unary over literal/identifier/cast/enum/sizeof/subscript/member/pointer/bitfield is covered). | Batch 1 task-177 residual notes; unit cases in `test_sema.cpp`. | open | Extend `argument_type()` for those expression shapes; compiler workstream. |
| G-232 | Huge unsuffixed literal parsing above `INT64_MAX` without a suffix (e.g. `0xFFFFFFFFFFFFFFFF`) is unchanged from the pre-existing behavior. | Batch 1 task-177 residual notes. | open | Decide the ULL/overflow diagnostic and apply it in literal typing; compiler workstream. |


---

## 4. Adding a gap

```
| G-0nn | <one sentence: what is missing> | <file:line, count, or document> | open | <what would close it, and which workstream> |
```

---

## 5. Design proposals for the remaining large gaps

These are designs the workstream decided under the owner's autonomy grant (2026-12-02);
they are recorded for review rather than left implicit in code.

### G-022 — kr232 block device and host filesystem (workstream C, implemented 2026-12-02)

kr232 has no device behind file calls today (`fileio_full.s` answers -1). The uniform
surface mirrors kr32's host calls: **SYS 35 open, 36 close, 37 read, 38 write, 39 seek,
52 unlink, 53 rename, 54 stat, 55 truncate, 56 getcwd, 57 chdir**, routed through the
reserved block-device page (`0xFFF01000`, page 1) with a
command/LBA/count/buffer/status register block. The host side is the same sandbox as
kr32: `--fs-root` confinement, `--fs-quota`, `--fs-read-only`, and an escape attempt is a
host error, not a silent clamp.

Implementation surface: `kernel.s` SYSCALL dispatch, the machine SYS handler and block
device, `fileio_full.s` stubs, `kr232-devices.md` register/assignment documentation, and
six `kr232_fs_*` rows (read, write, quota, read-only, escape, and the persistence/assignment
rule). Implemented in the same run: the SYS surface, page-1 registers, kernel dispatch and
sandbox are live and the five fs rows pass.

### G-021 — guest stdio deferral (workstream B, recorded)

kr216's host filesystem ships the file API (SYS 35 open / 36 close / 37 read / 38 write /
39 seek) inside the 64 KiB address space. Guest stdio (`fopen`/`fread`/`fwrite`/`fclose`,
printf-to-file) was deliberately not attempted: the fit risk was the reason the owner split
the gap, and adding it would eat the remaining space for a feature the file API already
covers. The decision and the SYS surface are recorded in `vm/kr216/kr216-isa.md` §13.1 and
its deferred list; a later slice can add stdio if it proves the fit. The five thin C wrappers (`open`, `close`, `read`, `write`, `seek`) in `krc/targets/kr216/runtime/libc.c` forward to the `__krc_file_*` trampolines, so a guest including `<unistd.h>` or `<krc/host.h>` links; `kr216_guest_file_io` exercises them end to end under a temporary `--fs-root`, and its host-side runner checks the file the guest wrote.

---

## 6. Closure summary (2026-12-02)

The gap-closure run that followed the owner's uniformity principle closed: G-002, G-003,
G-004, G-005, G-006, G-008, G-009, G-010, G-011, G-012, G-014, G-017, G-019, G-020, G-021
(file API and guest C wrappers), G-022, G-106, G-107, G-108, G-109, G-110, G-111, G-112,
G-113, G-114, G-115, G-116, G-117, G-118, G-119, G-201, G-202, G-203, G-204, G-205, G-206,
G-207, G-209, G-210, G-211, G-212, G-213, G-214, G-215, G-216, G-217, G-218, G-219.

Still open or explicitly not closed:

- **G-021 — guest stdio.** The file API and the five guest C wrappers ship; stdio is
  deferred for the 64 KiB address space, recorded in §5 and `vm/kr216/kr216-isa.md` §13.1.
- **G-208 — ARM64 gate.** Fixed: ARM64 runs at `9f1830a`, `93ecebf` and `fae2874`
  cover Bitsmack's four rows and Bitscratch's debug/release/sanitize rows. Bitsmack
  and Bitscratch are currently working on another project, so Batch 1 ARM64
  verification is deferred; the Windows gate is the Batch 1 acceptance gate.
- **G-228 through G-232** are the Batch 1 residual findings recorded above; none
  blocks the Batch 1 Windows gate.

Evidence of closure: Batch 1 passed the clean Windows gate at `9000d54`
(1490/1490 Debug and Release, canonical Windows refreshed); the last ARM64
evidence is 1472 default / 1470 sanitize rows at `93ecebf`, with Bitscratch's
Clang 14 sanitize build at `fae2874`; Linux x64 host builds remain deferred. `cli-contract.md` §4/§9 records the current surface and the intended
machine differences.
