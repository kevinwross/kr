# Migration plan: five repositories into one `kr` tree

**Status:** approved by the owner on 2026-12-01. P0 is executing; nothing in the plan has
been implemented yet. `C:\Users\kevin\repos\kr` contains planning documents and P0 papers
only. The existing repositories remain authoritative until the phase that replaces each one
is green.

**Scope, 2026-12-01:** the new tree covers **kr32, kr232 and kr216**. **kr16 is out of
scope** — its instruction set is limited and has no room for a real stdlib, and kr216
supersedes it; kr16 remains in its own repository in its current form and is not imported,
not built here, and not part of the CLI contract.

**Evidence basis:** read-only survey of the six trees on 2026-12-01 plus the contracts
already committed in them. Gaps found while planning have IDs in [`gaps.md`](gaps.md); the
CLI contract is [`cli-contract.md`](cli-contract.md); P0's execution plan is
[`p0-checklist.md`](p0-checklist.md). Paths are cited as they exist today
(`krcompiler/…`, `kr32/…`); target-tree equivalents are in §3.

---

## 0. The one-paragraph version

The five repositories already form a family with a dependency direction
(`krcm` + `krc` → VMs → debugger) and a working multi-prefix build. The migration is one
file-layout merge plus the removal of the packaging indirection that existed because the
components were separate repositories: `find_package` becomes in-tree targets, the two
installed prefixes become one build tree, `../kr232` paths become `vm/kr232`, and the
prebuilt `vm/*.exe` copies that stand in for siblings disappear. Because nothing needs
backward compatibility, the four CLIs are also collapsed into one grammar and one option
set (surface 2) in `krcm`, with `main()` owned by `krcm` rather than by each VM. The
genuine engineering work left is the `krcm` extraction, the surface-2 redesign, the three
front-end rewrites, and the kr32 debugger removal; everything else is mechanical but
voluminous.

---

## 1. What exists today

### 1.1 The five trees

| Repo | Role today | Source (non-build) | Git HEAD seen | Own gate |
|---|---|---|---|---|
| `krcompiler` | `krc` compiler, `krld` assembler/linker/loader, host libraries (`krc::toolchain`, `krc::debug`, `krc::display`, `krc::vmcli`, `krc::presenter`), guest runtimes and sysroot | 9.1 MB / 1269 files | `33d0f35` | `scripts/gate-windows.ps1`, `gate-linux.sh`, `gate-clean.ps1` |
| `kr32` | 32-bit teaching machine v0.3.0: ISA, emulator, `.kr32` container, loaders, debugger GUI, DAP, guest OS sources | 4.5 MB / 240 files | `5eb41a1` | `scripts/run-gate.ps1` |
| `kr232` | 32-bit machine, family-native (display + presenter + vmcli) | 2.6 MB / 136 files | `77c2850` | `scripts/gate-windows.ps1`, `gate-linux.sh` |
| `kr216` | 16-bit machine, family-native | 1.6 MB / 131 files | `b197400` | `scripts/gate-windows.ps1` |
| `krdbg` | Source-level debugger; one adapter per VM; Win32/SDL2 UI; KDBG reader | 4.2 MB / 267 files | `c1b64d1` | `scripts/gate-windows.ps1`, `gate-linux.sh` |

The rest of each repository's on-disk size is build output and is **not** imported: 8.3 GB
of `krcompiler/build`, 78 MB of untracked `dist/`, 23 MB of untracked `vm/`, 2.8 GB of
`krdbg/build`, ~200-800 MB in each VM, plus Visual-Studio in-source leftovers
(`*.dir/`, `$w/`, `$work/`, `sandbox/`, loose `*.o`). `.gitignore` already excludes most.

**Freeze confirmed 2026-12-01.** All five are clean, in sync with their remotes, and free of
pending merges, rebases or background jobs; the HEADs above are the freeze points, and
`kr16` (out of scope) sits at `0cbe46a`, untouched. P0 re-verifies this as its first action
(`p0-checklist.md` §0.1).

### 1.2 How the family builds today

```
krcompiler  →  cmake --install  →  <family>/build/family-prefix[-release]
                                        │  (krc::toolchain|debug|display|vmcli|presenter)
                                        ▼
                     kr32   kr216   kr232   krdbg   (each its own CMake tree)
```

- The integration harness is `kr232/scripts/check-family.ps1`: compiler Debug built and
  installed → consumers Debug in parallel → compiler Release installed into a **second**
  prefix (`family-prefix-release`, because a Release consumer linking a Debug library fails
  on `__imp__CrtDbgReport`) → consumers Release → Linux wave in WSL underneath. It asserts
  per-suite row counts (`krcompiler` 1256/1256, `kr32` 49, `kr216` 85, `kr232` 42, `krdbg` 5).
- `krdbg` consumes the VMs by `add_subdirectory` of each sibling behind
  `KRDBG_<VM>_ADAPTER` (default OFF), forcing each VM's options into a debugger-friendly
  shape (`KRDBG_KR32_ROOT=../KR32`, per-VM option overrides, CRT patching).
- `krc`'s executed tests do not build a VM. They look for prebuilt binaries in
  `KRC_KR32_VM`, `KRC_KR216_VM`, `KRC_KR232_VM` and `KRC_KR232_DIS`
  (`krcompiler/CMakeLists.txt:107-227`), preferring `vm/*.exe`, then `build/vm/`, then
  Windows-only sibling build outputs. **When a binary is missing the row is silently not
  registered** — 1256 rows with the copies, 877 without. The kr16 rows are among them; they
  disappear with the target in P1 (§5.1).
- Linux builds are only valid from an ext4 mirror (`~/mirrors/<repo>`), never `/mnt/c`
  (D9 of `krcompiler/docs/build-cleanup-plan.md`); each repo has its own copy of that
  mirror logic or none.

### 1.3 Contracts that survive the merge

| Contract | Where | Consequence |
|---|---|---|
| `krvm surface 1` CLI | `krcompiler/docs/vm-cli.md`, ADR 0074 | Superseded by **surface 2** ([`cli-contract.md`](cli-contract.md)); the old document is the inventory of what existed, not the target. |
| KDBG v1/v1.1/v1.2 debug payload | ADR 0009, `krc::debug` | One decoder in `krc`; krdbg's vendored copy dies. |
| Host/target tree boundary | `krcompiler/docs/tree.md`, `cmake/CheckTreeBoundary.cmake` | `krc/` stays its own source root; guest sources never move outside it (ADR 0020, fail-closed). |
| Build structure D1-D11 | `krcompiler/docs/build-cleanup-plan.md` | Same target graph without the packaging edges. D2's "kr16 builtin compiler stays supported" is moot: kr16 is out of scope. |
| ISA, container and ABI freezes | `kr232-isa.md`, `kr216-isa.md`, ADRs 0017/0054/0058, `docs/abi-*.md` | Image bytes and ABIs do not move. |
| Display ABI + presenter | `docs/display-abi.md`, `docs/presenter.md` | Shared presentation already exists for kr232/kr216; kr32 adopts it once its GUI goes. |

### 1.4 Host versus guest

| Tree | Host code | Guest code (never compiled by the host toolchain) |
|---|---|---|
| `krcompiler` | `src/`, `include/`, `tools/`, `tests/unit/` | `targets/**`, `sysroot/**`, `tests/fixtures/**`, `examples/**`, `benchmarks/**` |
| `kr32` | `src/`, `include/`, `tests/unit/` | `kr32os/**` (BIOS, kernel, libc, user), `examples/**`, `tests/fixtures/**` |
| `kr232` | `src/`, `include/` | `targets/kr232/**` (kernel, probe canary), `tests/fixtures/**.{s,c}`, `examples/**` |
| `kr216` | `src/`, `tools/`, `tests/` | `src216/**`, `examples/**`, `benchmarks/**`, `tests/fixtures/**` |
| `krdbg` | `src/`, `apps/`, `adapters/` | `tests/fixtures/**/src/**`, `goldens/` (data) |

Two guards exist and are generalised in §7.5: `kr232_guard_host_sources()` (a host target
may not name `targets/`) and kr216's `CheckBoundary.cmake`.

### 1.5 Corrections to the premise (accepted 2026-12-01)

- **kr32 no longer has a compiler, assembler or linker.** v0.3.0 deleted
  `src/{cc,cxx,asm,link}` and the `as/ld/build/cc/cxx` commands (44 003 deletions;
  `docs/adopt-krc-log.md:809-831`); `src/cli/cli.cpp:1173-1225` dispatches only
  `version/help/gui/display/dis/vm|run/os/size/debug/shell/dap`. Guest images are built by
  `krc` (`kr32os/build.{ps1,sh}`, `CMakeLists.txt:174-221`), including the embedded OS.
  What remains is the **built-in debugger**: `src/debug/debug.cpp` (832), `src/dap/dap.cpp`
  (966), `src/ui/debugger_ui.cpp` (4831), `src/ui/app.cpp`, plus `tools/krc_image` (158).
  One nuance: the five `kr32_trap_*` rows get labels and unwinding from
  `debug/fault_report.cpp` + `parse_info`, so `src/debug` is not one deletable unit.
- **kr216's bundled toolchain is the only remaining alternative backend.** `krc` is
  canonical; the old plan's D2 kept both kr16's builtin and kr216's bundled toolchain
  "supported". With kr16 gone, only the kr216 bundled path remains to retire (§5.3).
- **kr232 and kr216 have no compilers or debuggers of their own.** They are already the
  target shape and are the cheap imports.

---

## 2. Goals, constraints, non-goals

### 2.1 Decisions recorded for this plan

| Decision | Answer |
|---|---|
| Scope | Three machines: **kr32, kr232, kr216**. kr16 stays in its repository and is not part of this tree, its gates, its CLI or its release. |
| kr16 target | Also dropped from `krc`: backend, assembler, linker image writer, target descriptor, runtime, sysroot, stage/install entries, `KRC_KR16_VM`, `RunKr16Image.cmake` and its test rows are deleted. ADRs and `docs/abi-kr16.md` stay as history; the standalone repository keeps its own builtin toolchain. |
| Executables | Three VM executables, each `<vm> <command> [options] [-- args]` driven by `krcm::app`. No unified multi-VM binary. |
| CLI | Surface 2 ([`cli-contract.md`](cli-contract.md)): no aliases, no `--krNN.` prefixes, one exit policy, every VM accepts the whole family option table (gaps are numbered). |
| Git history | Fresh repository, plain copies. The old repositories stay readable as the reference until phase 7. |
| Compatibility | None. No deprecated spellings, no legacy exit tables, no `--quiet`, no `--exit-policy`. Only test rows are patched. |
| Names | `krc/` (compiler), `krcm/` (vmcli, display, presenter, app). `krc::`/`krcm::` namespaces follow; wire strings do not. |
| Entry point | `main()` in `krcm::app_entry`; a VM supplies an `App` and typed options, distributed once at the composition root. |
| Assets carried | Docs + ADRs, tests/fixtures/goldens, guest sources, examples/benchmarks, screenshots. **Not** prebuilt binaries or build output. |
| Install surface | Both export sets kept as two packages; decided in §4.2. |
| Option coverage | Every VM accepts the entire family option table ([`cli-contract.md`](cli-contract.md) P9); a machine that cannot honour one says so by name, and the cell is a numbered gap. The remaining structurally inapplicable cells are named rejections (Q15). |
| Owner decisions (Q1–Q15) | Recorded in §10: **all fifteen decided 2026-12-01**, including one configure with per-component development configures (Q2) and the post-parity guest-tree unification (Q5). |

### 2.2 Constraints

- Windows x64 (MSVC 18, Ninja and Visual Studio presets) and Linux x64 (WSL, ext4 mirror)
  are first-class; Linux ARM64 is a final gate.
- Nothing is committed without a green gate; each phase leaves the tree green.
- Dependency direction: `krcm` and `krc` are independent of each other; the VMs depend on
  both; the debugger depends on the VMs and on `krc`. The compiler never links a VM; the
  debugger never compiles a VM's sources.
- Guest bytes do not change as a side effect of the move. Where a path remap forces a
  change, it is its own reviewed commit with regenerated goldens (§9, R4).
- `krc/` keeps `src/ include/ targets/ sysroot/ tests/` as its own root
  (`CheckTreeBoundary.cmake:20-23` hard-fails otherwise, ~40 test sites and 9 unit-test
  sites concatenate `CMAKE_SOURCE_DIR` with those paths, and ADR 0020 is fail-closed).

### 2.3 Non-goals

- Rewriting any ISA, container format, ABI, KDBG version or guest runtime.
- Merging the machines into one emulator, or sharing decoder/device code between them.
- Implementing every gap in `gaps.md`; the register records them, the migration does not
  commit to them.
- Live process attach in the debugger (`krdbg/PLAN.md:130`).
- Removing per-VM container extensions or their loaders.
- Anything to do with kr16 beyond leaving it where it is.

---

## 3. Target tree

```text
kr/                                  ← the new repository (this folder)
  README.md  AGENTS.md  AGENTS.local.md
  CMakeLists.txt                     the only top-level project: policy, options, add_subdirectory
  CMakePresets.json                  one preset vocabulary
  cmake/                             family modules (KrLayout, KrWarnings, KrHostGuestGuard, KrGuest)
  docs/                              family docs: architecture.md, gates.md, release.md, licensing.md, migration.md
  scripts/                           gate-windows.ps1, gate-linux.sh, kr-mirror.sh, doctor.ps1|sh, package/, bootstrap
  third_party/                       only genuinely shared third-party code

  krcm/                              ← the family host layer, extracted from krcompiler
    CMakeLists.txt  include/krcm/{vmcli,display,presenter,app}/  src/{display,presenter,app}/
    tests/  cmake/  docs/            vm-cli.md, display-abi.md, presenter.md, vm-cli.schema.json

  krc/                               ← krcompiler, copied as-is minus the three libraries that became krcm
    CMakeLists.txt  src/  include/  tools/  tests/  cmake/  docs/  decisions/  targets/  sysroot/  examples/  benchmarks/  third_party/  scripts/

  vm/
    kr32/                            ← VM only: core, container, dis, cli, vm, tests
      CMakeLists.txt  src/  include/  tests/  kr32os/ (guest)  examples/  scripts/  cmake/
    kr216/                           ← as today, minus sibling-prefix machinery
      CMakeLists.txt  src/  src216/ (guest)  tools/  tests/  examples/  benchmarks/  cmake/  scripts/
    kr232/                           ← as today, minus sibling-prefix machinery
      CMakeLists.txt  src/  include/  targets/ (guest)  tests/  examples/  tools/  cmake/  scripts/  docs/

  debugger/                          ← krdbg, three adapters
    CMakeLists.txt  src/  include/  apps/  adapters/{kr32,kr216,kr232}/  tests/  goldens/  third_party/  cmake/  docs/  PLAN.md

  tests/                             cross-component rows (optional, §7.6)
```

**kr16 is not imported, and its target is removed from `krc`.** Backend, assembler, linker
image writer, target descriptor, runtime, sysroot, install entries and its test rows go
(§5.1); the ADRs that record the frozen kr16 decisions stay as history, and the standalone
repository keeps its own builtin toolchain. The compiler that remains serves kr32, kr216 and
kr232.

### 3.1 Why this shape

- **Component-first.** Each tree keeps its internal layout under one folder, so "copy as
  much as we can" is true and the include paths and `--source-root` assumptions survive.
- **`krc/` as its own source root** satisfies `tree.md`, the boundary check and the
  fail-closed remap without moving a guest source.
- **`krcm/` has no dependency on `krc/`**, and `krc/` has none on `krcm/`. That is the test
  for what belongs there: no compiler source includes vmcli, display or presenter; `kdbg`
  and `toolchain` are included by the compiler, so they stay in `krc/`.
- **Guest material stays where each component puts it** (`krc/targets`, `vm/kr32/kr32os`,
  `vm/kr232/targets`, `vm/kr216/src216`). Unifying into a top-level `guest/` tree changes the
  recorded `--source-root`-relative paths of the images, so it is a **post-parity** change
  (Q5): per-component now, unified with remapped goldens once the gate is green.

### 3.2 The registry

One file, `cmake/KrLayout.cmake`, declares what every component needs:

| Key | Value example | Used by |
|---|---|---|
| `KR_KRCM_ROOT`, `KR_KRC_ROOT` | `${PROJECT_SOURCE_DIR}/krcm`, `/krc` | every component |
| `KR_VM_ROOTS` | `kr32;kr216;kr232` → `vm/<id>` | gate, krdbg, krc test discovery |
| `KR_GUEST_ROOTS` | `krc/targets;krc/sysroot;krc/tests/fixtures;krc/examples;vm/kr32/kr32os;vm/kr216/src216;vm/kr232/targets;…` | the host/guest guard (§7.5) |
| `KR_EXECUTABLE_DIR` | `${CMAKE_BINARY_DIR}/bin` | everything that runs a tool |
| `KR_TOOLCHAIN_EXES` | `krc`, `krld` | every guest build rule |

---

## 4. Build topology

### 4.1 Recommendation: one configure, `add_subdirectory` in dependency order

**Resolved 2026-12-01 (Q2).** The gate uses one configure; agents develop per component with
their own build directory and a dual-mode configure (§4.4). A superbuild was rejected: its
only real advantage is configure isolation, and it would bring back the install prefix,
separate test roots and the cross-tree VM discovery that the merge exists to delete.

```cmake
project(kr VERSION 0.1.0 LANGUAGES CXX)
add_subdirectory(krcm)              # krcm::vmcli, ::display, ::presenter, ::app
add_subdirectory(krc)               # krc, krld, krc::toolchain, krc::debug
add_subdirectory(vm/kr232)
add_subdirectory(vm/kr216)
add_subdirectory(vm/kr32)           # also krc::toolchain for the in-process guest build
add_subdirectory(debugger)
```

What it buys:

1. **The two installed prefixes disappear.** A Release consumer linking a Debug archive
   cannot happen in one configuration; `family-prefix`/`family-prefix-release`, the install
   step between waves, and the `*_DIR` pinning hacks in kr232/kr216 go away.
2. **`find_package` becomes aliases.** `krcm::*` and `krc::*` are ordinary targets; two
   packages instead of five configs over one export set, so the "export set loaded once"
   trap disappears with the split.
3. **krdbg stops building the VMs.** Three `add_subdirectory` blocks and the option forcing
   (per-VM overrides, `EXCLUDE_FROM_ALL`, CRT patching) become three
   `target_link_libraries(... krNN::core ...)` lines against targets built once.
4. **krc's VM-gated rows become unconditional** for the three in-tree VMs; the kr16 target
   and its rows are deleted in P1 (§5.1).
5. **One gate:** `ctest` over one build tree with labels per component.

Costs, explicitly:

- **`CMAKE_SOURCE_DIR` → component root:** 1139 occurrences in the compiler (1137 in
  `tests/CMakeLists.txt`), 73 in kr216, 29 in kr32, 4 in krdbg adapters. Mechanical,
  scriptable, reviewable.
- **Global policy moves up:** C++20, warnings-as-errors, output dirs, `/Brepro`,
  `/pathmap:<component>=/src`, and the option table. kr232 already models the warning
  interface; kr216 has no path map — unify on kr232's shape.
- **Test names must be unique:** `vmcli_help`, `vmcli_version`, `boundary` appear in both
  kr216 and kr232. A `kr_test()` wrapper prefixes the component; counts do not change.
- **MSVC runtime:** with kr16 gone, everything can use the dynamic CRT like the compiler,
  so the static-CRT exception disappears. One less decision.

### 4.2 Install/export surface: keep both packages

| | A. Keep `krcm` + `krc` export sets (recommended) | B. In-tree only |
|---|---|---|
| In-tree consumers | link targets/aliases directly | same |
| `cmake --install` installs `bin/{krc,krld}`, `include/`, `lib/cmake/{krcm,krc}`, `share/krc/sysroot` | yes | no |
| External embedding (`docs/toolchain-embedding.md`) keeps working | yes | no |
| Work | keep the export blocks, now split into two packages | delete them + the consumer tests + the packager |

**Recommendation: A.** The exports are already written, they are the documented external
API, and `krc` as a distributable toolchain is a product. The family prefix dies, not the
install target; and after the split a compiler build has no SDL2/display dependency at all.

### 4.3 Shared application driver (`krcm::app`) — accepted

One `main()`, one grammar, one diagnostics and exit path for the three VMs; each VM supplies
its machine and typed options. The full contract is [`cli-contract.md`](cli-contract.md);
the essentials:

```cpp
class App {
public:
    virtual ~App() = default;
    virtual const cli::Spec& spec() const = 0;      // commands, options, version
    virtual Result configure(cli::Reader&) = 0;     // typed conversion, once
    virtual Stop run(const RunContext&) = 0;        // machine execution
};
struct Stop { StopKind kind; int guest_status; };
```

`main` lives in `krcm::app_entry` (a link-time object linked by executables only), because
krdbg links the VM cores and must not gain an entry point. Options are converted once into a
typed `Options` struct of per-subsystem sub-structs; no subsystem sees a string key. A
`Reader` records what was consumed, so a test can assert every declared option is handled.

### 4.4 Concurrency for a team of agents — Q2 resolved 2026-12-01

The gate is one configure; development is per component. It is the same CMake project
invoked two ways, so there is no second build system to keep in step.

| Mechanism | Rule |
|---|---|
| Build directory | **One per agent** (`build/agent-<name>`) against the shared source tree. Ninja does not lock a build directory; sharing one is the single thing that must never happen. |
| Component build | Each `CMakeLists.txt` is **dual-mode**: included by the top level it uses the in-tree targets; configured on its own it pulls its dependency closure with a guarded `add_subdirectory`. A VM agent builds its machine and its two dependencies, not the other VMs, and needs no install step. |
| Configure coupling | Bounded, not removed: a broken `krcm`/`krc` CMake still blocks VM agents because they depend on it. While those two are being restructured, `cmake --install build/krc --prefix build/dev-prefix` gives a dev prefix the VM agents can configure against (`CMAKE_PREFIX_PATH`) — a per-agent escape hatch, never the gate's model. |
| Tests | Scoped by label (`ctest -L component:vm.kr232`); an agent never runs the full gate. One owner runs the gate. |
| Source scopes | Disjoint per agent. `krcm` and `krc` are shared: changed by a coordinating commit, and a `CMakeLists.txt` edit is announced because it forces everyone's reconfigure. |
| Shared files | Single writer: top-level `CMakeLists.txt`, `CMakePresets.json`, the gate script and the row-count table. Agents propose their one-line registration; the lead applies it. |

Dual-mode guard, at the head of each component's `CMakeLists.txt`:

```cmake
if(NOT TARGET krcm::vmcli)                 # standalone development configure
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../krcm" krcm)
endif()
if(NOT TARGET krc::toolchain)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../krc" krc)
endif()
```

What that buys over a superbuild: the same per-component build isolation, without an install
prefix between the compiler and the VMs, without separate ctest roots, and without losing the
direct target links that make krc's executed rows unconditional.

What parallelises, given §8:

- **P0, P1 and P7 are serial** — decisions, foundation, retirement.
- **P2.1, P2.2 and P2.3 are three disjoint VM folders** after P1: one agent per machine, so
  that stage costs the longest phase rather than their sum. Their shared-file edits are the
  one-line registrations above.
- **P3** can start per adapter as each VM core lands, or run as one phase after P2.
- **P4** needs the three executables; **P5 and P6** can overlap once P4 is green.

---

## 5. Component import plan

Legend: **KEEP** unchanged, **EDIT** mechanical, **DROP** left behind.

### 5.1 `krcm/` and `krc/` — the split

| From `krcompiler` | Goes to | Notes |
|---|---|---|
| `src/display/` (3 files, 580), `include/krc/display/` | `krcm/` | host display device; PUBLIC-linked by kr216/kr232 cores |
| `src/presenter/` (10 files, 3,183 + fonts/glyphs), `include/krc/presenter/` | `krcm/` | window/screenshot host; PUBLIC `krcm::display` |
| `include/krc/vmcli/` (5 headers, 1,955 lines) | `krcm/` | model, parser, help, schema |
| new `krcm::app` + `krcm::app_entry` | `krcm/` | driver and `main` (§4.3) |
| `docs/{vm-cli.md, vm-cli.schema.json, display-abi.md, presenter.md}` | `krcm/docs/` | the guest header `sysroot/include/krc/display.h` stays in `krc` |
| 7 test rows (3 library + 3 package-consumer + 1 display-consumer) | `krcm/tests/` | the split alone takes `krc` from 1256 to 1249; the kr16 rows then go with the target (count measured in P0); `krcm` gains 7 ([`gaps.md`](gaps.md) G-114) |
| kr16 target support | DELETE | `src/backend/*kr16*`, `src/asm/*kr16*`, `src/linker/*kr16*`, target descriptor tables, `targets/kr16`, `sysroot/kr16`, stage/install entries, `KRC_KR16_VM`, `RunKr16Image.cmake`, kr16 fixtures and rows; ADRs and `docs/abi-kr16.md` stay as history |
| everything else | `krc/` | copied as-is |

`krc/` keeps the compiler's layout and its contract:

| Item | Action | Notes |
|---|---|---|
| `CMakeLists.txt` (684 lines) | EDIT | `CMAKE_SOURCE_DIR` → `PROJECT_SOURCE_DIR`; output dirs move to the top level; keep the two-target export block; guard against in-tree `find_package(krc-*)` |
| `docs/`, `decisions/` | KEEP | normative contracts stay with the component |
| `vm/` (prebuilt binaries, untracked) | DROP | replaced by in-tree executables; `KRC_*_VM` stay as overrides |
| `build/`, `dist/`, `*.dir/`, `$w/`, `$work/`, `sandbox/`, loose objects | DROP | build output |
| `scripts/` | EDIT/MOVE | gate/release/mirror/doctor move to the top level |
| `targets/`, `sysroot/` | KEEP in place | `krc --source-root` records paths relative to the compiler root (ADR 0020) |

### 5.2 `vm/kr232` — the cheap import, first

| Item | Action | Notes |
|---|---|---|
| `src/{decoder,devices,frame,loader,machine,memory,version}.cpp`, `include/kr232/`, `src/cli.h`, `src/main.cpp`, `src/display.cpp` | KEEP | family-native |
| `CMakeLists.txt` (845 lines) | EDIT | delete the `KR232_KRC_PREFIX` block (25-81) and three `find_package`s; keep the `krcm::*` link lines; keep `kr232_guard_host_sources`; declare `KR232_BUILD_KERNEL`/`KR232_KRLD` |
| `targets/kr232/**`, `tests/fixtures/**`, `examples/**` | KEEP | guest; paths via `KR_LAYOUT` |
| console/keyboard options | EDIT | wire `--console-input*` and `--keyboard-input*` to the devices that exist (`gaps.md` G-008, required) |
| host filesystem | BLOCKED on `gaps.md` G-022 | kr232 has no block device, so `--fs-*` cannot match kr32; the block device and sandboxed host FS are a machine project scheduled after the front end |
| `cmake/KrGuest.cmake` | EDIT | sibling search becomes in-tree defaults; keep `-DKRG_KRC`/`KRG_KRLD`/`PATH` precedence |
| `tools/{check-isa.mjs,check-vmcli-schema.mjs}` | KEEP | the schema validator moves to `krcm` (it is byte-identical in both VMs and absent from the compiler) |
| `scripts/{gate-*,check-family,family-*,check-arm64,wsl-mirror}` | DROP/MOVE | orchestration is replaced by the top-level gate |
| `docs/`, `shots/` | KEEP | per-component docs with a top-level index |

### 5.3 `vm/kr216` — same shape, plus the bundled-toolchain retirement

| Item | Action | Notes |
|---|---|---|
| `src/` core, `tools/{kr216-emu,kr216-dis,kr216-bench}` | KEEP | `kr216-dis` folds into the `dis` command (surface 2); the bench tool stays |
| root `CMakeLists.txt` + `src/CMakeLists.txt` | EDIT | delete the prefix block (16-64); fix the exported config's missing `find_dependency(krc-display)`; declare `project(VERSION)` |
| `src216/**`, `examples/**`, `benchmarks/**` | KEEP | guest |
| `cmake/BuildGuestProgram.cmake` | EDIT | in-tree `krc`/`krld`/emulator paths |
| `cmake/CheckDisassembly.cmake` | EDIT | dead today: arm or delete |
| `scripts/package-release.*`, `build.cmd`, `release.cmd` | EDIT | re-point at the top-level presets |
| host filesystem | REQUIRED, `gaps.md` G-021 | kr216 has no file device and its SYS table stops at 5; it must gain a host filesystem so `--fs-*` match kr32. Guest API may change, and the **stdio layer may not fit the 64 KiB address space** (R17). Scheduled after the P2.2 front end. |
| bundled toolchain (`dist/external`) | DROP | `krc` is canonical; record the retirement in `gaps.md` |

### 5.4 `vm/kr32` — drop the debugger, keep the machine

| Item | Action | Notes |
|---|---|---|
| `src/core/` (machine 2299, devices 1464, encoding 83), `src/container/`, `src/dis/`, `src/vm/host.cpp`, `src/cli/cli.cpp`, `include/kr32/{core,isa,container,os}` + guest ABI headers | KEEP | the machine |
| `src/debug/fault_report.cpp` + the `parse_info` half of `debug.cpp` | KEEP | five `kr32_trap_*` rows depend on it |
| `src/debug/debug.cpp` session/stepping | DROP | krdbg owns debugging |
| `src/dap/` (966) | DROP | no DAP endpoint in krdbg; the capability is dropped (Q4) |
| `src/ui/` (debugger GUI), `src/resources/embedded_fonts.cpp`, `src/platform/sdl2/`, `include/kr32/{ui,platform,resources,file_dialog}`, stb/OFL | DROP | the GUI **is** the debugger and the only display host; `gui`/`display`/`--smoke-ui` go with it |
| `src/cli/cli.cpp` | EDIT | delete the debugger verbs; keep `vm`, `run`, `size`, `dis`; surface 2 replaces the parser and drops `shell` and the OS/BIOS loaders (decided, [`cli-contract.md`](cli-contract.md) §8) |
| `tools/krc_image` | KEEP | the merged tree builds it and every kr32 test image depends on it |
| `tools/embed_os` | KEEP | source retained for future OS embedding; not built by default |
| `tools/font8x16`; 11 unreferenced examples; `cmake/Run*.cmake`; `tests/boundary`; `src/vm/threads.cpp` | MIXED | `font8x16` is deliberately retained as provenance for the live `font10x20` glyphs but is no longer buildable; the 11 examples and the orphaned boundary fixture are deleted; the two referenced `Run*.cmake` remain; `threads.cpp` is gone (G-106). |
| `kr32os/**` (guest OS) | KEEP | source retained for future OS work; the default configure does not build, embed or load it |
| `tests/` | EDIT | the merged tree keeps the image/CLI/display rows; the OS/BIOs rows and `tests/boundary` are gone (G-106). |
| exported targets `kr32::core`, `kr32_container`, `kr32_dis` | KEEP | krdbg's adapter links them; `kr32_os_images` is retired with the embedded images |
| `CMakeLists.txt` | EDIT | keep `KRC_SYSROOT`/`KRC_KR32_RUNTIME_DIR` introspection; drop SDL2/PkgConfig, the DLL copy, CPack, `KR32_BUILD_UI` |

### 5.5 `debugger/` — krdbg with three adapters

| Item | Action | Notes |
|---|---|---|
| `src/core`, `src/ui`, `src/platform/{win32,sdl2,null}`, `src/host`, `src/kdbg`, `apps/demo`, `apps/settings_cli` | KEEP | the product |
| `adapters/{kr32,kr216,kr232}` | EDIT | link the in-tree cores; `kr32::core` + siblings, `kr216::core`, `kr232::core` |
| `adapters/kr16` | DROP | out of scope with kr16 |
| `third_party/krc-debug` | DROP | link `krc::debug` |
| the three `add_subdirectory` blocks and option forcing | DROP | replaced by link lines |
| `goldens/` (23 `.hash`) | KEEP | expect re-record if path rendering changes (R5) |
| per-adapter test binaries | KEEP | linking an adapter into `krdbg_tests` shifts surface hashes; load-bearing |
| `scripts/`, `CMakePresets.json` | EDIT | one preset file; `--toolchain` only |

### 5.6 Documentation, licences, versions

- `krc/docs/decisions/` (75 ADRs) stays one series; new family decisions are numbered there
  or in `docs/decisions/` at the top level, one index.
- Normative documents stay with their component; `docs/` holds cross-component material
  only. History (`handoff-*`, superseded plans, logs) is quarantined under `docs/history/`.
- One `LICENSE` — the single MIT text the four repositories already agree on (the "two
  variants" were EOL drift, `p0/licensing.md`), extended to cover `kr232` and `kr216` — one
  `THIRD_PARTY_NOTICES.md`; `krc-debug` stops being third party; one SDL2 dependency
  (`krcm::presenter` and krdbg) and no SDL3 at all, since SDL3 was kr16's UI; one font asset
  tree owned by `krcm::presenter`; one provenance manifest.
- Versions: `kr32 0.3.0`, `kr232 0.1.0` (hardcoded string), `kr216` none, `krc 0.2.0`,
  `krdbg 0.2.0`. Add the two missing `project(VERSION)` declarations, keep per-component
  versions, add one repo tag.
- `AGENTS.md`: one root file with the only managed block; component files are
  deviations-only; `.local.md` folds into its component file; one `.dev-template.json`.

---

## 6. The CLI

Surface 2 is defined in [`cli-contract.md`](cli-contract.md). The migration-relevant points:

- Grammar `<vm> <command> [options] [-- args]`; commands `vm`, `dis`, `size` on all three,
  `os` on kr32, no `shell`. The separate `-dis` executables disappear.
- One option table for all three VMs; a machine that cannot honour an option says so by
  name and the cell is a numbered gap in [`gaps.md`](gaps.md) — never `unknown option`.
- Deleted: the 33 deprecated aliases, the 30 `--krNN.*` names, `--quiet`,
  `--exit-policy`, `--input`/`--inputfile`, `--arg`, `--ram-size`, `--display-dump`,
  `--dump-disassembly`, `--transcript`, `--frame-hash` (the last four become `--dump`).
- One exit policy: guest status verbatim, 124 budget, 125 host/usage, 126 trap.
- `--dump-schema` publishes commands and options; no spelling map.

Each VM adopts surface 2 **in the commit that imports it**: plain import green first, then
the front-end swap, so an import bug and a CLI bug are never in one commit.

---

## 7. Tests and gates

### 7.1 One gate

`cmake --preset <host>-<config>` / `cmake --build` / `ctest --preset` at the top level; one
preset vocabulary (`windows-msvc-debug|release`, `linux-gcc-debug|release`,
`linux-arm64-release`, `linux-sanitize`); Ninja is the gate generator, VS presets stay for
the IDE (D3). CTest labels `component:compiler|vm.kr32|vm.kr216|vm.kr232|debugger` plus
`kind:unit|cli|guest|golden|drift|policy`; `kr_test()` prefixes generic names.

### 7.1a Cadence (decided 2026-12-01)

| Context | Presets | Build | Tests | Platform |
|---|---|---|---|---|
| **Inner loop**, per edit | `windows-msvc-debug` | the touched target only, `-j 30` | the touched rows, `ctest -R`, `-j 8` | Windows x64 |
| **Batch gate**, per batch and before any merge | `windows-msvc-debug` + `linux-gcc-debug` | full, `-j 30` | full suites at the presets' `jobs: 8`, **Windows and WSL concurrently** | Windows + WSL, the Linux side **from `~/mirrors/<repo>`** |
| **Milestone gate**, phase exit or release | debug and release, Windows and Linux, plus sanitize | full, `-j 30` | full, one suite at a time | Windows + WSL, the Linux side **from `~/mirrors/<repo>`** (+ ARM64 when unsuspended) |

**Linux never builds on `/mnt/c`.** The mount is only the rsync *source*; the build runs in
the native ext4 mirror, because a mount build carries `/mnt/c` paths in its debug data and
has too-coarse timestamps for an incremental build. Every `gate-linux.sh` enforces this: a
`/mnt` source refreshes `~/mirrors/<repo>` through `kr-mirror.sh` and `exec`s the gate from
the mirror (`krcompiler/scripts/gate-linux.sh:34-47`), with `--in-place` as the explicit
opt-out. In the merged tree this becomes one mirror, `~/mirrors/kr` (P5); until then the
per-repository mirrors are used as they are.

- **Release is a milestone row**, not a batch row: the batch gate runs Windows Debug and WSL
  Debug only.
- **Parallelism:** 32 logical processors. A single build uses `-j 30`; three VM agents use
  `-j 10` each; one build directory per agent (Q2); never point two presets at one directory.
- **Suite overlap is deliberate** (owner decision, 2026-12-01): the batch gate runs the
  Windows and WSL suites concurrently even though the repositories forbid it. Mitigation is
  isolation — separate build trees, a separate copy of the VM binaries per suite, distinct
  stage and work directories — and R18 tracks the residual risk.
- **Inner-loop test selection** is `ctest -R` over the rows the change touches; the full
  Windows Debug suite is the gate's job, not the editor's.
- Wall-clock expectation on this host: seconds for a single-file inner loop; a batch gate
  dominated by the two full suites (the compiler alone is ~87 s at `jobs: 8` Windows and
  ~17 s WSL) plus the builds.

### 7.2 Baseline table (measured 2026-12-01)

This is the historical baseline; the measurement is in [`p0/baseline.md`](p0/baseline.md).
The gate's live assertion table is [`scripts/row-counts.tsv`](scripts/row-counts.tsv), with
per-platform sections for the Windows, Linux x64 and ARM64 counts.

| Suite | Windows | Linux | Notes |
|---|---|---|---|
| Suite | Windows | Linux | Notes |
|---|---|---|---|
| `krc` + `krld` | **999** (998 + 1) | **999** (998 + 1) | every executed row now runs an in-tree VM; the four DAP-server rows left with the removed server, and the Linux VM-gated gap is closed |
| `krcm` | **10** | **10** | display, presenter, vmcli, surface2, app, assets, screenshot, three package consumers |
| `vm/kr232` | **24** | **24** | surface 2; the P0 count of 42 included the surface-1 alias/exit-policy/diagnostic rows, replaced by the in-process conformance cases and the four named diagnostics |
| `vm/kr32` | **48** | **48** | surface 2 with the `os` command; the plain-import set was 38 rows |
| `vm/kr216` | **81** | **81** | surface 2; the plain-import set was 85 rows, of which 17 surface-1 contract rows were replaced by 13 conformance/command rows |
| `debugger` | **24** | **24** | krdbg with the three in-tree adapters linked (the plan's "5 bare / ~20 with adapters") |

Current row counts (2026-12-22): `[default]` 1735, `[linux]` 1736, `[sanitize]` 1734,
`[arm64]` 1733 and `[sanitize-arm64]` 1731, as asserted from `scripts/row-counts.tsv`.

**P2.1 batch gate (2026-12-02):** Windows Debug **1037/1037** and, concurrently, Linux
Debug from the ext4 mirror **779/779**. **P2.2 batch gate (2026-12-02):** Windows Debug
**1118/1118** and, concurrently, Linux Debug from the mirror **860/860** (the kr216 rows
are 81 on both, presenter PPM and presentation-hash rows included). **P2.3 batch gate
(2026-12-02):** Windows Debug **1166/1166** and, concurrently, Linux Debug from the
mirror **908/908**; kr32 is 48 rows on both. **P4 batch gate (2026-12-02):**
Windows Debug **1186/1186** and, concurrently, Linux Debug from the mirror
**1186/1186** — the two platforms now carry the same rows, because no executed row
is VM-gated any more. The Linux row set runs 258 fewer compiler rows
because the VM overrides in this configure still point at the frozen binaries; that gap
closes in P2.3. The gate found one real Linux-only failure: the kr232 executable passed
`libkr232_app.a` before `libkrcm-app-entry.a`, so GNU ld left `make_app()` unresolved;
the link order is now `app_entry` then `kr232_app` (MSVC had hidden it).

The gate prints the table and fails on a mismatch, as `family-worker.ps1` does today.
[arm64] and [sanitize-arm64] sections carry the two-row difference for the
x64-only path/font goldens; scripts/assert-rows.sh selects them on aarch64.

### 7.3 The parity oracle

Before anything is deleted, capture and compare after every phase: stdout, stderr, exit
status, produced images (bytes or hash), `.sym`/`.map`/`.lst`, screenshots, frame hashes.
Corpus: the committed fixtures and images of the five trees, the examples, and the CLI
conformance cases. Frozen bytes are compared byte-for-byte (kr232 kernel/fixtures, kr216
presenter PPM, the `.lst` goldens, `surface1.json` until surface 2 replaces it, the krdbg
hashes); everything else is normalised text. The harness lives in `scripts/parity/`, needs
the old repositories, and is deleted in phase 7.

### 7.4 Compiler rows for the three in-tree VMs

P4 points `KRC_KR32_VM`, `KRC_KR216_VM` and `KRC_KR232_VM` at `${KR_EXECUTABLE_DIR}`, deletes
the sibling fallbacks and the `vm/` copies, and adds a configure check that all three exist.
There is no fourth machine: the kr16 target and its rows were removed in P1, so the suite has
no conditional runner left and the count is a property of the source tree, not of the
configure environment.

### 7.5 Host/guest guard

One `cmake/KrHostGuestGuard.cmake` over `KR_GUEST_ROOTS`, applied to every host target: a
host target naming a registered guest file fails the configure. kr216's include-boundary
check becomes a row in the same module. This is the mechanical answer to implementation
versus target-source confusion.

### 7.6 Cross-component rows (optional)

Debugger loads a compiler-built image and steps it; compiler debug-info fixtures run through
the three VMs; `--dump-schema` compared to the golden from each VM. Labelled `integration`,
outside the per-component counts.

---

## 8. Phases

Each phase ends with a gate run in this tree and a parity run against the pinned old trees.
Effort is a single-engineer estimate. With a team, wall-clock shrinks where phases are
disjoint: after P1 the three VM phases run one agent per machine (§4.4), so that stage costs
the longest of the three rather than their sum, and P5/P6 can overlap once P4 is green.

### P0 — Baselines, licence and parity corpus (1-2 days)

The checklist is [`p0-checklist.md`](p0-checklist.md): exact commands, the measurement
tables, the licence reconciliation and the corpus inventory. P0 produces measurements only —
no source change and no edits to the five old repositories.

Freeze the five repositories at their commits; measure per-suite rows, platforms and
timings (the prose already drifts: kr216 says 63/68/85 in different places — G-118). Count
the kr16-target rows that P1 will delete. Build the parity-corpus manifest. Settle the
licence text and the toolchain baseline. §1.5 and §10 are already decided; P0 records them.

**Exit:** `baseline.md` with every `?` measured, `licensing.md`, `parity-corpus.tsv`,
`doctor-baseline.md`; the plan's §7.2 table replaced with measured numbers; no file changed
in the old repositories.

### P1 — Skeleton, `krcm` split, `krc/` import, kr16 target removal (5-7 days)

Create the tree of §3 with `krcm/` and `krc/`; top-level CMake, presets, `KrLayout`, gate,
README, AGENTS, docs index, one `LICENSE`, one notices file, one `.gitattributes`, the
provenance manifest. Extract `krcm` as a pure move (names `krcm::`, includes `<krcm/…>`,
package `krcm`). Mechanical rewrites: `CMAKE_SOURCE_DIR`, output dirs, presets, `kr_test()`.
Delete the kr16 target in its own commit (§5.1): one target out, its rows and fixtures gone,
target-multiplied loops shrink, and the residual row count is measured rather than guessed.
Keep `KRC_*_VM` pointed at the old trees' binaries for the three remaining VMs.
**Exit:** `krc --list-targets` names three; krc at its measured post-removal count and krcm
7/7, Debug and Release; WSL gate from the mirror; `cmake --install` yields two packages;
parity green for compiler-only cases.

**Progress (2026-12-01):** the compiler is imported unmodified (`7651521`); ADR 0076 records
the kr16 removal, which landed in `3959ff1`. Measured Windows Debug: `--list-targets` names
`kr32`, `kr216`, `kr232` plus the profile-only `kr64`; `--target=kr16` is rejected by name;
**1010/1010 rows pass** with the VM overrides — `752/752` without them — against 1256 before.
The override invocation, which points the three VMs at the old trees' copies:

    cmake --preset windows-msvc-debug `
      -DKRC_KR32_VM=C:/Users/kevin/repos/krcompiler/vm/krc_kr32.exe `
      -DKRC_KR232_VM=C:/Users/kevin/repos/krcompiler/vm/kr232.exe `
      -DKRC_KR216_VM=C:/Users/kevin/repos/krcompiler/vm/kr216.exe `
      -DKRC_KR232_DIS=C:/Users/kevin/repos/krcompiler/vm/kr232-dis.exe

The `krcm` split landed as its own project (display, presenter, vmcli; one `krcm` package
with three targets): krc is **1003/1003** (the 7 host-layer rows left with their code) and
krcm is **8/8** on Windows Debug, including the three installed-package consumers.

The top-level scaffold then landed: one root configure (`project(kr)`, a
`cmake/KrLayout.cmake` component registry, root `CMakePresets.json`, one `LICENSE`, one
notices index, `AGENTS.md`) builds both components, and their build files moved from
`CMAKE_SOURCE_DIR`/`CMAKE_BINARY_DIR` to `PROJECT_*` so each still builds standalone.
Measured from the root configure: **Windows Debug 1011/1011** (1003 krc + 8 krcm) and
**Windows Release 1011/1011**; `cmake --install` yields exactly two packages (`krc`,
`krcm`), and a separate project calling `find_package(krc)` and `find_package(krcm)`
builds and runs.

The Linux gate then ran from the ext4 mirror (`$HOME/mirrors/kr`, refreshed by
`scripts/kr-mirror.sh`, re-executed by `scripts/gate-linux.sh`): **753/753 pass** in 15 s
(745 compiler + 8 `krcm`; Linux registers fewer compiler rows than Windows because the
Windows VM binaries do not run there). The compiler parity harness recorded and verified
**216/216 byte-identical** cases against the frozen reference compiler
(`p0/parity/`), covering assembly, KRO objects and IR dumps for the three runnable targets
at `-O1` and `-O2`. Root gate entry points are `scripts/gate-windows.ps1` and
`scripts/gate-linux.sh`.

**P1 exit is met**, with the measured counts carried forward: Windows Debug 1011/1011,
Windows Release 1011/1011, Linux Debug 753/753, two installable packages, parity green.

**P2.1 progress (2026-12-02):** the kr232 sources are imported under `vm/kr232`
(133 files) and registered in `KrLayout` as the first VM. The component's host layer
now resolves the `krcm` targets instead of the removed `krc-*` packages, its guest
kernel and fixtures are built by the **in-tree `krc`** through target generator
expressions (no installed prefix), its sibling paths point at `krc/` and `krcm/`, and
its obsolete scaffolding (component presets, gate scripts, agent templates, nested
git attributes) is gone. Measured on the root configure: **1053/1053 pass** (1011 prior
+ 42 kr232 rows, kernel and fixtures built by the tree's compiler).

The **surface-2 model then landed in `krcm`** (`krcm::surface2`, `cli-contract.md`
§2/§4): the family command table (`vm`, `dis`, `size`, `os`) and the 38-option table with
every option × VM cell recorded as implemented, a numbered gap or structurally n/a; a
strict typed parser with the contract's one-line diagnostics (unknown-option suggestion,
named gap, n/a sentence, enum/address/count/size validation, `--` guest arguments);
help and version text; and the schema v2 document with its byte golden
(`krcm/tests/fixtures/surface2/schema.json`, 7 847 bytes). Measured: 14 surface-2 cases
/ 232 assertions; suite 1054/1054.

The **`krcm::app` driver then landed** (contract §6): the process flow that resolves the
machine from the executable name, pre-scans help/version/schema before any configure,
parses the command line, hands the typed consumption-recording `Reader` to the VM,
runs it, formats `--stats` from the VM's `Stats`, and maps `Stop` to the single exit
policy (guest verbatim, 124 budget, 126 trap, 125 host error). `krcm::app_entry` is the
one object with `main()`, so libraries link the app layer without gaining an entry
point. Measured: 10 driver cases / 82 assertions; full suite **1055/1055**. The **kr232 front-end swap landed**: `src/app.cpp` implements `krcm::app::App` with
typed `RunOptions` (load/execution/debug/input/presentation/observation sub-structs),
`vm_run.cpp` executes a `vm` command from them, and `commands.cpp` adds `dis` and
`size`. The surface-1 front end (`main.cpp` with its own option loop, `dis.cpp`, the
`kr232-dis` executable and `cli.h`) is deleted, along with the alias/exit-policy check
scripts; the row set is the surface-2 one (kernel/user rows, the four named
diagnostics, help/version/schema, `dis`, `size`, frame hash, transcript, budget stop,
path hygiene) plus in-process configure-coverage and run rows in the unit binary.
Measured: full suite **1034/1034** (the kr232 rows consolidate 42 -> 21; the compiler
and host-layer rows are unchanged). **G-008 is closed** (2026-12-02): `src/input_encoding.cpp` defines the text
convention (documented in `kr232-devices.md` §6), the application reads
`--console-input`, `--console-inputfile`, `--keyboard-input` and
`--keyboard-inputfile` (missing files are host errors), and the engine queues the
bytes and events before the first step. The model cells are `implemented` and the
schema golden is regenerated. Measured: full suite **1037/1037** (three input rows
plus two encoding unit cases). Remaining P2.1: the test-name prefix and the batch
gate with kr232 on Linux.

**P2.1 exit is met (2026-12-02).** The batch gate runs Windows Debug and WSL Debug
concurrently and both are green (1037/1037 and 779/779); kr232 has no `find_package(krc-*)`
and no surface-1 CLI row left; the surface-2 conformance rows and the G-008 input rows are
green. The plan's "42/42" exit count is superseded by the measured 24 rows: the surface-1
alias/exit-policy/diagnostic/schema rows were deleted with the front end they tested and
replaced by in-process conformance cases (configure coverage, a run row per command) and
the four named diagnostics. Next: P2.2, kr216.

**P2.2 progress (2026-12-02):** the kr216 sources are imported under `vm/kr216`
(114 files: `src/`, `include/`, `tools/`, `tests/`, `cmake/`, `examples/`,
`benchmarks/` and the `src216/` guest tree) and registered in `KrLayout` as the
second VM with `kr216/src216` added to the guest roots. The host layer resolves
`krcm::display`, `krcm::presenter` and `krcm::vmcli`; the guest tests build from the
in-tree `krc`/`krld` through target expressions; the family CLI golden and schema
point at `krcm/`; the component has `project(VERSION 0.1.0)` and a warnings/pathmap
interface target. Measured on the root configure: **1122/1122 pass** (1037 prior + 85
kr216 rows). The **kr216 surface-2 front end landed**: `src/app.cpp` implements
`krcm::app::App` with typed `RunOptions`, `vm_run.cpp` runs a `vm` command from
them, and `commands.cpp` adds `dis` and `size` (the image keeps its section
alignment for it). The surface-1 front end (`tools/kr216-emu/main.cpp` with its own
option loop, `cli.h`, the `kr216-dis` executable and `vmcli_test`) is deleted. The
guest runner and the display checker speak the surface-2 grammar; the trap rows
assert the one policy (126) and the budget row 124. **Decisions:** `kr216-dis` is
folded into `dis` and `CheckDisassembly.cmake` is deleted because the `dis` and
`--dump disassembly` rows cover the listing; the surface-1 golden/schema cache
entries leave the component configure. Measured: full suite **1118/1118** (the 85
plain-import rows become 81: 17 surface-1 contract rows replaced by 13 conformance
and command rows). Remaining P2.2: the batch gate with kr216 on Linux.

**P2.2 exit is met (2026-12-02).** The batch gate runs Windows Debug and WSL Debug
concurrently and both are green (1118/1118 and 860/860); the kr216 rows are the
surface-2 set (81 measured, replacing the 85 plain-import rows), the disassembly and
size commands have their rows, the presenter PPM and presentation hash are unchanged,
and there is no `find_package(krc-*)` or surface-1 row left. The component has
`project(VERSION 0.1.0)`, the `find_dependency` defect is gone with the package path,
and the bundled `-dis` tool is retired. The declared gaps stay declared: G-003 (trace),
G-004 (stats) and G-021 (host filesystem). Next: P2.3, kr32.

**P2.3 progress (2026-12-02):** kr32 is imported under `vm/kr32` and registered
with `kr32os` as a guest root. The SDL2 windowed debugger, the DAP server and the
platform layer are removed with their sources, headers, resources and rows; the
UI check scripts and the provenance row leave with them, and `fault_report` stays
because the trap rows get their labels and unwinding from it. The OS images build
from the **in-tree krc** (the build scripts take `$<TARGET_FILE:krc>`), the
test-image tool links `krc::toolchain`, and the staged KR32 runtime now carries
`fileio.s`/`eh.s` beside `libkrcrt.kro` so an in-tree consumer needs no install.
The CLI is still the hand-rolled one minus the removed verbs; the `debug` module
is retained only until the surface-2 CLI replaces the code that parses its symbol
list. Measured: full suite **1156/1156** (38 kr32 rows). The **kr32 surface-2 front end landed**: `src/app.cpp` implements
`krcm::app::App` with typed `RunOptions`, `src/vm_run.cpp` is the machine engine
converted from the old CLI (the debugger instruments, OS boot path and fault report
are unchanged; `Stop` replaces the legacy return codes), and `src/commands.cpp` adds
`dis` and `size`. The hand-rolled CLI is deleted. The `os` command's image is
optional — with none it boots the images built into the executable — and the parser
now allows that (the only optional-image command). Decisions: the trap report keeps
its byte-identical strings (the five trap rows pass unchanged); `--dump disassembly`
prints the listing and does not execute; `--flat` forces the raw-image path. The
debugger module remains only as the container symbol reader the fault report uses;
folding that reader into `fault_report` is deferred to P3, where the debugger import
gives it a home.

**P2.3 exit is met (2026-12-02).** The batch gate runs Windows Debug and WSL Debug
concurrently and both are green (1166/1166 and 908/908); kr32 is the surface-2 set
(48 measured rows), the `os` command boots both the embedded and the file images,
the trap strings are byte-identical, and there is no `find_package(krc-*)` or
surface-1 row left.

**P3 progress (2026-12-02):** krdbg is imported under `debugger/` and registered in
`KrLayout` after the VMs. The three adapters are built when their machine core is in
the configure and link `kr32::core`/`kr216::core`/`kr232::core`; the kr16 adapter and
the vendored `krc-debug` pair are deleted (KDBG translation links `krc::debug`), and
the five per-tree `add_subdirectory` root blocks and their option forcing are
replaced by target checks. The fixture-drift rows rebuild the committed images with
the in-tree `krc`/`krld` from canonical roots. **Decisions recorded by the import:**
the kr216 fixtures were regenerated with the in-tree compiler (the committed pair
predated two bytes of codegen) and their drift row now passes; the KDBG decoder moved
from the vendored copy to `krc::debug`, which changes the rendered debug-info text,
so the render goldens were re-recorded; MSVC and GCC rasterize the embedded fonts
differently, so every render hash that differs has a `-linux` variant that the test
prefers on that platform. Measured: **Windows Debug 1211/1211** and **Linux Debug
932/932**, the debugger contributing 24 rows on each.

**P3 exit is met (2026-12-02).** The debugger builds and gates on both platforms
with all three adapters linked, the per-adapter fixtures are rebuilt byte-for-byte
from the in-tree compiler, the bar-relative cross-VM smokes load compiler-built
images, and no `find_package(krc-*)` remains. Next: P4, the compiler executed rows
on the in-tree VMs.

**P4 progress (2026-12-02):** the compiler's executed rows run the in-tree VMs. The
root sets `KRC_KR32_VM`/`KRC_KR216_VM`/`KRC_KR232_VM` to generator expressions for
`kr32`/`kr216`/`kr232` before the compiler configures, and the suite treats a
non-path entry as configured (`KRC_VMS_ARE_TARGETS`), so the rows are registered
unconditionally; the sibling-checkout and `vm/`-directory fallbacks are deleted and
`KRC_KR232_DIS` is gone (the round-trip row runs `kr232 dis`). A VM component that
is in the tree but not built now fails the configure. The four DAP-server rows and
their script left with the server. **Bugs the switch exposed and fixed:** the
compiler's VM-driving scripts still spoke surface 1 (`--display=null`,
`--display-dump`, `--frame-hash`, `--transcript`, `--input`, `--arg`);
kr32's guest arguments now follow `--`; a scripted input file is text and is
normalised CRLF→LF (the old rows passed contents through CMake's `file(READ)`,
which normalises, so the fixture's CRLF broke the guest's line reader); and the
kr32 `--console-inputfile` no longer implies `--console`. Measured: full suite
**1186/1186** on Windows and **1186/1186** on Linux from the mirror, run
concurrently.

**P4 exit is met (2026-12-02).** All three in-tree VMs register their executed rows
unconditionally, deleting one fails the configure, no conditional VM runner is
left, and the row count is a property of the source tree.

**Parity checkpoint after P4 (2026-12-02):** `scripts/parity.ps1 -Verify` reports
**216/216 compiler cases byte-identical** to the frozen reference compiler
(assembly text, KRO objects and IR dumps for the three targets at two levels). The
corpus is unchanged since P0; no phase so far has moved a recorded byte. Next: P5, one gate.

**P5 progress (2026-12-02):** the gate is one command per platform. Both entry
points run `scripts/doctor` first, then configure/batch-configure, build, test and
**assert the row-count table** in `scripts/row-counts.tsv` (by component prefix and
total); a vanished row now fails the gate instead of greening the suite. The
`gate-linux.sh` build step branched on `tail`'s status, so a failed build could
run a stale suite — it now captures the log and branches on the build command
itself. The sanitizer preset is a whole-configure switch (global ASan/UBSan
compile and link flags), because instrumented static libraries need the runtime at
every link, including the installed-package consumers, which receive the flags
from their check scripts. Clang's stricter warnings found and fixed real defects:
unused/shadowed constants in `krcm::surface2`, the kr216 loader and machine, tests
and the kr32 CLI defaults; the doctest `<ciso646>` warning is demoted for the
clang test targets, as the compiler's own suite already did.

**Milestone gates (2026-12-02), all green:**

| Gate | Rows |
|---|---|
| Windows Debug | 1220/1220 |
| Windows Release | 1220/1220 |
| Linux gcc Debug (mirror) | 1220/1220 |
| Linux gcc Release (mirror) | 1220/1220 |
| Linux clang Debug (mirror) | 1220/1220 |
| Linux ASan/UBSan (mirror) | 1218/1218 (the two release path-hygiene rows do not run) |

**P5 exit is met (2026-12-02).** One command, one summary and one exit code per
platform; the row-count table is asserted on every gate; the sanitizer and clang
rows are green. ARM64 was exercised natively on BitWhiz at `94e72d2` (1210/1211,
then the one harness failure fixed) and re-run at `9d43ed2`/`05cb983`:
`linux-gcc-debug` **1266/1266**, `linux-clang-debug` **1266/1266**,
`linux-sanitize` **1264/1264**. The ARM64 table omits only the two x64-only
path/font goldens; `krdbg_unit` still runs the functional checks. G-208 is
closed; routine ARM64 runs and Linux x64 host builds are deferred by owner for now (2026-12-15) after the `b879bed`/`15dec44`/`41bf64f` verification (see `krc/AGENTS.local.md`).

**P6 progress (2026-12-02):** the Release install carries all five executables
(`kr32`, `kr216`, `kr232`, `krc`, `krld`), the `krcm`/`krc` CMake packages, headers,
the staged sysroot and runtime, and the contracts under `share/doc/kr`
(`LICENSE`, notices, README, migration, CLI contract, gap register). The two VMs'
executables now have install rules; the docs install was mis-scoped at first
(destination expanded to `/doc/kr`) and was fixed before anything was packed.
`scripts/release.ps1`/`release.sh` build one deterministic
`kr-<version>-<platform>.zip` with a fixed timestamp and sorted entries plus
`SHA256SUMS`; `scripts/verify-release.ps1`/`verify-release.sh` build it twice,
compare the archives byte for byte, then unpack one and run it without the build
tree: all three VMs print their surface-2 version, and the packaged `krc` compiles,
assembles and links a C guest from the packaged sysroot and the packaged `kr32` runs
it with exit 42. **Decisions recorded:** MSVC needs `/Brepro` (objects, archives and
PE headers otherwise embed the build time, so two builds differed); the two builds
use one build root, wiped in between, because host binaries record the
configure-time staged sysroot path, and the archive's relocatability is proved
separately by deleting the build tree before the unpacked tools run — the installed
`krc` falls back to `<exe>/../share/krc/sysroot` when its recorded path is absent;
and ZIP extraction in Python does not restore Unix mode bits, so the verifier
applies the executable bit it recorded. **Archives are not committed** (Q13):
`build/releases/` is output.

**P6 exit is met (2026-12-02).** The Windows archive is 130 files; two builds are
byte-identical (`sha256 47013e27…` class), the unpacked archive runs all three VMs and
a compiled-and-run guest, and the Linux archive and verifier do the same
(`sha256 1a3895f2…`). The standalone `krc`/`krcm` packages remain, with their
install-and-consume rows green in every gated configuration. Next: P7, cleanup and retirement.

**P7 progress (2026-12-02):** the tree documents itself as one repository.
`docs/README.md` is the index: the root documents are canonical. Most of `krc/docs/`
and `debugger/docs/` is imported history — their sibling checkouts and family-gate
instructions describe the pre-merge layout; the current guides in those directories
are `krc/docs/KrcKrldUserGuide.md` and `debugger/docs/KRDbgUserGuide.md` (plus
`dap.md` and the task owners they link), and the release documents ship in the
archive under `share/doc/kr/`. Where imported documents disagree with the root
documents or the current guides, the root documents win (recorded in the debugger
README too). Stale standing instructions were corrected rather than preserved:
`krc/AGENTS.local.md` no longer describes binary copies, `build/vm/` fallbacks,
`KRC_KR232_DIS` or sibling trees, `krc/Arm64-readme.md` is rewritten around the
suspended ARM64 policy and the in-tree VMs, and the CLI contract states that the
round-trip rows run `kr232 dis`. **kr16:** no target, adapter, demo option, help
text or guarded load path remains; only the removal ADR, the contracts'
out-of-scope statements and historical documentation mention it. **The parity
harness is retained** (a recorded deviation from P7's wording): it is not part of
the build or the gate, it costs nothing, and it is the only way to re-prove the
frozen corpus; `p0/parity-corpus.tsv` is untouched. The old repositories are
untouched and unused: no build file, script or test reads them, and the Linux gate
builds from the ext4 mirror with them absent from the build path.

**P7 exit is met (2026-12-02).** The old trees are untouched but unused; this
tree's gate is the only gate; the documentation index and the quarantine are in
place.

**Final certification gates after the P7 cleanup (2026-12-02):**

| Gate | Rows |
|---|---|
| Windows Debug | 1220/1220 |
| Windows Release | 1220/1220 |
| Linux gcc Debug (mirror) | 1220/1220 |
| Linux gcc Release (mirror) | 1220/1220 |
| Linux clang Debug (mirror) | 1220/1220 |
| Linux ASan/UBSan (mirror) | 1218/1218 |
| Frozen parity corpus | 216/216 byte-identical |
| Release archive (build twice, compare, unpack, run) | PASS on Windows and Linux |

The row-count table in `scripts/row-counts.tsv` is asserted by every gate; the
sanitizer row's two-row difference is the two release path-hygiene rows (the
`[sanitize]` breakdown carries `kr232_` two lower for that reason). The current
table is 1520 rows for `[default]` and 1518 for `[sanitize]` (2026-12-16; the
Batch 2 rows, the 13 Batch 3 rows already in the tree and the Phase 3 hygiene
rows: `krld_help`, `kr232_syscall_no_handler`, `krdbg_dap_kr{32,216,232}_vm`,
`docs_install_links` and `krdbg_kr232_source_eol`); the ARM64 tables omit the
three x64-only kr232 rendering rows (1517 default / 1515 sanitize). The Batch 3
workstreams were still in flight when this was counted, so integration re-counts
with `ctest -N`. The tables above record the counts at their stated
certification dates.

### P2 — VM imports, one at a time (order: kr232 → kr216 → kr32)

Each is a commit series and a gate; no VM starts while the previous one is red. Within each:
plain import green first, **then** the `krcm::app` front end and surface 2.

- **P2.1 kr232 (4-5 days):** prefix machinery out, `krcm::*` aliases, options declared,
  guest builds at `krc/`, test names prefixed; then the front end. Also wire the console and
  keyboard options to the existing devices (`gaps.md` G-008); `--fs-*` stays a declared gap
  until G-022's block device and host filesystem land. *Exit:* 42/42, no
  `find_package(krc-*)`, kr232's surface-2 conformance rows green, the new input rows green.
- **P2.2 kr216 (4-5 days):** same, plus `find_dependency` fix, `project(VERSION)`, the
  `CheckDisassembly` decision, bundled-toolchain retirement; then the front end, `dis`/`size`
  commands, `-dis` executable deleted. `--fs-*` stays a declared gap until G-021's file
  device lands. *Exit:* 85/85 (or measured), presenter PPM identical, conformance rows
  green.
- **P2.3 kr32 (5-7 days):** debugger/DAP/UI removal (keeping `fault_report` for the trap
  rows), OS-image rebuild row green, krdbg's adapter still links; then the front end,
  surface 2, `os` command. *Exit:* ≈41 rows green, trap strings byte-identical, conformance
  rows green.

### P3 — Debugger import (3-5 days)

Move krdbg to `debugger/`; delete the vendored decoder and the kr16 adapter; link three
cores; delete the `add_subdirectory` blocks; normalise option forcing. *Exit:* 5 bare rows,
~20 with adapters, per-adapter goldens recorded, cross-VM smokes load compiler-built images.

### P4 — Compiler executed rows on in-tree VMs (2-3 days)

As §7.4. **Exit:** the three in-tree VMs register their rows unconditionally and deleting one
fails the configure; no conditional runner remains, so the row count is a property of the
source tree.

### P5 — One gate (3-5 days)

Generalise the six copies into `scripts/{gate-windows.ps1,gate-linux.sh,kr-mirror.sh,doctor.*}`;
one mirror at `~/mirrors/kr`; ARM64 adapted; sanitizer preset; row-count table asserted.
Retire `check-family.ps1`, `family-worker.ps1`, `family-linux.ps1` and the per-repo gates.
**Exit:** one command, one summary, one exit code, three platforms.

### P6 — Release packaging (3-5 days)

One `kr-<version>-<platform>` archive: three VMs, `krc`/`krld`, sysroot, runtime, docs;
deterministic zip + `SHA256SUMS`; `verify-release` builds twice and compares. Keep the
standalone `krc` toolchain package. **Archives are not committed** (Q13): the repository
carries source and the byte-goldens, and a release is a tagged build. **Exit:** unpack and
run all three VMs plus a compiled-and-run guest.

### P7 — Cleanup and retirement (3-5 days)

Docs index, history quarantine, archive the old repositories read-only, delete the parity
harness and transitional overrides. **Exit:** the old trees are untouched but unused; this
tree's gate is the only gate.

Total: roughly 40-60 engineer-days, dominated by the three front-end rewrites and the kr32
removal.

### After the tree is green

**Decided (Q5):** unify guest material into a top-level `guest/` tree with remapped goldens,
as its own commit once parity is locked — per-component for the migration, unified after.

**Optional:** normalise the three krdbg adapters' duplicated material into one. The guest
display/input bridge is done (goal item 19): one header-only
`debugger/include/krdbg/guest_display.h` is the `ITextDisplay` wrapper each adapter binds, and
the shared parity transcript in `debugger/tests/adapter_display_parity.h` holds all three
suites to the same behaviour; the console ports, framebuffers and loaders stay per machine
because they are machine facts (`debugger/docs/guest-display-adapters.md`). Still optional:
one `third_party/` and one font tree; one `debug-instruments.md`; a DAP endpoint in krdbg if
the workflow is still wanted.

**Required, not optional:** two filesystem projects. kr232 (`gaps.md` G-022) needs a block
device plus a sandboxed host filesystem so `--fs-*` match kr32; kr216 (`gaps.md` G-021)
needs a file device and file SYS calls, and **may not fit its stdio layer in 64 KiB** (R17).
Both are machine projects, not CLI ones, and should be scheduled immediately after their
VM's front-end phase rather than carried as "nice to have". The rest of the capability work
in `gaps.md` series G-0xx is optional until the owner pulls it in.

---

## 9. Risks

| # | Risk | Evidence | Mitigation |
|---|---|---|---|
| R2 | **Compiler rows vanish silently.** 379 register only when VM binaries exist; 877 without. | `krc/CMakeLists.txt:107-227` | P4 makes the three in-tree rows unconditional and fails if an executable is missing; the kr16 target and its rows are deleted in P1. |
| R3 | **The CMake rewrite breaks the compiler's tests.** 1137 `CMAKE_SOURCE_DIR` sites; boundary checks hard-fail. | `tests/CMakeLists.txt`, `CheckTreeBoundary.cmake:20-23` | Mechanical, reviewable replacement; full gate after P1 before any VM import. |
| R4 | **Guest bytes move because a path moved.** kr32 builds its OS images with `krc` and no `--source-root`, so bytes vary by checkout location. | `kr32/CMakeLists.txt:174-221`, `kr32os/build.{ps1,sh}` | Guest builds that feed a golden pass `--source-root`; kr32's OS build gains it in its own commit; no golden compares a path-bearing artefact unnormalised (R5). |
| R5 | **krdbg goldens drift.** Breakpoint/variables hashes render resolved source paths and already differ by platform. | `krdbg/CMakeLists.txt:478-484`, `goldens/*.hash` | Re-record in P3, in its own commit, old and new side by side; make rendering `sourceRoot`-relative. |
| R6 | **One configure multiplies coupling.** A top-level option or warning change affects every component. | four private warning interfaces | One policy block, per-component options in `cmake/KrOptions.cmake`. The CRT question disappears with kr16. |
| R7 | **Test-name collisions** (`vmcli_help`, `version`, `boundary` in two components). | kr216 + kr232 test lists | `kr_test()` prefix; counts unchanged; grep name-based scripts in the same commit. |
| R8 | **Sibling-path assumptions survive.** krdbg 55 `../krcompiler` refs and 38 `KRG_PREFIX` hits; compiler 85 `../kr32`, 43 `../kr232`, 19 `../kr216`; `/mnt/c/...` three times in `family-linux.ps1`. | per-repo grep | P5 replaces them; add a grep row failing on them. |
| R9 | **ARM64 and the mirror rot during the merge.** | `kr232/scripts/check-arm64.ps1`, family scripts | Bring mirror + ARM64 scripts over in P1, run them at every phase. |
| R10 | **Docs and ADRs lose authority.** 75 ADRs + ~40 docs with overlapping plans. | `docs/decisions/`, per-repo plans | One index, one numbering scheme, history quarantined. |
| R11 | **Host/guest confusion.** | two private guards | `KR_GUEST_ROOTS` + one guard module (§7.5). |
| R12 | **krdbg's kr32 adapter is the canary** for every kr32 pruning decision: four targets, embedded OS, disassembler. | `krdbg/adapters/kr32/CMakeLists.txt` | Build the adapter in the kr32 phase with a temporary target. |
| R13 | **AGENTS precedence inverts** if component files keep managed blocks ("subtree over root"). | DevTemplate precedence | Deviations-only component files; one managed block (§5.6). |
| R14 | **Licence gap blocks a clean first commit.** kr232 and kr216 have no `LICENSE`; two MIT texts. | `LICENSE` hashes | P0 decides; P1 commits one licence and one notices file. |
| R15 | **Version drift.** kr216 has no `project(VERSION)`, kr232 hardcodes its string. | root CMakeLists | P0 policy, P1 fixes the two gaps. |
| R16 | **Deleting the kr16 target churns test loops and docs.** Target-multiplied rows, corpus tiers, target tables and install entries all shrink together, and stale references will survive in docs and scripts. | target loops in `tests/CMakeLists.txt`; `docs/targets/kr16.md`; `cmake/RunKr16Image.cmake` | One dedicated commit, then a grep row that fails on `kr16` in tracked code outside `docs/history/` and the ADRs. |
| R17 | **kr216 may not fit a filesystem plus stdio in 64 KiB.** The address space is 64 KiB and wraps modulo 65536 (`kr216-isa.md:99`), `libc.c` is already 1,017 lines, and the SYS table stops at 5, so adding file calls and a stdio layer may exceed the space; the guest API may have to change, and stdio may have to follow the file API. | `kr216-isa.md` §13 and `:99`; `targets/kr216/runtime/{libc.c,syscalls.s}` | Ship the file API first, measure the image size, and add stdio only if it fits; record the deferral against `gaps.md` G-021 rather than forcing a cut-down stdio. |
| R18 | **Concurrent Windows and WSL suites may flake.** The compiler's own rules forbid overlapping suites: rows launch the same VM binaries, and an overlap once produced one failed executed test in 889. | `krcompiler/AGENTS.local.md:166-167` (the `jobs: 4` and overlapping-row histories) | Owner decision to overlap (2026-12-01). Isolate per suite: separate build trees, a separate VM-binary copy, distinct stage/work dirs. On a flake, serialize, record it, and do not retry until the cause is named. |

---

## 10. Decisions

All fifteen owner questions are decided as of 2026-12-01.

| # | Decision | Consequence |
|---|---|---|
| Q1 | §1.5 accepted: kr32 has no compiler left (its debugger is the drop), and kr216's bundled toolchain retires in favour of `krc`. | P2.3 deletes kr32's debugger, DAP and UI; P2.2 drops the bundled path; `krc` is the only compiler. |
| Q2 | **One configure** for the gate, plus per-component development configures (dual-mode `CMakeLists.txt`, per-agent build directories, optional dev prefix). A superbuild is rejected. | §4.4 is the agent protocol; §4.1, §5 and P1 stand as written; the install prefix, separate test roots and cross-tree VM discovery do not return. |
| Q4 | kr32's `gui`, `display` and DAP are given up; presentation returns on `krcm::presenter`. | `--display`/`--screenshot` on kr32 stay a numbered gap (G-002) until the presenter is wired; no DAP endpoint is built. |
| Q5 | Guest material stays **per component** for the migration; unification into a top-level `guest/` tree is a post-parity change with remapped goldens. | No recorded guest path moves before the gate is green; the post-parity step is scheduled, not optional-by-whim. |
| Q6 | Benchmarks stay **per component**. | A benchmark measures one machine's timing model; no cross-machine comparison surface is created. |
| Q9 | Normative documents stay **with their component**, indexed from the top-level `docs/`. | `krc` keeps the ADRs and `tree.md`; `krcm` keeps the CLI/display/presenter contracts; `docs/` holds cross-component material and the index. |
| Q10 | The five old repositories are **archived in place, read-only**, after P7. | The commit references in this plan remain valid and the rollback path exists; nothing is deleted. |
| Q11 | kr32's `src/vm/threads.cpp` is **deleted** in P2.3. | Dead code leaves with the debugger; history keeps the design. |
| Q12 | One reconciled MIT licence at the root covering every component, with kr232/kr216 explicitly included. | P0 reconciles the two texts; P1 commits it with the notices file. |
| Q13 | **Goldens only** are committed; release archives are build outputs with `SHA256SUMS` and the double-build verifier. | The repository stays small and reproducible; no prebuilt binaries in git. |
| Q15 | The remaining structurally inapplicable cells stay **named rejections**; the capability work (configurable RAM, a BIOS concept, a pointer device) is recorded in `gaps.md`, not promised. | The `n/a` list in `gaps.md` §1 is final for the migration; filesystems are excluded from it because they are required work (G-021, G-022). |

---

## 11. Appendix A — import list

Exclude everywhere: `build/`, `.git/`, `dist/`, `vm/`, `*.dir/`, `CMakeCache.txt`,
`CMakeFiles/`, `Testing/`, `$w/`, `$work/`, `sandbox/`, `*.o/*.obj/*.exe/*.dll/*.pdb/*.lib`,
`*.zip`, `.vs/`, root logs.

| From | Import |
|---|---|
| `krcompiler` → `krcm` | `src/display/` `src/presenter/` `include/krc/{display,presenter,vmcli}/` `docs/{vm-cli.md,vm-cli.schema.json,display-abi.md,presenter.md}` `cmake/{CheckVmcli*,CheckDisplay*,CheckPresenter*}` plus the new `src/app/` |
| `krcompiler` → `krc` | everything else: `CMakeLists.txt` `CMakePresets.json` `cmake/` `src/` (minus display/presenter) `include/krc/` (minus those three) `tools/` `tests/` `examples/` `benchmarks/` `sysroot/` `targets/` `third_party/` `docs/` `decisions/` `scripts/` `.gitattributes` `.gitignore` `LICENSE` `THIRD_PARTY_NOTICES.md` `README.md` `AGENTS*.md` `CLAUDE.md` `implementation.md` `plan.md` (the kr16 subtrees of `src/`, `targets/`, `sysroot/` and `docs/` are deleted in P1, §5.1) |
| `kr32` | `CMakeLists.txt` `CMakePresets.json` `cmake/` `src/` (minus `dap/`, `ui/`, `resources/`, `platform/`, the session half of `debug/`) `include/` (minus `ui/`, `platform/`, `resources/`, `file_dialog`, `dap/`, `debug/debug.h`) `tests/` `kr32os/` `examples/` (minus 11 unreferenced) `tools/embed_os/` `third_party/` `docs/` `scripts/` `.gitattributes` `.gitignore` `LICENSE` `README.md` `AGENTS*.md` `CLAUDE.md` `implementation.md` `KR32-plan.md` |
| `kr232` | `CMakeLists.txt` `CMakePresets.json` `cmake/` `src/` `include/` `targets/` `tests/` `examples/` `tools/` `docs/` `scripts/` `shots/` `.gitattributes` `.gitignore` `README.md` `AGENTS*.md` `CLAUDE.md` `kr232-{impl,isa,devices,plan}.md` `debug-instruments.md` |
| `kr216` | `CMakeLists.txt` `CMakePresets.json` `cmake/` `src/` `include/` `src216/` `tools/` `tests/` `examples/` `benchmarks/` `scripts/` `.gitattributes` `.gitignore` `README.md` `AGENTS*.md` `CLAUDE.md` `kr216-{impl,isa,display,plan}.md` `debug-instruments.md` |
| `krdbg` | `CMakeLists.txt` `CMakePresets.json` `cmake/` `src/` `include/` `apps/` `adapters/{kr32,kr216,kr232}/` `tests/` `goldens/` `third_party/` (minus `krc-debug`) `docs/` `scripts/` `shots/` `.gitattributes` `.gitignore` `LICENSE` `README.md` `AGENTS*.md` `CLAUDE.md` `PLAN.md` `implementation.md` `krdbg-newtarget.md` |

## 12. Appendix B — mechanical rewrites

| Pattern | Count (measured) | Where | Becomes |
|---|---|---|---|
| `${CMAKE_SOURCE_DIR}` → `${PROJECT_SOURCE_DIR}` | 1139 + 73 + 29 + 4 | compiler, kr216, kr32, krdbg adapters | component root |
| `find_package(krc-… CONFIG REQUIRED)` | ~10 sites | vm/kr232, vm/kr216, vm/kr32, debugger | delete; aliases exist |
| `../krcompiler/...` literals | 118 refs / ~50 files | krdbg 55/20, kr216 27/10, kr232 22/9, kr32 9/5, compiler 5/4 | `${KR_KRC_ROOT}/...` |
| `../kr32`, `../kr216`, `../kr232` build-output fallbacks | compiler: 85/19/43 refs; krdbg 34 | `krc/CMakeLists.txt:130-207`, krdbg CMake/presets/scripts | `${KR_EXECUTABLE_DIR}` / `KR_VM_ROOTS` |
| `family-prefix`, `family-prefix-release`, `KRG_PREFIX` fallbacks | 34 + 38 in krdbg (17 files); ~20 elsewhere | scripts + presets | gone (or `--toolchain` for krdbg's chain) |
| `/mnt/c/Users/kevin/repos/...` | 12 (3 in `family-linux.ps1`) | gate/mirror scripts | repo-relative mirror source |
| `add_test(NAME …)` | ~1400 | all components | `kr_test(NAME <component>.<name> …)` |
| `CMAKE_RUNTIME_OUTPUT_DIRECTORY` | 3 definitions | compiler, kr232 | one top-level definition |
| warnings interfaces | 3 private copies | compiler, kr232, krdbg | one `kr_warnings` interface |
| `.gitattributes` | 5 incompatible files | every repo | one root file; `binary` for goldens |
| `project(... VERSION ...)` | kr216 missing, kr232 literal | vm/kr216, vm/kr232 | declare and generate |
| helpers to hoist | `KrGuest.cmake` ×3 byte-identical; `check-vmcli-schema.mjs` ×2 identical, absent from the compiler; `embedded_fonts.cpp` (kr32 3977, krdbg 2999); `krc-debug` ×2 | → `cmake/`, `krcm/tools/`, `krc::debug` | one copy each |
| library relocation | display (580), presenter (3,183), vmcli (1,955), 4 docs, 7 rows, 3 configs | `krcompiler` → `krcm/` | `krcm::` targets, `<krcm/…>`, package `krcm` |
| `main()` and the front end | three per-VM mains + parse/dispatch | `vm/*/src/main.cpp` | `krcm::app_entry` + one factory per VM |
| kr16 removal | one VM tree, one krdbg adapter, one compiler target | `vm/kr16`, `adapters/kr16`, `src/backend/*kr16*`, `src/asm/*kr16*`, `src/linker/*kr16*`, `targets/kr16`, `sysroot/kr16`, `KRC_KR16_VM`, `RunKr16Image.cmake` | not imported; target support deleted in P1 |

## 13. Appendix C — what makes this safe to review

- Every statement points at a file, a line range, or a measured count; where a count is a
  script's assertion rather than a measurement, it says so.
- Deletions are the owner's explicit request and land with their row counts updated.
- The import phases change no machine behaviour; surface 2 is the only contract change, it
  is written down first, and it has no compatibility layer to carry.
- The old repositories are never modified, so the rollback is "stop using the new tree".
