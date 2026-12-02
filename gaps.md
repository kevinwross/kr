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
- **Workstreams:** **A** kr32, **B** kr216, **C** kr232, **R** root/integration (the root
  owns `krcm/src/surface2/`, the schema golden, `cli-contract.md`, `scripts/row-counts.tsv`
  and this file; workstream owners never edit those).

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
| G-002 | kr32 has no display presentation: `--display`, `--screenshot`, `--display-source` are gap cells and the engine only writes a headless transcript. | `krcm/src/surface2/spec.cpp` (`kGapDisplayNote` cells); `vm/kr32/src/vm_run.cpp` has no presenter path. | **open — workstream A** | Wire `krcm::presenter` into `kr32`'s `vm`/`os` run path with the same window/null/screenshot semantics and defaults as kr216/kr232; declare the cells implemented; rows for window-agnostic screenshot/hash. |
| G-003 | kr216 has no trace output, so `--trace`/`--dump` trace kinds have no format. | `krcm/src/surface2/spec.cpp` (`kGapTraceNote` cells); `vm/kr216/src/vm_run.cpp` has no trace instrumentation. | **open — workstream B** | Add the family trace format (instruction address/word, register deltas, same shape as kr32/kr232) to the kr216 engine; declare the cells implemented; one row per trace kind. |
| G-004 | kr216 reports no execution totals, so `--stats` is empty. | Same engine; `Stats` fields remain zero. | **open — workstream B** | Count instructions and cycles in the kr216 machine and fill `Stats` in the family shape (same fields, same driver print). |
| G-005 | kr216 had no `size` command and no introspection path. | `vm/kr216/src/commands.cpp:77` (`run_size`); row `kr216_size_command`. | **fixed 2026-12-02 (P2.2)** | — |
| G-006 | `--dump disassembly` was absent on kr232. | `krcm/src/surface2/spec.cpp` kr232 dump values now include `disassembly`; `vm/kr232/src/{app,commands,vm_run}.cpp` map it to the family listing shape. | **fixed 2026-12-02 (workstream C)** — row `kr232_vm_disassembly`, 27/27 kr232 rows in the integration build | — |
| G-008 | kr232's console/keyboard devices were unwired. | Closed row. | **fixed 2026-12-02 (d172189, db3d6b2)** | — |
| G-009 | `--display-dump`/`--transcript` were two names for one concept. | `src/app.cpp` dump handling on both VMs. | **fixed 2026-12-02 (P2.1/P2.2)** | — |
| G-010 | Shipped `-dis` executables instead of a command. | No `kr216-dis`/`kr232-dis` target in the tree; `dis` rows on both. | **fixed 2026-12-02 (P2.2/P4, 55ed9a9)** | — |
| G-011 | Three front ends and three diagnostic dialects. | `krcm::surface2` + `krcm::app`; `cli-contract.md` in force. | **fixed 2026-12-02 (P2.1–P2.3)** | — |
| G-012 | Bare command-less invocation and executable-level help. | Every VM requires the command; `krcm::app_entry` owns `main()`. | **fixed 2026-12-02 (P2.1–P2.3)** | — |
| G-014 | Compiler rows built VM command lines by hand and pointed at `kr232-dis.exe`. | `krc/cmake/BuildAndRun*.cmake`, `Run*Image.cmake`; `KRC_KR232_DIS` deleted. | **fixed 2026-12-02 (P4, 55ed9a9)** | — |
| G-017 | krdbg's launcher hard-codes option lists instead of reading the schema. | The user-facing launcher is now `<vm> dbg`, built from the surface-2 model and typed `Reader`; `krdbg_demo` keeps only harness flags. | **fixed 2026-12-02 (D3, 716714c)** | — |
| G-019 | kr232 built its kernel and fixtures twice: `kr232_kernel` with `krc image`, `BuildKr232Fixtures` with `krld`. | `vm/kr232/CMakeLists.txt`; `cmake/BuildKr232Fixtures.cmake`; `cmake/CheckKr232FixtureDrift.cmake`. | **fixed 2026-12-02 (workstream C)** — one `krc image` builder; `kr232_fixture_drift` rebuilds and SHA-compares every image including the kernel | — |
| G-020 | kr32 has a keyboard device but exposes no `--keyboard-input` path. | `krcm/src/surface2/spec.cpp` gap G-020 cells; kr32 app does not read the option. | **open — workstream A** | Wire the existing `KeyboardDevice` to `--keyboard-input`/`--keyboard-inputfile` with the kr232 text→event convention, so all three machines accept the same input options. |
| G-021 | kr216 has no host filesystem; SYS 0–5 are console/display, so `--fs-*` cannot match kr32, and the 64 KiB address space is a real fit risk for the stdio layer. | `vm/kr216/kr216-isa.md` §13; `krc/targets/kr216/runtime/syscalls.s`; `libc.c`. | **open — workstream B** | Add file SYS calls, a sandboxed host filesystem (root/quota/read-only) with the kr32 semantics, then fit a minimal stdio; if stdio cannot fit, ship the file API and record the stdio deferral here. |
| G-022 | kr232 has no block device or host filesystem; guest file calls answer -1 and `--fs-*` cannot match kr32. | `vm/kr232/kr232-devices.md` (block device planned); `krc/targets/kr232/runtime/fileio_full.s`. | **open — workstream C, design recorded in §5** | Implement the §5 block-device/filesystem design: kr32-mirroring SYS numbers, block-device register block at `0xFFF01000` page 1, sandbox semantics, kernel/user stubs, six `kr232_fs_*` rows. |
| G-212 | There was no asserted uniformity matrix: shared options were tested per VM, so the same option could drift in output shape, default or diagnostic without a failing row. | `family_uniformity` row (`cmake/CheckFamilyUniformity.cmake`); `cli-contract.md` §9 records the guarantees and the only intended differences. | **implemented 2026-12-02 (R)** — row verified directly; it enters the gates with the final integration build | Keep the §9 table honest when a machine difference changes; extend the row when a new family surface appears (screenshot/frame-hash once kr32 presentation lands). |

**Structural non-applicability** (recorded so it is not reopened; **named rejections
confirmed by the owner, 2026-12-01** — `migration.md` Q15): `--bios` on kr216/kr232 (no
BIOS), `--base`/`--flat` on kr216 (self-addressed image), `--user` on anything but kr232,
`--serial-input` on kr216/kr232 (kr32-only device), `--ram` on kr216/kr232 (fixed memory),
`--display-source` on kr216 (text only), `--keyboard-input` on kr216 (line editor only).
`--fs-*` is deliberately **not** in this list: kr232 (G-022) and kr216 (G-021) are required
filesystem work, not n/a, and both must behave like kr32 once wired.

---

## 2. Build, test and tree gaps

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-106 | kr32 dead code: `threads.cpp`, unreferenced `cmake/Run*.cmake`, `tools/font8x16`, unreferenced examples. | `vm/kr32/src/vm/threads.cpp` is gone; `vm/kr32/cmake/` now holds only the two referenced `Run*.cmake`; `tools/font8x16` and some examples remain referenced by docs/corpus. | **partly fixed — workstream A** | Delete what is provably unreferenced (keep `font8x16` while `docs/terminal.md` and the P0 corpus cite it; re-point or drop those citations first). |
| G-107 | kr32os `CMakeLists.txt` passes `-Kr32`, a parameter `build.ps1` no longer has (`-Krc`). | `vm/kr32/kr32os/CMakeLists.txt:12`; `build.ps1` parameter list. | **open — workstream A** | Fix the invocation (or delete the stale wrapper) and make the OS build entry one path. |
| G-108 | kr32 OS images embed physical source paths, so bytes vary by checkout location. | `vm/kr32/kr32os/build.{ps1,sh}` call `krc image` without `--source-root`/`--root-map`; migration risk R4. | **open — workstream A** | Pass the recorded-path options from the build script and add the determinism/path-hygiene row. |
| G-109 | kr216 dead check, exported config omissions, no `project(VERSION)`. | `cmake/CheckDisassembly.cmake` deleted; merged component has a version; config imports krcm::presenter. | **fixed 2026-12-02 (P2.2/P3)** | — |
| G-110 | kr216 had its own drifting gate with a missing doctor. | One gate for the tree (`scripts/gate-*.{ps1,sh}`); per-repo gates retired. | **fixed 2026-12-02 (P5, ab86063)** | — |
| G-111 | kr232 used undeclared options and a dead rebuild-compare check. | `KR232_BUILD_KERNEL` declared; drift rows use the in-tree tools. | **fixed 2026-12-02 (P3/P4)** | — |
| G-112 | Path-mapping and warnings policy was kr232-only. | Path map at each VM component and the shared per-component warning interfaces. | **fixed 2026-12-02 (P1/P2)** | — |
| G-113 | Compiler rows vanished without prebuilt VMs. | Root sets `KRC_*_VM` to in-tree generator expressions; configure fails if a VM is missing. | **fixed 2026-12-02 (P4, 55ed9a9)** | — |
| G-114 | Five package configs over one export set. | `krcm`/`krc` split with their own exports. | **fixed 2026-12-02 (P1)** | — |
| G-115 | `include/krc/version.h` includes generated `krc/version_stamp.h`, which was not installed and lacked the per-configuration `KRC_BUILD_TYPE` fallback. | `krc/CMakeLists.txt` now installs the stamp and it defines `KRC_BUILD_TYPE` when no compiler definition is present. | **fixed 2026-12-02 (R)** — row `krc_install_version_header` installs a prefix, includes `krc/version.h`, compiles and runs it | — |
| G-116 | Vendored `krc-debug` duplicated the compiler decoder; per-adapter forced options; no DAP endpoint. | Vendored copy and option forcing are gone; the decoder is `krc::debug`. | **fixed 2026-12-02 (P3, 3910a85)**; a DAP endpoint remains a non-goal (owner Q4) | — |
| G-117 | Component test names collided. | Every row is component-prefixed (`kr216_*`, `kr232_*`, …); row table asserts it. | **fixed 2026-12-02 (P1/P5)** | — |
| G-118 | Row counts drifted across docs. | One measured table (`migration.md` §7.2) and `scripts/row-counts.tsv`, asserted by both gates. | **fixed 2026-12-02 (P5)** | — |
| G-119 | `krc` still carried the kr16 target. | No kr16 backend/asm/linker/runtime/sysroot rows; ADR 0076 records the removal. | **fixed 2026-12-02 (P1, 3959ff1)** | — |

---

## 3. Cross-cutting gaps

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-201 | Four LICENSE files were the same MIT text. | One root `LICENSE` (MIT) and `THIRD_PARTY_NOTICES.md`. | **fixed 2026-12-02 (P1, 7651521)** | — |
| G-202 | Duplicated third-party copies: doctest in `krc` and `vm/kr32`, stb_truetype in `debugger` and `vm/kr32`, fonts in three places, `font8x16`. | `krc/third_party/doctest`, `vm/kr32/third_party/{doctest.h,stb,fonts}`, `debugger/third_party/{stb,fonts}`, `krcm/src/presenter/fonts`. | **open — R** | One copy of each: point the VM tests at `krc/third_party/doctest`, keep one stb/font tree, and delete the duplicates; re-run the component gates. |
| G-203 | `.gitattributes` disagreed on EOL. | One root `.gitattributes`; the component copy is deleted. | **fixed 2026-12-02 (R)** | — |
| G-204 | Huge duplicated doc/tracker history. | `docs/README.md` indexes the root documents; `krc/docs` and `debugger/docs` are quarantined as imported history (P7). | **fixed 2026-12-02 (P7, e7f8fa6)** | — |
| G-205 | DevTemplate versions diverged and subtree precedence outranked a root file. | No `.dev-template.json` remains; component `AGENTS*.md` files are part of the quarantined imported trees. | **fixed 2026-12-02 (P7)** | — |
| G-206 | Hardcoded sibling and absolute paths. | No build file, script or test names a sibling checkout; historical docs are quarantined. | **fixed 2026-12-02 (P4/P7)** | — |
| G-207 | Linux gates built from `/mnt/c`. | One mirror tool (`scripts/kr-mirror.sh`); the Linux gate re-executes from the mirror. | **fixed 2026-12-02 (P5)** | — |
| G-208 | ARM64 gate knew the multi-repository layout. | `kr232/scripts/check-arm64.ps1` stayed in the frozen repository; ARM64 testing is suspended by the owner (2026-12-01). | **deferred — owner suspension** | Port to the merged tree if/when the suspension lifts; the presets exist but are unproven on ARM64. |
| G-209 | kr32 was not on the shared CLI. | `vm/kr32/src/app.cpp` is the surface-2 app; kr32 ships `vm`/`dis`/`size`/`os`. | **fixed 2026-12-02 (P2.3, 617e587)** | — |
| G-210 | ISA docs were inconsistently named. | `vm/kr216/kr216-isa.md` and `vm/kr232/kr232-isa.md` share the VM-prefixed shape; `docs/README.md` indexes the tree. | **fixed 2026-12-02 (P7)** | — |
| G-211 | Guest paths were recorded against the old component root. | The staged builds pass `--source-root`/`--root-map`; the parity corpus and path rows are green. | **fixed 2026-12-02 (P4)** | — |

---

## 4. Adding a gap

```
| G-0nn | <one sentence: what is missing> | <file:line, count, or document> | open | <what would close it, and which workstream> |
```

---

## 5. Design proposals for the remaining large gaps

These are designs the workstream decided under the owner's autonomy grant (2026-12-02);
they are recorded for review rather than left implicit in code.

### G-022 — kr232 block device and host filesystem (workstream C, not implemented)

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
rule). This is a machine project of its own; it is the one incomplete item from workstream
C and was deliberately not rushed into the same change as the builder and dump fixes.
