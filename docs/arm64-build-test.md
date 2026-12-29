# ARM64 build and test procedure

This is the current, single procedure for building and testing the merged KR
tree on the Raspberry Pi ARM64 builders. It replaces the old per-component
ARM64 notes and the old sibling-checkout scripts.

There is **no remote CI** and there are **no `linux-arm64` CMake presets**. The
ARM64 hosts build natively with the same architecture-neutral Linux presets as
other Linux hosts:

- `linux-gcc-debug`
- `linux-clang-debug`
- `linux-gcc-release`
- `linux-sanitize`

Do not cross-compile ARM64 from x64.

## 1. Current sites and host layout

We work from two physical locations. The **current location is Carnation, WA**
(outside Seattle); the other common site is **Surprise, AZ**. Each site has an
equivalent two-machine ARM64 builder pair reachable through the developer's
`~/.ssh/config`:

| Site | Host | Role in the normal split | Presets |
|---|---|---|---|
| **Carnation, WA** (current) | `bitwhiz` | Sanitizer builder | `linux-sanitize` |
| | `bitsplit` | Compiler/release builder | `linux-gcc-debug`, `linux-clang-debug`, `linux-gcc-release` |
| **Surprise, AZ** | `bitsmack` | Sanitizer builder | `linux-sanitize` |
| | `bitscratch` | Compiler/release builder | `linux-gcc-debug`, `linux-clang-debug`, `linux-gcc-release` |

**The two pairs are not on the same network.** `bitwhiz`/`bitsplit` are the
Carnation pair; `bitsmack`/`bitscratch` are the Surprise pair. Do not assume the
Surprise aliases are reachable from the Carnation network: a session needs to
be at Surprise or otherwise have a route to that network. When the
`bitwhiz`/`bitsplit` pair is unavailable, the fallback is to try
`bitsmack`/`bitscratch` as the ARM64 runners from the Surprise network (or a
working route to it), using the same role split.

The normal split runs a site's two hosts **concurrently**.
`linux-sanitize` stays on the sanitizer host (`bitwhiz` at Carnation,
`bitsmack` at Surprise). The pair is selected explicitly: the runner defaults
to the current site, Carnation, and `-Site surprise` selects Surprise.

**Single-host fallback:** any Pi in either pair can run all four presets
sequentially if the other host at that site is unavailable. The presets are
arch-neutral, so no different preset is needed on ARM64.

Each builder has a main checkout at `~/repos/kr` with an `origin` remote. Leave
that checkout's branch and working tree alone. Routine gates reuse one
detached `~/repos/kr-arm64-routine` worktree per host at the tested SHA, so its
ignored build trees stay incremental between runs. The gate enables ccache when
it is installed on the host. `-Full` is the clean nightly/milestone gate and
uses a fresh disposable worktree.

Quick checks:

```powershell
# Run these only for the pair whose network you can reach.
# Carnation current pair:
ssh bitwhiz 'uname -m; git -C "$HOME/repos/kr" remote -v; df -h "$HOME" | tail -1'
ssh bitsplit 'uname -m; git -C "$HOME/repos/kr" remote -v; df -h "$HOME" | tail -1'

# Surprise fallback pair (only from Surprise network / a route to it):
ssh bitsmack 'uname -m; git -C "$HOME/repos/kr" remote -v; df -h "$HOME" | tail -1'
ssh bitscratch 'uname -m; git -C "$HOME/repos/kr" remote -v; df -h "$HOME" | tail -1'
```

`uname -m` must print `aarch64`. Each selected Pi must be able to fetch the
commit from GitHub; the runner fetches `origin` on each host. If a host cannot
reach origin, copy the commit first (for example with a git bundle) and make
it reachable in `~/repos/kr` before running.

The dedicated `~/repos/kr-arm64-routine` worktree is the normal reusable
build tree. Other old `~/repos/kr-arm64-gate-*` / `~/repos/kr-final-gate-*`
worktrees are not part of the normal procedure. Do not create ad-hoc long-lived
copies of the repository for ARM64 runs.

## 2. Recommended: automated two-host gate

From the repository root on the Windows dev host:

```powershell
# Routine fast gate (default): persistent worktrees; sanitize runs the representative smoke set
# (excludes the extended and ARM64-measured arm64-extended rows).
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main

# Full clean nightly/milestone matrix: all four presets, full sanitize.
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main -Full

# Surprise fallback pair; reach that network first.
pwsh -File scripts/gate-arm64.ps1 -Site surprise -Revision origin/main
```

The script:

1. Fetches `origin` and resolves `-Revision` to a full 40-character commit SHA.
2. Routine mode reuses `~/repos/kr-arm64-routine` on each Pi, resets it to the
   tested SHA while keeping ignored build trees, and enables ccache when
   installed. `-Full` instead generates a temporary
   `~/repos/kr-arm64-gate-<short-sha>-<UTC-stamp>-<pid>` worktree.
3. On the site's sanitizer host (**bitwhiz** at Carnation, **bitsmack** at
   Surprise), updates the worktree and runs
   `scripts/gate-linux.sh --preset linux-sanitize --no-collect --in-place`.
   Routine mode adds `--exclude-label "extended|arm64-extended"` (the routine
   smoke set described below); `-Full` runs the full suite.
4. On the site's other host (**bitsplit** at Carnation, **bitscratch** at
   Surprise), creates its detached worktree and runs the same command
   for `linux-gcc-debug` and `linux-clang-debug` in that order. `-Full` adds
   `linux-gcc-release`.
5. Writes local logs to
   `build/gate-arm64/<short-sha>/<sanitizer-host>.log` and
   `<other-host>.log`, plus `summary.txt` in the same directory.
6. `-Full` removes both remote worktrees (and their build trees) on exit,
   including on failure. Routine mode keeps its incremental worktrees, then
   reports PASS/FAIL.

The commit must be **pushed**: the selected Pis fetch from `origin` independently. The
working tree on the dev host does not need to be clean to run the gate, but
build the SHA you actually pushed.

Useful variants:

```powershell
# Preview the resolved SHA, hosts, presets and paths without SSH or writes.
pwsh -File scripts/gate-arm64.ps1 -PlanOnly -Revision origin/main

# Preview/select the Surprise pair.
pwsh -File scripts/gate-arm64.ps1 -PlanOnly -Site surprise -Revision origin/main

# Single-host fallback: run all four presets sequentially on one Pi.
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitsplit -Full
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitwhiz -Full
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitscratch -Site surprise -Full
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitsmack -Site surprise -Full

# Keep a failed worktree for remote inspection; remove it manually afterwards.
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main -Full -KeepWorktrees

# Put evidence somewhere other than build/gate-arm64/<short-sha>.
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main -EvidenceDir build/gate-arm64/my-run
```

`-SkipFetch` skips the local fetch and resolves `-Revision` from already-known
local objects. The Pis still fetch. Do not use `-KeepWorktrees` for normal runs;
it exists only to debug a failing `-Full` row. The runner does not delete old
full-run worktrees from interrupted runs automatically; inspect and remove them
manually (Section 4). Routine `~/repos/kr-arm64-routine` is intentionally kept.

### What PASS means

Each host prints `ARM64-PRESET-RESULT ... status=PASS` for every expected
preset. Within each preset, `scripts/gate-linux.sh` runs the doctor, configures,
builds, runs the CTest preset, and runs `scripts/assert-rows.sh <preset>`. Row
counts come from the `[arm64]`, `[sanitize-quick-arm64]` and (for `-Full`)
`[sanitize-arm64]` sections of `scripts/row-counts.tsv`; always read the
current file. Routine sanitize excludes the x64-measured `extended` label
(104 rows) and the ARM64-measured `arm64-extended` label (186 rows; the lists
in `scripts/x64-extended-tests.txt` and `scripts/arm64-extended-tests.txt`,
leaving the 17 named representative slow rows in the run); the quick ARM64
section currently expects 1545 rows. `-Full` asserts the full
`[sanitize-arm64]` section (1835 rows) and runs every row. A nonzero exit, a
failed ctest row, a row-count mismatch, or a missing result line makes the run
FAIL.

The ARM64 tables omit the three x64-only KR232 rendering rows
(`krdbg_kr232_breakpoint_golden`, `krdbg_kr232_variables_golden`,
`krdbg_kr232_source_eol`); do not expect or manually add those rows. Those same
three rows are the pre-existing baseline failures on Windows; their omission
from the ARM64 tables must not be used to excuse any ARM64 failure.

### Routine ARM64 sanitize smoke set

Routine (non-`-Full`) bitwhiz `linux-sanitize` runs a representative smoke set
instead of all 1835 sanitize rows. It excludes the x64-measured `extended`
label and the ARM64-measured `arm64-extended` label: at 2026-12-29 that is
104 + 186 = 290 rows, the same union as the initial 30 + 260 snapshot. The two
memberships are reviewable plain-text lists, `scripts/x64-extended-tests.txt`
and `scripts/arm64-extended-tests.txt` (one ordinal-sorted test name per line,
LF, trailing newline, no comments). The shared rule and the named kept
representatives live in `scripts/extended-tests-policy.json`.

`extended` is applied on every host by per-directory loops reading
`scripts/x64-extended-tests.txt`: `krc/tests/CMakeLists.txt` (`krc_`, `krld_`),
`debugger/CMakeLists.txt` (`krdbg_`) and `vm/kr232/CMakeLists.txt` (`kr232_`).
On ARM64, `krc/tests/CMakeLists.txt` and `vm/kr216/tests/CMakeLists.txt` also
append `arm64-extended` to the rows of `scripts/arm64-extended-tests.txt`
(`krc_`/`krld_` and `kr216_`). A name with the directory's expected prefix
that has no `TEST` produces a configure WARNING rather than a silent skip.
`arm64-extended` is added only when `CMAKE_SYSTEM_PROCESSOR` is
`aarch64`/`arm64`: CTest `-LE` is a regex search, so an x64 build must not
carry a label that a plain `--exclude-label extended` would also match. No x64
gate passes `--exclude-label`: the x64 suites include every `extended` row, and
`[sanitize-quick]` (1734 rows) is a consistency section rather than a gate
count.

Routine command (from `scripts/gate-arm64.ps1`):

```text
gate-linux.sh --preset linux-sanitize --no-collect --in-place --exclude-label "extended|arm64-extended"
```

which runs `ctest --preset linux-sanitize -LE "extended|arm64-extended"` and
`assert-rows.sh linux-sanitize --exclude-label "extended|arm64-extended"`;
the non-empty filter selects the `[sanitize-quick-arm64]` section.

**Measured before (routine evidence at `0545a83`).** The first routine run
reported bitwhiz `linux-sanitize` PASS 1805/1805 in 6177 s (ctest real
5206.46 s; the other 970 s was that run's cold persistent-worktree build).
Per-test durations in `build/gate-arm64/0545a83/bitwhiz.log` (sum 41,618.4 s
at jobs=8; snapshot cost data kept at
`build/gate-arm64/0545a83/CTestCostData-0545a83.txt` from
`~/repos/kr-arm64-routine/build/linux-sanitize/Testing/Temporary/CTestCostData.txt`)
showed that 277 of the 1805 quick rows were >=60 s on ARM64 and accounted
for 34,410.2 s (83% of the duration sum): 215 `krc_*` fixture rows (typically
~200 s for kr232 and ~70–130 s for kr216) and 62 `kr216_*` guest/runtime rows
(~67–91 s). The initial x64-measured `extended` list (30 rows) did not cover
any of them.

**Rule used for both lists.** Label a row on a platform when that platform's
sanitize cost data shows >=60 s elapsed, except the 17 named representative
slow rows below, which are never labelled and stay in the routine run. The x64
list is every x64-sanitize row >=60 s other than the 17 kept; the ARM64 list is
every row left after the x64 `extended` rows are removed that is >=60 s on
ARM64, again other than the 17 kept. A row slow on both platforms is in
`extended` only, so the lists are disjoint.

**Provenance of the current lists (2026-12-29).** x64: the `linux-sanitize`
cost data of the 1746bd8 full six-row gate (`build/gate-x64/20261229T080936Z/`;
copied from `~/mirrors/kr/build/linux-sanitize/Testing/Temporary/CTestCostData.txt`
to `build/extended-tests-maintenance/x64-sanitize-1746bd8.CTestCostData.txt`,
sha256 `e4c9022e01053d0f484e4a56d7cc1922c6eeb4a78504e6cd349bfec4f6895bbc`):
1838 rows, 114 >=60 s, 10 of them kept -> **104 `extended`** (98 `krc_*`, 5
`krdbg_*`, 1 `kr232_*`). ARM64: `build/gate-arm64/0545a83/CTestCostData-0545a83.txt`
(sha256 `e83981b28e8f2bfbd956059aa93bc73a82ec2222d9e8819aab3934fc058aa307`):
1805 rows after the initial 30-row `extended` exclusion, 277 >=60 s, 203 left
after the 104-row x64 `extended` exclusion, 17 kept -> **186
`arm64-extended`** (130 `krc_*`, 56 `kr216_*`). The initial 260-row list had
204 `krc_*` and 56 `kr216_*` (sum 31,397.8 s); the 17 kept rows sum 3012.4 s.
The recompute moved 74 rows from `arm64-extended` to `extended`; the union
stayed 290, so `[sanitize-quick-arm64]` stayed 1545 and `[sanitize-quick]`
became 1734 (1808 minus the 74 new `extended` rows; `krc_` 1504 -> 1430).

The lists and both quick sections are maintained from the cost data by
`scripts/update-extended-tests.ps1` (see [`scripts/README.md`](../scripts/README.md)):
`-Check` recomputes everything and exits 1 on any added/removed name or changed
quick count; `-Update` rewrites only the two lists and the two quick sections,
never the full sections. The 2026-12-29 run logs, including the before/after
`-Check`, are under `build/extended-tests-maintenance/`.

Kept slow representatives (17 rows; durations are from the `0545a83` bitwhiz
log). The same names are the `keptSlowRepresentatives` in
`scripts/extended-tests-policy.json`:

| area | rows (elapsed s) |
|---|---|
| compiler unit | `krc_tests` (97.6) |
| kr232 exceptions | `krc_run_catch_forms_kr232` (241.6), `krc_run_no_exceptions_kr232` (219.2) |
| kr232 link / cleanup | `krc_link_exceptions_kr232` (353.6), `krc_link_goto_cleanup_kr232` (224.3), `krc_link_without_eh_kr232` (201.6) |
| kr232 GC | `krc_run_kr232_gc_full` (201.5), `krc_run_kr232_nogc_debug_trim` (345.0) |
| kr232 bitfield / casts | `krc_run_kr232_conditional_bitfield_semantics` (222.4), `krc_run_kr232_narrow_cast_semantics` (219.4), `krc_run_kr232_bitfield_compound_semantics` (210.2) |
| kr216 guest runtime | `kr216_guest_hello` (66.6), `kr216_guest_runtime` (79.0), `kr216_guest_cpp_exceptions` (83.0), `kr216_guest_display` (84.3), `kr216_guest_printf` (79.1), `kr216_guest_abi` (83.8) |

**Measured after (focused dry-run at `0545a83`).** With only these task-39
files applied to the persistent bitwhiz `~/repos/kr-arm64-routine` worktree
(configure PASS, no warnings), `ctest --preset linux-sanitize -LE
"extended|arm64-extended"` ran **1545/1545 passed**, ctest real **1238.14 s**
(vs 5206.46 s; −76.2%). `assert-rows.sh` matched `[sanitize-quick-arm64]`:
krc_ 1300, krld_ 2, krcm_ 11, kr216_ 49, kr232_ 53, kr32_ 87, krdbg_ 39,
other 4, total 1545. That dry-run used the initial 260-name `arm64-extended`
list plus the old 30-name `extended` list; the unified lists have the same
290-row union (186 + 104), so the same filter and smoke set remain. The
incremental 122-step build measured in the same dry-run took 458 s, giving a
projected routine row of ~1700 s (vs 6177 s; −72.5%), below Bitsplit's ~3057 s
debug-row total. Even adding the old ~970 s cold build would put it near
2200 s. The full `-Full` rows are unchanged: `ctest -N` reports 1835 total
rows; `-Full` passes no label filter and asserts `[sanitize-arm64]` (1835
rows). Dry-run logs, cost data and final count verification are kept under
`build/gate-arm64/task39-0545a83-dryrun/`.

**Unified-list ARM64 configure recheck (2026-12-29).** The recomputed 104/186
lists were applied to bitwhiz `~/repos/kr-arm64-routine` at `0545a83` and
configured (`cmake --preset linux-sanitize`, configure only): rc 0, no
warnings; `ctest --preset linux-sanitize -N` reports 1835 total rows with
labels `extended` 104 and `arm64-extended` 186; `-N -LE arm64-extended` gives
1649 and `-N -LE "extended|arm64-extended"` gives 1545; `assert-rows.sh
linux-sanitize --exclude-label "extended|arm64-extended"` matched
`[sanitize-quick-arm64]` 1545/1545. Independent verification evidence:
`build/gate-arm64/task39-0545a83-dryrun/arm64-unified-label-verify.txt`.

### Evidence and recording

Local evidence stays outside git under `build/gate-arm64/<short-sha>/`; do not
commit the logs. On success (or a reported failure), add a concise entry to the
`## Gate verification` area of [krc/implementation.md](../krc/implementation.md):

- date and tested full SHA
- hosts and presets that ran
- pass/fail and the row-count assertion for each preset
- the evidence directory
- any failed row and the fact that it was not accepted

Example summary line:

```text
bitwhiz linux-sanitize PASS (1835 rows); bitsplit linux-gcc-debug/clang/release PASS (1837 rows each)
```

## 3. Manual procedure (if the script is not used)

The same steps can be run by hand from the repo root. Use a fresh detached
worktree per tested tip and do not build in `~/repos/kr` itself.

### Prepare a worktree on each host

Run on both hosts of the selected pair (Carnation: `bitwhiz` and `bitsplit`;
Surprise: `bitsmack` and `bitscratch`) after pushing the commit and reaching
that site's network:

```bash
SHA=<40-character commit>
git -C "$HOME/repos/kr" fetch origin
git -C "$HOME/repos/kr" worktree prune
WORK="$HOME/repos/kr-arm64-gate-${SHA:0:7}-$(date -u +%Y%m%dT%H%M%SZ)"
git -C "$HOME/repos/kr" worktree add --detach "$WORK" "$SHA"
cd "$WORK"
```

If `git fetch origin` cannot fetch that SHA, fetch the branch that contains it
or transfer a git bundle first; do not build a different revision.

### Run the rows

On the site's sanitizer host (Carnation **bitwhiz**, Surprise **bitsmack**) in
the normal split:

```bash
bash scripts/gate-linux.sh --preset linux-sanitize --no-collect --in-place
```

On the site's other host (Carnation **bitsplit**, Surprise **bitscratch**) in
the normal split, sequentially:

```bash
for p in linux-gcc-debug linux-clang-debug linux-gcc-release; do
    bash scripts/gate-linux.sh --preset "$p" --no-collect --in-place || break
done
```

Single-host fallback: run the three-preset loop above on any one Pi (from the
Carnation or Surprise pair, if that network is reachable), then run the
sanitize command on that same host. Do not run presets concurrently on one host.
Two hosts at one site may run concurrently.

`--no-collect` is deliberate: this is a disposable worktree and must not fill
its own `bin/` collection. `--in-place` is harmless for a home-directory
worktree; it is not a `/mnt/c` mount. The script still runs the doctor and the
row-count assertion. If you need the individual commands instead, the Linux
gate is the canonical sequence:

```bash
cmake --preset <preset>
cmake --build --preset <preset> --parallel "$(nproc)"
ctest --preset <preset> --output-on-failure
sh scripts/assert-rows.sh <preset>
```

Use `bash scripts/gate-linux.sh` as the primary method; it is what the runner
and CI-equivalent gate evidence use.

### Clean up

Copy the terminal log and any failure list to your local evidence directory,
then on each host:

```bash
git -C "$HOME/repos/kr" worktree remove --force "$WORK"
git -C "$HOME/repos/kr" worktree prune
```

If a worktree contains ignored build output, `--force` is required. If the
worktree was left behind by an interrupted run, find it with:

```bash
git -C "$HOME/repos/kr" worktree list
```

Remove old `~/repos/kr-arm64-*` / `~/repos/kr-final-gate-*` worktrees only with
`git worktree remove --force`, or with `rm -rf` followed by
`git worktree prune`; never remove `~/repos/kr` itself.

## 4. Current limits and important non-facts

- There is no `scripts/check-arm64.ps1`, `scripts/gate-linux-arm64.sh`, or
  other per-component ARM64 gate in this tree.
- There is no `linux-arm64` / `linux-arm64-release` CMake preset. The four
  native Linux presets above are the ARM64 gate.
- `scripts/gate-x64.ps1` and `scripts/gate-x64.sh` cover x64 only; they do not
  contact the ARM64 hosts.
- The root `README.md`/`AGENTS.md`, this document, and the current host notes in
  `krc/AGENTS.local.md` supersede older imported ARM64 instructions. Historical
  evidence logs (`krc/docs/arm64-test-log.md`, `vm/kr32/docs/arm64-test-log.md`)
  and old implementation-log entries are retained as history, not as commands
  to run.
- The four Pis are build machines, not GitHub runners; no hosted CI will
  automatically run or report ARM64.
- Carnation (`bitwhiz`/`bitsplit`) and Surprise (`bitsmack`/`bitscratch`) are on
  separate networks. The Surprise fallback is not reachable merely because the
  aliases exist; use it only from the Surprise network or a working route, and
  select it with `-Site surprise`.
- Do not leave old full-run worktrees or build directories on the Pis. `-Full`
  deletes its own worktree; cleanup of interrupted full runs is manual. The
  routine `~/repos/kr-arm64-routine` worktree and its ignored build trees are
  intentionally persistent.
