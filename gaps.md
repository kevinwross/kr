# Gap register — findings from the migration and CLI design

**Status:** living document, 2026-12-01. **Nothing here is committed work**; it is the notes
the owner asked for while reviewing the VM projects, so a gap is not lost when the
conversation moves on.

**How to use it**

- One row per gap, one ID. IDs are never reused or renumbered; a closed gap keeps its row
  and gains `fixed YYYY-MM-DD (<commit>)` in its status. IDs retired with kr16 are listed
  once in §0 and not reused.
- A gap is a *finding*, not a decision. `next step` says what would close it and how big
  that is.
- Every gap carries evidence (file:line, measured count, or a document).
- Series: **G-0xx** CLI and machine capability (surface 2), **G-1xx** build, tests, tree,
  **G-2xx** cross-cutting.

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
| 2026-12-01 | **G-008 is required work**: kr232's console and keyboard options must be wired. **G-022 is required and soon**: kr232 must gain a host filesystem so `--fs-*` behave as on kr32 — the missing filesystem is the gap, not an n/a. **G-021 is required too**: kr216 must gain a host filesystem; its guest API may change and the stdio layer may not fit, which is an acknowledged schedule risk. |

**Retired with kr16** (IDs not reused): G-001 (kr16 display), G-007 (kr16 console input),
G-013 (kr16 `build`), G-016 (per-VM budget unit), G-018 (kr16 pacing), and the kr16
build/test rows G-101–G-105. They live on in the old repository's history.

---

## 1. CLI and machine capability gaps (the `—` cells that are work)

A `✓` in `cli-contract.md` §4 is implemented. Each row here is a cell that needs machine or
front-end work.

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-002 | kr32 has no display presentation once its debugger GUI is removed: `gui`/`display` disappear and no `krcm::presenter` path exists. | `kr32/src/cli/cli.cpp:1182-1199` gates the verbs on `KR32_HAS_UI`; `src/ui/app.cpp` is the only host. | open | Wire `krcm::presenter`; declare the display group. |
| G-003 | kr216 has no trace output, so `--trace` has no format. | `kr216/tools/kr216-emu/main.cpp`; surface 1 excluded kr216 from `--trace`. | open | Define a kr216 trace, or classify as structurally n/a. |
| G-004 | kr216 reports no execution totals, so `--stats` is unimplemented. | Same as G-003. | open | Count instructions/cycles in the machine and fill `Stats`. |
| G-005 | kr216 and kr232 have no `size` command and no introspection path in the VM; a separate disassembler executable parses the image instead. | `kr216/src/image.cpp`, `kr232/src/loader.cpp`; `size` exists only in kr32 (`kr32/src/cli/cli.cpp:552`). | partly closed: **kr232 done (2026-12-02)**, kr216 open | kr232: `src/commands.cpp` prints the container section table (`kr232_size_command`). kr216: add `size` over its loader in P2.2. |
| G-006 | `--dump disassembly` is absent on kr32 and kr232 even though each has a disassembler. | `kr32/src/dis`, `kr232/src/dis.cpp`. | open | Wire the existing disassembler to the `--dump` enum. |
| G-008 | kr232's console and keyboard devices exist, but the CLI wires neither `--console-input`/`--console-inputfile` nor `--keyboard-input`; headless text has no path onto the keyboard event queue, and the text→event convention is undefined. **Wiring is required** (owner, 2026-12-01). | `include/kr232/devices.h:66-82,208-217`; `src/display.cpp:272-287`. | **closed (2026-12-02)** | Done: `src/input_encoding.cpp` defines the convention (`kr232-devices.md` §6), `src/app.cpp` reads the four options (files as host errors when unreadable), `vm_run.cpp` queues console bytes and keyboard events before the first step, and the model cells are `implemented`. Rows: `kr232_console_input`, `kr232_keyboard_input`, `kr232_input_files` plus `kr232_keyboard_text_encodes_ascii_and_shift` and `kr232_keyboard_text_skips_characters_with_no_key` in the unit binary. |
| G-009 | kr216's `--display-dump` and kr232's `--transcript` were the same concept under two names. | `vm-cli.md` §6.3; both parsers. | accepted | `--dump display`, one implementation per VM. |
| G-010 | Two shipped executables exist only to disassemble: `kr232-dis`, `kr216-dis`. | `kr232/src/dis.cpp`, `kr216/tools/kr216-dis`; compiler tests consume `KRC_KR232_DIS`. | **kr232 done (2026-12-02)**, kr216 open | kr232: `kr232-dis` is deleted; `kr232 dis` is the command and its rows use it. kr216: fold into `dis` in P2.2, then re-point `KRC_KR232_DIS` in P4. |
| G-011 | Three front ends, three diagnostic dialects, three legacy exit tables; kr32's parser is hand-rolled. | `kr32/src/cli/cli.cpp` (1229 lines); kr216/kr232 use `krc::vmcli`. | accepted | `krcm::app` (migration §4.3), surface 2. |
| G-012 | kr216 keeps a bare `vm`-less invocation; kr232 keeps executable-level `--help/--version/--dump-schema` beside the command. | `kr216/tools/kr216-emu/main.cpp:768-773`; `kr232/src/main.cpp:797-832`. | accepted | Surface 2 requires the command; drop the alternates. |
| G-014 | The compiler's test harness builds VM command lines in several CMake scripts and points at a prebuilt `kr232-dis.exe`. | `krc/cmake/{RunKr32Image,RunKr232Image,BuildAndRunKr232,BuildAndRunKr216,CheckKr232FrameLayout,CheckKr232EncodingRoundTrip}.cmake`. | open | Update in the phase each VM adopts surface 2 (migration P4). |
| G-017 | krdbg's launcher hard-codes option lists instead of reading `--dump-schema`. | Zero `dump-schema` hits in `krdbg`; surface-1 P5 not started. | open | Implement with surface 2, in the debugger phase. |
| G-019 | kr232's kernel and fixtures are built twice by two mechanisms: a custom target with `krc image`, and `BuildKr232Fixtures` with `krld`. | `kr232/CMakeLists.txt:790-844`; `cmake/CheckKr232Kernel.cmake`. | open | One builder; wire the rebuild-and-compare drift check. |
| G-020 | kr32 has a `KeyboardDevice` but the CLI never exposed keyboard input as a device; `--keyboard-input` needs wiring. | `include/kr32/core/devices.h:172`; kr32's parser has no keyboard input. | open | Wire the device to the option (small). |
| G-021 | kr216 is **missing a host filesystem** too: its SYS table stops at 5 (`write`/`read` are the console streams), so `--fs-*` cannot match kr32. The guest API may need to change, and **the stdio layer may not fit the 64 KiB address space** — an acknowledged schedule risk. | `kr216-isa.md` §13 (SYS 0–4, 5+ traps) and `:99` (64 KiB, wraps modulo 65536); `krcompiler/targets/kr216/runtime/syscalls.s`; `libc.c` is already 1,017 lines. | accepted (2026-12-01, required, risk) | Extend the SYS surface with file calls, add a host filesystem with sandbox root/quota/read-only, then fit a minimal stdio. If stdio cannot fit, ship the file API first and record the stdio deferral against this gap. |
| G-022 | kr232 is **missing a host filesystem**: there is no block device, so a guest file call answers -1 and `--fs-root`/`--fs-quota`/`--fs-read-only` cannot match kr32. The missing filesystem is the gap; the options must behave the same as on the other machines (owner, 2026-12-01). | `kr232-devices.md:34` (page 1 "reserved: block device planned"); `krcompiler/targets/kr232/runtime/fileio_full.s:1-6` ("A file call has no device behind it and answers -1"). | accepted (2026-12-01, required soon) | Design and add a block device plus a sandboxed host filesystem (root, quota, read-only), then wire `--fs-*`; a machine project, scheduled after the P2.1 front end. |

**Structural non-applicability** (recorded so it is not reopened; **named rejections confirmed
by the owner, 2026-12-01** — `migration.md` Q15): `--bios` on kr216/kr232 (no BIOS),
`--base`/`--flat` on kr216 (self-addressed image), `--user` on anything but kr232,
`--serial-input` on kr216/kr232 (kr32-only device), `--ram` on kr216/kr232 (fixed memory),
`--display-source` on kr216 (text only), `--keyboard-input` on kr216 (line editor only).
`--fs-*` is deliberately **not** in this list: kr232 (G-022) and kr216 (G-021) are required
filesystem work, not n/a. If the owner later wants zero `n/a` cells, the answer is a machine
feature (configurable memory, a BIOS concept, a pointer device), which would be a new gap.

---

## 2. Build, test and tree gaps

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-106 | kr32: dead code — `src/vm/threads.cpp` (`ClusterHost`) has no caller, `src/vm/vm.cpp` is a one-line anchor, 13 of 16 `cmake/Run*.cmake` are unreferenced, `tools/font8x16` has no consumer, 11 examples are unreferenced. | kr32 survey; `src/vm/threads.cpp`; `cmake/Run*.cmake`. | open | Delete with the debugger removal; keep `fault_report` for the trap rows. |
| G-107 | kr32: `kr32os/CMakeLists.txt` is stale (`-Kr32`, a parameter `build.ps1` no longer has) and `cmake/CheckOsImages.cmake` has a stale default path. | `kr32/kr32os/CMakeLists.txt:9`; `cmake/CheckOsImages.cmake:19,21`. | open | Delete or fix; do not carry dead policy. |
| G-108 | kr32: OS images embed physical source paths, so their bytes vary by checkout location (no `--source-root`). | `kr32os/build.{ps1,sh}`; `kr32/AGENTS.local.md:43`. | open | Add `--source-root`/`--root-map`; migration risk R4. |
| G-109 | kr216: `cmake/CheckDisassembly.cmake` is dead (no reference); the exported core config omits `find_dependency(krc-display)`; there is no `project(VERSION)`. | `kr216/cmake/`; `src/CMakeLists.txt:31-33`; root `CMakeLists.txt:3`. | open | Arm or delete the check; fix the config; declare the version. |
| G-110 | kr216: no `gate-linux.sh`; the gate calls `scripts/doctor.ps1`, which does not exist; row counts drift (85 asserted, 84 present, 27 host-only). | `kr216/scripts/gate-windows.ps1:36-41`; `check-family.ps1:85`. | open | One gate (migration P5); re-derive counts in P0. |
| G-111 | kr232: `KR232_BUILD_KERNEL` and `KR232_KRLD` are used but never declared; `CheckKr232Kernel`'s rebuild-and-compare path is dead because tests pass no `KRC`. | `kr232/CMakeLists.txt:243,312,372,790,811`; `cmake/CheckKr232Kernel.cmake`. | open | Declare the options; see G-019. |
| G-112 | The `/pathmap` path hygiene and the warnings interface exist only in kr232; kr216 has global warnings and no path mapping. | `kr232/CMakeLists.txt:95-116,202-216`; `kr216/CMakeLists.txt:8-12`. | open | One `kr_warnings`/path-map policy (migration §4.1). |
| G-113 | Compiler: 379 rows register only when prebuilt VM binaries are found; the suite stays green at 877 without them, and in-tree VMs are not discovered. | `krc/CMakeLists.txt:107-227`; `implementation.md:8563`. | open | Migration P4: default to in-tree executables; fail if one is missing. |
| G-114 | Compiler: five package configs over one export set force prefix pinning in kr232/kr216. | `krc/CMakeLists.txt:664-683`; `kr232/CMakeLists.txt:53-68`; `kr216/CMakeLists.txt:35-64`. | accepted | Closed by the `krcm` split (migration §4.2). |
| G-115 | Compiler: `include/krc/version.h` includes `krc/version_stamp.h`, which is not installed. | `krc/include/krc/version.h:5`; dist tree. | open | Install the stamp or make the include conditional. |
| G-116 | krdbg: a vendored `krc-debug` duplicates the compiler's decoder (content-identical, EOL-only drift); no DAP endpoint; adapters force VM options; per-adapter golden binaries; no live attach. | `krdbg/third_party/krc-debug`; `krdbg/CMakeLists.txt:94-217`; `PLAN.md:130`. | open | Delete the vendored copy (P3); the rest is post-migration. |
| G-117 | Test names collide across components (`vmcli_help`, `vmcli_version`, `boundary` in kr216 and kr232). | kr216/kr232 test lists. | accepted | `kr_test()` component prefix in P1. |
| G-118 | Row-count prose already drifts from the gates (kr216 says 63/68/85 across docs). | `kr216/kr216-impl.md`; `check-family.ps1:85`. | open | Re-derive in P0; one table in `migration.md` §7.2. |
| G-119 | Compiler: `krc` still carries kr16 target support — backend, assembler, linker image writer, descriptor, runtime, sysroot, install entries and its test rows — which nothing in the new tree will use. | `krc/src/backend/*kr16*`, `krc/src/asm/*kr16*`, `krc/src/linker/*kr16*`, `krc/targets/kr16`, `krc/sysroot/kr16`, `KRC_KR16_VM`, `RunKr16Image.cmake`. | accepted | Delete in P1 as one commit; re-derive the row count; ADRs and `abi-kr16.md` stay as history. |

---

## 3. Cross-cutting gaps

| ID | Gap | Evidence | Status | Next step |
|---|---|---|---|---|
| G-201 | Four `LICENSE` files are the **same MIT text** (`Copyright (c) 2026 Kevin Ross`), differing only in line endings (1067 B LF vs 1088 B CRLF); `kr232` and `kr216` have none. Not two licences, and no relicensing needed. | `p0/licensing.md`; `Get-FileHash` on the four files, `Compare-Object` returns no text difference. | accepted (Q12, 2026-12-01) | P1 commits one LF `LICENSE` covering every imported component, plus one `THIRD_PARTY_NOTICES.md`. |
| G-202 | Duplicated third-party copies, not versions: doctest **2.4.11** in `krc` and `kr32` (CRLF size difference), stb_truetype **1.26** in `krdbg`, `kr32` and `kr16`; fonts in three places; SDL2 system-wide. | `p0/licensing.md`; version markers in the vendored headers. | open | Keep one copy of each; the presenter owns the font tree; no SDL3 enters the tree. |
| G-203 | `.gitattributes` disagree on `eol`; template files are content-identical but hash-different (CRLF/LF), and byte-exact goldens depend on it. | five `.gitattributes`; `krc/scripts/check-lf-identity.ps1`. | open | One root file; `binary` for goldens (migration Appendix B). |
| G-204 | ≈94 000 lines of Markdown across the five trees, three copies of `debug-instruments.md`, ≈19 500 lines of running trackers. | docs inventory. | open | One index; quarantine history (migration P7). |
| G-205 | DevTemplate versions diverge (kr32 0.7.3, the rest 0.7.2), and five managed blocks with "subtree overrides root" would let old baselines outrank a new root file. | `.dev-template.json`; `AGENTS.md` precedence. | open | Deviations-only component files; one managed block (migration §5.6). |
| G-206 | Hardcoded sibling and absolute paths: krdbg 55 `../krcompiler` refs and 38 `KRG_PREFIX` hits; compiler 85 `../kr32`, 43 `../kr232`, 19 `../kr216`; `/mnt/c/Users/kevin/...` three times in `family-linux.ps1`; krdbg defaults `KRDBG_KR32_ROOT=../KR32` (case bug). | per-repo grep; `kr232/scripts/family-linux.ps1:53,76,90`. | open | Migration P5; add a grep row that fails on them. |
| G-207 | Linux gates build from `/mnt/c` in most trees; only kr232 has a mirror helper, and only the compiler's is complete. | `krc/scripts/gate-linux.sh`; `kr232/scripts/wsl-mirror.sh`. | open | One tree-wide mirror tool (migration P5). |
| G-208 | The ARM64 gate lives in `kr232/scripts/check-arm64.ps1` and knows the multi-repository layout. | `kr232/scripts/check-arm64.ps1` (415 lines). | open | Port to the merged tree (migration P5). |
| G-209 | kr32 is not adopted to the shared CLI at all (zero `vmcli` hits), so its option spellings and help are the largest surface-2 delta. | per-repo grep. | accepted | kr32 phase; surface 2. |
| G-210 | ISA docs are inconsistently named and shaped: `kr232-isa.md`/`kr216-isa.md` versus kr32's buried `docs/`. | repo docs. | open | Same name and shape per VM; one index. |
| G-211 | `krc` records guest paths with `--source-root=${CMAKE_SOURCE_DIR}`; after the split the compiler root is `krc/`, so recorded guest paths must be re-verified once. | `krc/CMakeLists.txt:84-105`; ADR 0020. | open | Path-goldens row in P1; expect no change while roots stay component-local. |

---

## 4. Adding a gap

```
| G-0nn | <one sentence: what is missing> | <file:line, count, or document> | open | <what would close it, and how big> |
```

Append to the series that owns it (0xx CLI/machine, 1xx build/tests, 2xx cross-cutting), use
the next free number, never rewrite an existing ID. When a gap is closed, keep the row and
add `fixed YYYY-MM-DD (<commit>)` to its status.
