# scripts

The entry points the tree uses for gates, releases, packaging and the canonical
toolchain collections.

| Script | Purpose |
|---|---|
| `doctor.ps1` / `doctor.sh` | Report whether the host has the tools a gate needs; non-zero when one is missing. |
| `gate-x64.ps1` | x64 gate entry point on the Windows dev host. `-Batch` is the fast ordinary gate (Windows Debug + Linux GCC Debug, canonical skipped); default is Windows Debug/Release; `-IncludeLinux` is the full six-row matrix. Clean builds, one suite at a time, row assertions. `-WhatIf` prints the plan. |
| `gate-x64.sh` | Linux half of `gate-x64.ps1`, and the four-row x64 gate on a native Linux host; from a `/mnt` checkout it refreshes the ext4 mirror and re-executes there. `--plan` prints the plan. |
| `gate-arm64.ps1` | ARM64 gate over SSH. Routine default reuses persistent `~/repos/kr-arm64-routine` worktrees: `bitwhiz` runs `linux-sanitize --exclude-label "extended\|arm64-extended"` (the exclusion lists are `scripts/x64-extended-tests.txt` for `extended` and `scripts/arm64-extended-tests.txt` for `arm64-extended`), `bitsplit` runs gcc/clang debug; `-Full` runs all four in fresh worktrees with full sanitize. `-Site surprise` selects `bitsmack`/`bitscratch`. `-Mode single` and `-PlanOnly` supported. See [`docs/arm64-build-test.md`](../docs/arm64-build-test.md). |
| `gate-windows.ps1` | Windows host gate: doctor, configure, build, test, row-count assertion. `-SkipCollect` leaves the canonical collection to the caller. |
| `gate-linux.sh` | Linux host gate; from a `/mnt` checkout it refreshes and re-executes from the ext4 mirror. `--no-collect` leaves the canonical collection to the caller; `--exclude-label` is a CTest label regex passed verbatim to `ctest -LE` (for example `extended\|arm64-extended`) and selects the matching `*-quick` row section; `--ccache` uses ccache when installed. |
| `assert-rows.sh` | Assert a preset's ctest row counts against `row-counts.tsv`; `--exclude-label` is the same CTest label regex and selects the matching quick section. |
| `push.ps1` | Root push helper: classifies docs-only vs code changes; code runs `gate-x64.ps1 -Batch` (`-Full`: `-IncludeLinux`), requires a PASS summary at HEAD, and pushes only on pass; `-DryRun` prints the decision without building or pushing. |
| `release.ps1` / `release.sh` | Deterministic release archive, `SHA256SUMS` and install tree. Both fold installed/packed text to LF; the Linux script takes `--build-dir`/`--out-dir` so verification never fills `bin/`. |
| `verify-release.ps1` / `verify-release.sh` | Build the archive twice, compare it byte for byte, then run it unpacked. Both snapshot canonical `bin/` and assert LF text assets; neither may change the collection. |
| `parity.ps1` | Compiler byte-parity harness over the frozen corpus. |
| `kr-mirror.sh` | Refresh `~/mirrors/<repo>` for a Linux build; one mirror, one writer. |
| `measure-code-size.py` | Measure code size against `code-size-baselines.tsv`. |
| `measure-kr232-allocator.py` / `.ps1` | Fixed-corpus kr232 allocator measurement: instruction and byte size, emitted frames, VM steps and allocator signals; compare against a saved baseline. |
| `refresh-canonical-bins.ps1` / `.sh` | Build, collect and verify `<repo>/bin` and `<repo>/bin/debug`; safe while a collection executable runs. |
| `update-extended-tests.ps1` | Recompute the measured `extended` / `arm64-extended` lists and the `[sanitize-quick]` / `[sanitize-quick-arm64]` row sections from CTest cost data using `extended-tests-policy.json`. `-Check` (default) is read-only and exits 1 on drift; `-Update` rewrites only the two lists and the two quick sections and prints the reviewable added/removed names and count changes. |
| `tests/` | Focused script tests; today the canonical-refresh test pair. |
| `release-trial/` | Release-layout trial tooling: staging and restage runbook, promotion list, examples matrix, KDBG/SDK/DAP probes; see `release-trial/README.md`. |

## Family gate, pre-merge imports and CI

The root scripts in the table above are the merged tree's gate entry points.
The ordinary x64 batch gate is `scripts/gate-x64.ps1 -Batch` (Windows Debug +
Linux GCC Debug, canonical refresh skipped). `scripts/gate-x64.ps1 -IncludeLinux`
is the nightly/milestone full six-row matrix; `scripts/gate-x64.sh` is its Linux
half and the native Linux x64 entry point. There is **no remote CI** configured and no
`check-family.ps1` in this tree or its history; every gate is a local run on
the host named. The Q4 decision brief is
[`docs/q4-family-gate-decision-brief.md`](../docs/q4-family-gate-decision-brief.md).
ARM64 is a separate local gate: `scripts/gate-arm64.ps1` uses SSH to the
`bitwhiz`/`bitsplit` Raspberry Pi builders at the current Carnation site;
default routine mode uses persistent worktrees and excludes the `extended`
and ARM64-measured `arm64-extended` labels from `linux-sanitize`. The lists
are `scripts/x64-extended-tests.txt` (104 x64-measured rows) and
`scripts/arm64-extended-tests.txt` (186 ARM64-measured rows); both label rows
>=60 s on their platform's sanitize cost data except the same named kept
representatives in `scripts/extended-tests-policy.json`, and are maintained by
`scripts/update-extended-tests.ps1`. Routine asserts `[sanitize-quick-arm64]`
(1545 rows); `-Full` is the clean milestone matrix and includes every row.
`-Site surprise` selects the equivalent `bitsmack`/`bitscratch` pair on the
separate Surprise network. Its procedure and host split are in
[`docs/arm64-build-test.md`](../docs/arm64-build-test.md). The x64 gate does not
run or contact ARM64.

The T2/M-37 and H-13 review paths (`gate-clean.ps1`, `install-tools.ps1`,
`check-family.ps1`, the pre-merge `gate-windows.ps1`/`gate-linux.sh`/
`verify-release.ps1`, and `docs/kr-build-instructions.md`) refer to the
imported pre-merge copies under `krc/scripts/` and `krc/docs/`, not to the
root scripts. [`krc/scripts/README.md`](../krc/scripts/README.md) lists every
reviewed script or build document with its status and current replacement.

## x64 gate

`scripts/gate-x64.ps1` is the x64 gate entry point on the Windows dev host (Developer
PowerShell for VS 18, with WSL available). The ordinary batch gate is `-Batch`:
**Windows Debug + Linux GCC Debug only**, one suite at a time, with canonical
refresh skipped. By default it runs Windows Debug and Release only; `-IncludeLinux`
runs the full six-row nightly/milestone matrix:

| Row | Preset | Runner |
|---|---|---|
| Windows Debug | `windows-msvc-debug` | `scripts/gate-windows.ps1 -SkipCollect` |
| Windows Release | `windows-msvc-release` | `scripts/gate-windows.ps1 -SkipCollect` |
| Linux GCC Debug | `linux-gcc-debug` | `scripts/gate-x64.sh` → `scripts/gate-linux.sh --no-collect` |
| Linux Clang Debug | `linux-clang-debug` | `scripts/gate-x64.sh` → `scripts/gate-linux.sh --no-collect` |
| Linux ASan/UBSan | `linux-sanitize` | `scripts/gate-x64.sh` → `scripts/gate-linux.sh --no-collect` |
| Linux GCC Release | `linux-gcc-release` | `scripts/gate-x64.sh` → `scripts/gate-linux.sh --no-collect` |

Each row runs `scripts/doctor`, configures, builds, runs the full suite and asserts
`scripts/row-counts.tsv` through the existing gate scripts; the expected counts are
`[default]` for the five non-sanitize rows and `[sanitize]` for `linux-sanitize`.
Rows never overlap in time.

```powershell
# Plan only: prints every deletion, row command, canonical refresh and the Linux
# plan, changes nothing. Exits non-zero when a real run would refuse preflight.
pwsh -File scripts/gate-x64.ps1 -WhatIf

# Fast batch gate: Windows Debug + Linux GCC Debug, no canonical refresh.
pwsh -File scripts/gate-x64.ps1 -Batch

# Windows Debug + Release at a clean committed tip; refreshes the Windows canonical
# collections at the end. This is the default gate while the Linux matrix is deferred.
pwsh -File scripts/gate-x64.ps1

# The full six-row matrix (Windows + Linux) with canonical refresh; stop only the
# five canonical executables if the final refresh needs them.
pwsh -File scripts/gate-x64.ps1 -IncludeLinux -StopRunning

# Selected rows only; no canonical refresh.
pwsh -File scripts/gate-x64.ps1 -SkipCanonical
```

```sh
# Native Linux x64 host: the four Linux rows and the canonical refresh.
bash scripts/gate-x64.sh

# Plan only for the Linux half; from a /mnt checkout it predicts the mirror refresh.
bash scripts/gate-x64.sh --plan

# Native Linux fast batch row only (no canonical refresh).
bash scripts/gate-x64.sh --batch
```

Preconditions and order:

- The tree must be clean (`git status --porcelain` empty) and HEAD readable. The gate
  records the full revision and refuses before deleting or building anything
  otherwise. It re-checks the clean tree and the same HEAD after every row, before
  each refresh and at the end; a change stops the run, and a run that saw the tree
  change is not reported PASS.
- The gate deletes the selected preset build trees — `build/windows-msvc-debug` and
  `build/windows-msvc-release`, plus the mirror's four `build/linux-*` trees when
  `-IncludeLinux` is passed — before the rows that use them, so a PASS is clean-build
  evidence rather than incremental objects. Run it only when no other build is using
  those trees.
- Linux rows run in WSL from the ext4 mirror (`~/mirrors/kr`). `scripts/gate-x64.sh`
  refreshes the mirror once from the `/mnt` checkout through `scripts/kr-mirror.sh`
  and builds there. The mirror has no `.git`, so when the script re-executes in the
  mirror it exports the source checkout's `GIT_DIR`/`GIT_WORK_TREE`: the Linux `krc`
  then reports the verified revision instead of `unknown`, and the Linux canonical
  refresh can verify it. A standalone `gate-linux.sh` run in the mirror still reports
  `unknown`. The Linux half also raises the stack limit (`ulimit -s unlimited`) for the
  documented GCC 15 collector workaround; `gate-linux.sh` caps x86_64 builds at eight
  jobs.
- Rows build with `KR_BIN_COLLECT=OFF` (`-SkipCollect` / `--no-collect`), so they do
  not write the canonical collections. Only after every selected row passes at the
  same clean revision does the gate refresh them: `refresh-canonical-bins.ps1` for the
  Windows `bin/` and `bin/debug/`, and (with `-IncludeLinux`) `refresh-canonical-bins.sh`
  for the mirror's collections. Both collect from the verified gate build trees
  (`-SkipBuild`/`--skip-build`) and are then checked (`-Check`/`--check`); a failed
  refresh fails the gate. `-SkipCanonical` skips both. The normal `gate-windows.ps1` /
  `gate-linux.sh` behavior — default rows fill the collection — is unchanged.
- A failing row or canonical refresh stops the run with a summary naming the row, the
  reason and the log path; later rows do not run and no later refresh is attempted.
  Logs and `summary.txt` go under `build/gate-x64/<UTC stamp>/` (or `-LogDir`); the
  Linux half keeps its own per-row logs there too.
- `-WhatIf` (and `scripts/gate-x64.sh --plan`) prints predicted refusals and exits
  non-zero when a real run would refuse before the first build; it exits zero only for
  a clean preflight. On Windows, `-IncludeLinux -WhatIf` also runs the Linux half's
  `--plan` in WSL as the Linux preflight; the default Windows-only plan does not
  contact WSL.
- ARM64 is outside the x64 gate: it is handled by `scripts/gate-arm64.ps1` and
  [`docs/arm64-build-test.md`](../docs/arm64-build-test.md); this gate runs no
  ARM64 step and contacts no ARM64 host.

On a native Linux x64 host, `scripts/gate-x64.sh` is the x64 gate entry point (run it
with `bash scripts/gate-x64.sh`): it runs the four Linux rows (clean builds, one suite
at a time, full suites and row assertions), then refreshes and checks the checkout's
canonical collections. The Windows MSVC rows are not reachable there. It accepts
`--plan`, `--skip-canonical`, `--stop-running` and `--log-dir`.

Limits: the full six-row matrix needs the Windows host and `-IncludeLinux`; the Linux
rows need WSL with `rsync` and the mirror; the gate owns the selected preset build
trees it deletes; and the
final refresh does not replace a collection that a canonical executable is running
in unless `-StopRunning` / `--stop-running` is given. A failed run — and
`-SkipCanonical` — refreshes nothing: the Windows `bin/` and `bin/debug/` keep their
previous contents, while the mirror refresh removes `~/mirrors/kr/bin`, so a failed or
canonical-skipped Linux half leaves the mirror without collections until a later
`linux-gcc-debug`/`linux-gcc-release` row or refresh fills them.

## Extended-test label maintenance

`scripts/update-extended-tests.ps1` recomputes the measured long-test labels
and the two quick row-count sections from CTest cost data:

- `scripts/x64-extended-tests.txt` — the x64-measured `extended` label (104
  rows at 2026-12-29);
- `scripts/arm64-extended-tests.txt` — the ARM64-measured `arm64-extended`
  label (186 rows; rows left after the x64 `extended` rows are removed);
- `scripts/row-counts.tsv` `[sanitize-quick]` (1734 rows) and
  `[sanitize-quick-arm64]` (1545 rows).

The rule is in `scripts/extended-tests-policy.json`: a row is labelled on a
platform when its sanitize cost data shows >=60 s elapsed, except the 17 named
kept slow representatives, which are never labelled and stay in the routine
smoke set. The two lists are disjoint; their union is the 290 rows excluded by
`--exclude-label "extended|arm64-extended"`. The full `[sanitize]` /
`[sanitize-arm64]` sections and every `-Full` row are untouched, and no x64
gate passes `--exclude-label`: `[sanitize-quick]` is a consistency section.

Cost data is CTest's `Testing/Temporary/CTestCostData.txt`. Take the x64 file
from a `linux-sanitize` build tree (for example the WSL mirror
`~/mirrors/kr/build/linux-sanitize/Testing/Temporary/CTestCostData.txt` after
the full x64 gate) and the ARM64 file from the bitwhiz `linux-sanitize` build
tree; keep the snapshots with the gate evidence. `-Check` (the default) is
read-only, prints every added/removed name and every changed quick count, and
exits 1 on drift. `-Update` rewrites only the two lists and the two quick
sections, prints the same reviewable diff, and refuses a slow row whose prefix
has no per-directory CMake label loop. The label loops read the shared lists
from `krc/tests/CMakeLists.txt` (`krc_`, `krld_`), `debugger/CMakeLists.txt`
(`krdbg_`), `vm/kr232/CMakeLists.txt` (`kr232_`), and on ARM64
`vm/kr216/tests/CMakeLists.txt` (`kr216_`).

The current lists were recomputed on 2026-12-29 from the 1746bd8 x64
`linux-sanitize` cost data (1838 rows; 114 >=60 s; 10 kept -> 104 `extended`)
and the 0545a83 bitwhiz snapshot (1805 rows; 277 >=60 s; 203 after the x64
`extended` rows are removed; 17 kept -> 186 `arm64-extended`). Snapshots and
the before/after `-Check` logs are under `build/extended-tests-maintenance/`;
the evidence and selection rule are in
[`docs/arm64-build-test.md`](../docs/arm64-build-test.md#routine-arm64-sanitize-smoke-set).

```powershell
# Read-only: recompute and report drift (exit 1 when the files need updating).
pwsh -NoProfile -File scripts/update-extended-tests.ps1 `
    -X64CostData build/extended-tests-maintenance/x64-sanitize-1746bd8.CTestCostData.txt `
    -Arm64CostData build/extended-tests-maintenance/arm64-sanitize-0545a83.CTestCostData.txt -Check

# Rewrite the two lists and the two quick sections from the same data.
pwsh -NoProfile -File scripts/update-extended-tests.ps1 `
    -X64CostData build/extended-tests-maintenance/x64-sanitize-1746bd8.CTestCostData.txt `
    -Arm64CostData build/extended-tests-maintenance/arm64-sanitize-0545a83.CTestCostData.txt -Update
```

The focused test is `pwsh -NoProfile -File scripts/tests/test-update-extended-tests.ps1`.

## Push helper

`scripts/push.ps1` is the root push helper; the inherited `krc/scripts/push.ps1`
describes the pre-merge family gate and is not the root push path. It classifies
the commits a push would publish plus uncommitted paths as documentation-only
(Markdown, `docs/`, `.agents/`, `LICENSE`) or code. Documentation-only work needs
no build. Code, tests, fixtures and scripts run the fast batch gate
`pwsh -File scripts/gate-x64.ps1 -Batch` on the clean tree; `-Full` runs the full
six-row `pwsh -File scripts/gate-x64.ps1 -IncludeLinux` gate instead. The helper
requires the gate's `summary.txt` to record `gate-x64: PASS`, the current HEAD
revision and a full PASS row count for every row the selected gate runs, and
only then runs `git push` (never with `--force`). A dirty tree refuses before the
gate because `gate-x64.ps1` requires a clean tree at HEAD.

```powershell
pwsh -File scripts/push.ps1 -DryRun          # decision + gate command only
pwsh -File scripts/push.ps1                  # batch gate, push on PASS
pwsh -File scripts/push.ps1 -Full           # full six-row gate, push on PASS
pwsh -File scripts/push.ps1 -Base origin/main
```

`-LogDir <dir>` overrides the gate log directory (default
`build/push-gate/<UTC stamp>`). `-Remote` names the remote used when the branch
has no upstream. The decision/dry-run and gate-refusal paths are tested by
`pwsh -File scripts/tests/test-push.ps1` without pushing.

## kr232 allocator measurement

`measure-kr232-allocator.py` compiles a fixed corpus (BalancedTree and its
`insert` clones, `<string>`, `<vector>`, StartrekNG, the kernel-blit image and
the display runtime driver) at `-O2` and `-O1`, and prints instruction count,
KRO text bytes, emitted frame bytes, VM steps and allocator signal counts. Raw
assembly, objects, images, `--dump-stats` output, `summary.tsv`, `functions.tsv`,
`commands.txt` and `toolchain.txt` go under `build/local-alloc-measure/<tag>/`.

The baseline captured at krc revision 45d4f47 is
`scripts/kr232-allocator-baseline.tsv` (summary rows; the full baseline with
`functions.tsv` and raw outputs is `build/local-alloc-measure/baseline/`).
Compare a run against it with:

```powershell
python scripts/measure-kr232-allocator.py --tag current --compare-to scripts/kr232-allocator-baseline.tsv
pwsh -File scripts/measure-kr232-allocator.ps1 --tag current --compare-to build/local-alloc-measure/baseline/summary.tsv
```

The corpus, metric and signal definitions, the `--far-calls` split between the
static and image builds, and the historical-compiler recipe are documented in
the script's docstring.

## Canonical bin collections

The five shipped executables — `krc`, `krld`, `kr32`, `kr216` and `kr232` — live
in two canonical collections under the repository root:

| Configuration | Collection | Filled by |
|---|---|---|
| Release | `<repo>/bin` | `windows-msvc-release` / `linux-gcc-release` |
| Debug | `<repo>/bin/debug` | `windows-msvc-debug` / `linux-gcc-debug` |

A collection is a working toolchain root, not just a binary directory: it also
carries `share/krc/sysroot`, so `<vm> dbg --load <source>` compiles the source
with the `krc` and `krld` beside it. `bin/` is build output and is not committed.

The root `kr_bin` target fills a collection during a normal default-preset build
(`cmake --build --preset windows-msvc-debug`). It copies each file in place, so a
build that runs while one of the collection's own executables is running fails
part-way through the copy: Windows locks a running executable's image, and a VM,
the debugger or the compiler is exactly the process a collection is used for.
`refresh-canonical-bins.ps1` / `.sh` is the safe form of the final refresh.

### Refresh

The refresh script configures and builds in a build directory it owns, with
`KR_BIN_COLLECT=OFF` so the build never writes the collection, stages the whole
set, verifies the built compiler's revision, and swaps the set in with a
backup/rollback. It builds only the canonical targets (the five executables and
the staged runtimes/sysroot), not the test suite.

```powershell
# Debug collection, the inner-loop collection (default)
pwsh -File scripts/refresh-canonical-bins.ps1

# Both collections at the current HEAD, stopping only the canonical executables
pwsh -File scripts/refresh-canonical-bins.ps1 -Configuration Debug,Release -StopRunning

# Release collection only (release packaging)
pwsh -File scripts/refresh-canonical-bins.ps1 -Configuration Release
```

```sh
# Linux / WSL: from a /mnt checkout this refreshes ~/mirrors/kr and re-executes there
sh scripts/refresh-canonical-bins.sh
sh scripts/refresh-canonical-bins.sh --configuration Debug,Release --stop-running
sh scripts/refresh-canonical-bins.sh --configuration Release
```

Defaults: the `windows-msvc-<configuration>` preset on Windows and
`linux-gcc-<configuration>` elsewhere, built under
`build/refresh-canonical/<preset>`. `-Preset` / `--preset` and `-BuildDir` /
`--build-dir` override them; `-SkipBuild` / `--skip-build` collects from an
existing build directory instead (the default one, or `-BuildDir` /
`--build-dir`, which limits the run to a single configuration).

### Lock handling

Before the swap the script checks whether any collection executable is held. On
Windows the check is a `FileShare.None` open plus a `Win32_Process` image-path
match; on Linux it is `/proc/<pid>/exe` plus an `ETXTBSY` write attempt.

- **Without `-StopRunning` / `--stop-running`** a locked collection is reported
  with the owning process name and PID and the run fails **before anything is
  replaced**. The lock is checked once before the build (so a long build is not
  started for nothing) and again before the swap.
- **With `-StopRunning`** only processes whose image is one of the five
  collection executables are stopped, after the build. A lock held by any other
  process is still reported and left alone. The script waits
  `-StopTimeoutSeconds` / `--stop-timeout` (default 10) for the executable to be
  released.

Stopping a running VM or debugger discards its unsaved session; that is why it is
an explicit switch.

### Revision stamp and `-Check`

Every refreshed collection carries `.revision`, a `key=value` file:

```text
# kr canonical collection - written by scripts/refresh-canonical-bins.ps1
format=1
revision=<40-character git revision>
configuration=Debug
version=0.2.0
platform=windows-x64
created=2026-12-05T07:32:35Z
krc=<sha256>
krld=<sha256>
kr32=<sha256>
kr216=<sha256>
kr232=<sha256>
sysroot=<sha256 of the sysroot manifest>
sysroot_files=74
```

The revision is what the built `krc` reports from its configure-time stamp; a
build directory configured at another revision fails the refresh instead of
being collected. The VMs do not print a revision, so their bytes are pinned by
the listed SHA-256. The sysroot hash is the SHA-256 of the sorted
`relative-path  sha256` manifest, so adding, removing or changing any staged file
fails `-Check`.

```powershell
pwsh -File scripts/refresh-canonical-bins.ps1 -Check
pwsh -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release
pwsh -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release -AllowStaleRevision
```

```sh
sh scripts/refresh-canonical-bins.sh --check
sh scripts/refresh-canonical-bins.sh --check --configuration Debug,Release
sh scripts/refresh-canonical-bins.sh --check --allow-stale-revision
```

`-Check` recomputes every executable hash and the sysroot manifest, checks the
stamp's configuration and format, and compares the stamp's revision with the
tree's HEAD (or `-Revision` / `--revision`). A collection whose stamp names an
older revision fails, because the canonical collection is the current tree's
toolchain root; `-AllowStaleRevision` reports that as a warning and verifies
integrity only. Exit code is 0 on success and 1 on any failure; the messages name
the file and the action (usually "run a refresh").

### Limits

- **Windows:** run from Developer PowerShell for VS 18 (`cmake` and `cl` on
  `PATH`). The build directory is `build/refresh-canonical/<preset>` unless
  overridden.
- **Linux/WSL:** like the gate, the script runs from the ext4 mirror when started
  from `/mnt/c` (it refreshes `~/mirrors/kr` and re-executes itself). `--in-place`
  opts out for a deliberate mount build or a check of a scratch collection.
  Refresh needs `cmake`, `git` and `sha256sum`.
- **Swap semantics:** a collection is replaced as a set with the previous set
  moved aside and restored on failure, so a failed refresh never leaves a mixed
  set on disk. It is not atomic against a reader that opens files during the
  swap window; the lock check exists to keep that window free of collection
  processes.
- A stamp from an interrupted refresh (`<collection>/.refresh-backup` present)
  is refused with its path named; inspect and remove it, then refresh again.
- Replacing a collection on a different volume than the repository may copy
  rather than rename; the rollback still applies but the window is longer.
- A process holding a collection file that is not running its executable
  (a debugger with the image open, an indexer) cannot be attributed on Windows;
  it is reported as unidentified and never stopped.

### Tests

```powershell
pwsh -File scripts/tests/test-refresh-canonical-bins.ps1
```

```sh
sh scripts/tests/test-refresh-canonical-bins.sh
```

Both build a fake build tree and a fake executable that reports a version and
can hold itself alive, then cover a fresh refresh, a tampered file, a stale
revision, a locked collection (no partial replacement, owner PID in the message)
and `-StopRunning`. The Windows test compiles with `cl`, so it needs Developer
PowerShell.
