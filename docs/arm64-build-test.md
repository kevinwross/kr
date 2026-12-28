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
that checkout's branch and working tree alone. The gate creates a fresh
detached worktree at the tested SHA and removes it after the run.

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

The previous cleaned-up directories `~/repos/kr-arm64-*` and
`~/repos/kr-final-gate-*` are not part of the normal procedure. Do not create
long-lived copies of the repository for ARM64 runs.

## 2. Recommended: automated two-host gate

From the repository root on the Windows dev host:

```powershell
# Current Carnation pair (default).
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main

# Surprise fallback pair; reach that network first.
pwsh -File scripts/gate-arm64.ps1 -Site surprise -Revision origin/main
```

The script:

1. Fetches `origin` and resolves `-Revision` to a full 40-character commit SHA.
2. Generates a temporary worktree name
   `~/repos/kr-arm64-gate-<short-sha>-<UTC-stamp>-<pid>` on the Pis.
3. On the site's sanitizer host (**bitwhiz** at Carnation, **bitsmack** at
   Surprise), creates the detached worktree and runs
   `scripts/gate-linux.sh --preset linux-sanitize --no-collect --in-place`.
4. On the site's other host (**bitsplit** at Carnation, **bitscratch** at
   Surprise), creates its detached worktree and runs the same command
   for `linux-gcc-debug`, `linux-clang-debug`, and `linux-gcc-release` in
   that order.
5. Writes local logs to
   `build/gate-arm64/<short-sha>/<sanitizer-host>.log` and
   `<other-host>.log`, plus `summary.txt` in the same directory.
6. Removes both remote worktrees (and their build trees) on exit, including
   on failure, then reports PASS/FAIL.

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
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitsplit
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitwhiz
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitscratch -Site surprise
pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitsmack -Site surprise

# Keep a failed worktree for remote inspection; remove it manually afterwards.
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main -KeepWorktrees

# Put evidence somewhere other than build/gate-arm64/<short-sha>.
pwsh -File scripts/gate-arm64.ps1 -Revision origin/main -EvidenceDir build/gate-arm64/my-run
```

`-SkipFetch` skips the local fetch and resolves `-Revision` from already-known
local objects. The Pis still fetch. Do not use `-KeepWorktrees` for normal runs;
it exists only to debug a failing row. The runner does not delete old worktrees
from interrupted runs automatically; inspect and remove them manually (Section
4).

### What PASS means

Each host prints `ARM64-PRESET-RESULT ... status=PASS` for every expected
preset. Within each preset, `scripts/gate-linux.sh` runs the doctor, configures
from a clean build tree, builds, runs the full CTest preset, and runs
`scripts/assert-rows.sh <preset>`. Row counts come from the `[arm64]` and
`[sanitize-arm64]` sections of `scripts/row-counts.tsv` (currently
1837 and 1835 rows respectively; always read the current file). A nonzero
exit, a failed ctest row, a row-count mismatch, or a missing result line makes
the run FAIL.

The ARM64 tables omit the three x64-only KR232 rendering rows
(`krdbg_kr232_breakpoint_golden`, `krdbg_kr232_variables_golden`,
`krdbg_kr232_source_eol`); do not expect or manually add those rows. Those same
three rows are the pre-existing baseline failures on Windows; their omission
from the ARM64 tables must not be used to excuse any ARM64 failure.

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
- Do not leave old worktrees or build directories on the Pis. The normal
  runner deletes its own worktree; cleanup of interrupted runs is manual.
