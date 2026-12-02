# Gap register — findings from the migration and CLI design

**Status:** living document, updated 2026-12-02 against the merged tree.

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

**Retired with kr16** (IDs not reused): G-001 (kr16 display), G-007 (kr16 console input),
G-013 (kr16 `build`), G-016 (per-VM budget unit), G-018 (kr16 pacing), and the kr16
build/test rows G-101–G-105. They live on in the old repository's history.

---

## 1. CLI and machine capability gaps (the `—` cells that are work)

A `✓` in `cli-contract.md` §4 is implemented. Each open row here is a cell that needs
machine or front-end work.

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-002 | kr32 had no display presentation: `--display`, `--screenshot`, `--display-source` were gap cells and the engine only wrote a headless transcript. | `vm/kr32/src/display.{h,cpp}` present the FramebufferDevice through `krcm::presenter`; `vm/kr32/src/{app,vm_run}.cpp` wire the options; rows `kr32_display_screenshot`, `kr32_dump_frame_hash`, `kr32_display_window_smoke`. | **fixed 2026-12-02 (workstream A)** — 56/56 kr32 rows in the integration build | — |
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
| G-021 | kr216 had no host filesystem; SYS 0-5 were console/display, so `--fs-*` could not match kr32, and the 64 KiB address space is a fit risk for stdio. | `vm/kr216/src/host_fs.{h,cpp}` plus SYS 35 open / 36 close / 37 read / 38 write / 39 seek (trampolines in `krc/targets/kr216/runtime/syscalls.s`); containment/quota/read-only match kr32; rows `kr216_fs_read`, `kr216_fs_write`, `kr216_fs_quota`, `kr216_fs_read_only`, `kr216_fs_sandbox_escape`. | **fixed for the file API 2026-12-02 (workstream B); guest stdio deferred - see §5** | Fit a minimal stdio if a later slice can prove it within 64 KiB; the file API is the shipped surface. |
| G-022 | kr232 had no block device or host filesystem; guest file calls answered -1 and `--fs-*` could not match kr32. | `vm/kr232/src/host_fs.{h,cpp}`, page-1 block device at `0xFFF01000`, SYS 35-39/52-57 through `kernel.s` + `fileio_full.s`; sandbox identical to kr32; rows `kr232_fs_read`, `kr232_fs_write`, `kr232_fs_quota`, `kr232_fs_read_only`, `kr232_fs_sandbox_escape`. | **fixed 2026-12-02 (workstream C)** - 32/32 kr232 rows in the integration build; the model cells are implemented and the last numbered-gap row is retired | — |
| G-212 | There was no asserted uniformity matrix: shared options were tested per VM, so the same option could drift in output shape, default or diagnostic without a failing row. | `family_uniformity` row (`cmake/CheckFamilyUniformity.cmake`); `cli-contract.md` §9 records the guarantees and the only intended differences. | **fixed 2026-12-02 (R)** - the row runs in all six gate configurations; Windows Debug/Release and Linux gcc Debug/Release/clang Debug/sanitize are green at 1211/1209 rows | Keep the §9 table honest when a machine difference changes; extend the row when a new family surface appears. |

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
| G-106 | kr32 dead code: `threads.cpp`, unreferenced `cmake/Run*.cmake`, `tools/font8x16`, unreferenced examples. | `threads.cpp` gone; only the two referenced `Run*.cmake` remain; the stale OS wrapper is deleted (G-107); `tools/font8x16` and the remaining examples are referenced by docs/P0 corpus. | **partly fixed 2026-12-02 (workstream A)** - no provably-dead artifact remains; the retained files are cited | Re-check after the terminal/P0 corpus references are revised, then drop or keep deliberately. |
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
| G-204 | Huge duplicated doc/tracker history. | `docs/README.md` indexes the root documents; `krc/docs` and `debugger/docs` are quarantined as imported history (P7). | **fixed 2026-12-02 (P7, e7f8fa6)** | — |
| G-205 | DevTemplate versions diverged and subtree precedence outranked a root file. | No `.dev-template.json` remains; component `AGENTS*.md` files are part of the quarantined imported trees. | **fixed 2026-12-02 (P7)** | — |
| G-206 | Hardcoded sibling and absolute paths. | No build file, script or test names a sibling checkout; historical docs are quarantined. | **fixed 2026-12-02 (P4/P7)** | — |
| G-207 | Linux gates built from `/mnt/c`. | One mirror tool (`scripts/kr-mirror.sh`); the Linux gate re-executes from the mirror. | **fixed 2026-12-02 (P5)** | — |
| G-208 | ARM64 gate knew the multi-repository layout. | `kr232/scripts/check-arm64.ps1` stayed in the frozen repository; ARM64 testing is suspended by the owner (2026-12-01). | **deferred — owner suspension** | Port to the merged tree if/when the suspension lifts; the presets exist but are unproven on ARM64. |
| G-209 | kr32 was not on the shared CLI. | `vm/kr32/src/app.cpp` is the surface-2 app; kr32 ships `vm`/`dis`/`size`/`os`. | **fixed 2026-12-02 (P2.3, 617e587)** | — |
| G-210 | ISA docs were inconsistently named. | `vm/kr216/kr216-isa.md` and `vm/kr232/kr232-isa.md` share the VM-prefixed shape; `docs/README.md` indexes the tree. | **fixed 2026-12-02 (P7)** | — |
| G-211 | Guest paths were recorded against the old component root. | The staged builds pass `--source-root`/`--root-map`; the parity corpus and path rows are green. | **fixed 2026-12-02 (P4)** | — |
| G-213 | The krdbg settings panel edited and persisted values, but the presentation preferences did no useful work: the surface never read them. | Fixed by reading `ui.com_scrollback`, `ui.com_input_cap`, `ui.video_popout_width/height`, `ui.video_fit` and the new `ui.font_scale` at surface startup and after APPLY; the hard-coded 5000/4096/640x480 constants and local `video_fit` are gone. `vm.env` was retired (no guest environment exists). | **fixed 2026-12-02 (workstream D)** - the presentation provider row, the canvas font-scale row and the golden/screenshot rows cover the pipeline | — |
| G-214 | The krdbg UI font was too small: the four canvas faces were fixed at UI 14, UI bold 14, mono 15, mono small 13 px with no setting. | Fixed with the `ui.font_scale` presentation setting (default 115%, range 100-160%) read by the canvas; layout metrics (rows, status bar, settings dialog footer/list) now follow the text metrics so the larger type does not collide. | **fixed 2026-12-02 (workstream D)** - settings dialog and main surface re-rendered at 1440x900 and checked; screenshot goldens re-recorded | — |
| G-215 | At `-O2` KR32 loop-carried named locals keep their frame homes, so simple loops emit store/load round trips and one frame slot per SSA value; `setup_user_pages` in the kernel carries a 120-byte frame for four local variables. | `krc/src/ir/mem2reg.cpp:319` (`promote_cross_block_allocas` excludes recorded allocas unconditionally), `krc/src/ir/passes.cpp:349` (`is_promotable` requires every load/store in the alloca's defining block); `user.c:44-48` at `-O2` keeps `%index.addr`; `krc --dump-stats` reports 57 instructions, 8 blocks, 120-byte frame. Also `%retype = bitcast i32 0 to i32` survives the optimiser and costs one more frame temp. | open | Give KDBG a register-location record so recorded allocas can be promoted across blocks, or add a recorded-slot load/store forwarding pass that keeps the debug home while removing the loop round trips. Close when `setup_user_pages` emits no `index` frame round trip and the krc/debugger gates stay green. |
| G-216 | KR32 compares against 1024 = 2^10 through a register because the inline immediate is signed 11-bit (-1024..1023) and the IR keeps `index < 1024` instead of an equivalent `index <= 1023`, which would fit. The paging loop therefore emits an 8-byte `MOV R1,#0x400` plus `CMP R0,R1` instead of one inline-compare sequence. | `krc/src/backend/kr32_backend.cpp:111-124` (`fits_inline_literal` signed 11-bit, out-of-range constants deliberately register-form) and `:2492-2499` (ICmp lowering); `vm/kr32/kr32os/kernel/user.c:45`; disassembly `0x221D4` `MOV R1,#0x00000400`, `0x221DC` `CMP R0,R1`. | open | Canonicalise unsigned `x < 2^n` to `x <= 2^n-1` (and the signed forms where overflow allows) before inline-literal selection, or teach ICmp/ALU operands to use an extension word. Close when the paging loop emits `CMP R0,#1023` or one 8-byte `CMP R0,#1024` with no MOV temp. |
| G-217 | `kr32 dbg os` appeared to halt after `timer_init()`: the debugger stopped on the first hardware timer interrupt (vector 16, `trap_timer`) even though the kernel handled it. The kernel itself reached the shell with the timer enabled. | `vm/kr32/src/core/machine.cpp:1007-1019` delivers hardware IRQ line n as vector 16+n; `vm/kr32/src/adapter/kr32_adapter.cpp:560-575` treated every `FaultDelivered` as a debugger fault. Timer check: the timer-enabled OS reaches line 27 (`shell_run`) in 872,129 steps. | **fixed 2026-12-02** | The adapter maps a hardware-interrupt delivery (vector 16..31, `FaultKind::SoftwareInterrupt`) to `StopKind::Retired`; a software `INT` (32..255) still stops. `kr32_adapter_timer_interrupts_do_not_stop_the_debugger` runs 500,000 OS instructions and expects `Budget`, and `kr32 dbg os` no longer pauses at `trap_timer`. |
| G-218 | KR32 has no guest-visible generic bulk-memory operation: `memcpy`/`memset` are guest byte loops, and the graphics page only offers rectangle/surface commands. Moving a frame or image buffer therefore costs millions of VM instructions where the host could do one `memmove`/`memset`. | `vm/kr32/kr32os/kernel/syscall.h:18-29` (calls 64-76, no bulk memory), `vm/kr32/kr32os/kernel/syscall.c:124-163` (dispatch), `vm/kr32/docs/devices.md:170-174` (page 9 has `FILL_RECT`/`COPY_RECT`/`COPY_RECT_STRIDED`, not generic RAM copy), `krc/targets/kr32/runtime/libc.c:1526`/`:1569` (byte-loop `memcpy`/`memset`), `vm/kr32/docs/devices.md:201-205` (aperture is word-at-a-time through the device bus). | open | Add host-side bulk copy/fill reachable from the guest (new syscall numbers or a memory-blit device), validating the whole virtual range before moving; copy has `memmove` semantics, fill supports 1/2/4-byte patterns, and small sizes stay inline. Close when a guest image-upload test moves a frame-sized buffer without a guest byte loop and the new row covers the rejected-range cases. |
| G-219 | KR232's host blitter already performs generic copy/fill, but it is kernel-only and no guest hypercall exposes it; kernel `memcpy`/`memset` and the C runtime remain byte loops. | `vm/kr232/kr232-devices.md:376-413` (blitter page 11, memmove copy, byte/word fill, range checks), `vm/kr232/src/devices.cpp:454` (`run_blitter`), `vm/kr232/targets/kr232/kernel/kernel.s:28` (call table has no generic copy/fill; 16-24 are graphics/input), `krc/targets/kr232/runtime/libc.c:22-39` (byte loops "for now"). `gfx_upload`/`gfx_copy_rect` only cover surface geometry. | open | Expose two calls (25/26 are free) for bulk copy/fill: validate both user ranges before programming the blitter, return the blitter status/error, and route `memcpy`/`memset` through them above a small-copy threshold. Close when a user test moves a frame-sized buffer through one SYSCALL and a rejected range leaves memory unchanged. |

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
its deferred list; a later slice can add stdio if it proves the fit.

---

## 6. Closure summary (2026-12-02)

The gap-closure run that followed the owner's uniformity principle closed: G-002, G-003,
G-004, G-005, G-006, G-008, G-009, G-010, G-011, G-012, G-014, G-017, G-019, G-020, G-021
(file API), G-022, G-106 (partly), G-107, G-108, G-109, G-110, G-111, G-112, G-113, G-114,
G-115, G-116, G-117, G-118, G-119, G-201, G-202, G-203, G-204, G-205, G-206, G-207, G-209,
G-210, G-211, G-212.

Still open or explicitly not closed:

- **G-021 — guest stdio.** The file API ships; stdio is deferred for the 64 KiB address
  space, recorded in §5 and `vm/kr216/kr216-isa.md` §13.1.
- **G-106 — kr32 dead code.** No provably-dead artifact remains; `tools/font8x16` and the
  remaining examples are cited by docs/P0, so they stay until those citations change.
- **G-208 — ARM64 gate.** Deferred at the owner's suspension (2026-12-01).
- **G-213, G-214 — krdbg settings usefulness and font size.** Registered 2026-12-02 from
  the owner's review; workstream D, next steps in their rows.
- **G-215 — KR32 loop-carried named locals at -O2.** The kernel paging loop keeps its
  `index` slot and per-value temporaries; see the row for evidence and the closure path.
- **G-216 — KR32 1024-bound compare.** The paging loop's bound 1024 is one past the
  signed 11-bit inline maximum; see the row for the missing canonicalisation/extension
  operand.
- **G-218 — KR32 bulk memory.** No guest `memcpy`/`memset` hypercall; graphics
  commands are surface geometry only.
- **G-219 — KR232 blitter ABI.** The host blitter exists but has no user syscall;
  the runtime still loops over bytes.

Evidence of closure: six gate configurations green at 1211 default / 1209 sanitizer rows
(Windows Debug/Release, Linux gcc Debug/Release, clang Debug, ASan/UBSan), the release
archives rebuilt and `verify-release` passes on the packaged tools, and `cli-contract.md`
§4/§9 records the current surface and the intended machine differences.
