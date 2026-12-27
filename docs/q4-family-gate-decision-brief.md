# Q4 decision brief — family gate and CI (T1, with T2/M-37 and H-13)

**Date:** 2026-12-27
**Owner:** `build-review-impl` (BUILD-01, task-248)
**Status:** decided — the lead accepted **Option A** on 2026-12-27: local gates
are the documented procedure; no remote CI or scheduled job is created; no
`check-family.ps1` claim is kept. The options below are retained as the record
of the decision. No CI or scheduled job was created.

## Question

T1 (DGX High) records that the tree has no remote CI and that the documented
per-batch family gate `kr232/scripts/check-family.ps1` does not exist. The lead
must choose whether the merged tree (a) keeps local-only gates and documents
them as the official procedure, (b) recreates a local family gate or scheduled
job, or (c) adds remote CI. T2/M-37 and H-13 are the script-drift findings that
made the documented procedure inaccurate; they are fixed or bounded below.

## Evidence at the review baseline (`95862f4`)

- **No remote CI exists.** The tree has no `.github/workflows`, Azure Pipelines
  or GitLab CI configuration, and the root `README.md`/`AGENTS.md` make no CI
  claim. The imported `krc/README.md` records that the GitHub Actions workflow
  was removed from the compiler repository on 2026-11-23 (`e3bed04`).
- **The merged tree does have local gates.** `scripts/gate-windows.ps1`,
  `scripts/gate-linux.sh`, `scripts/gate-x64.ps1` and `scripts/gate-x64.sh`
  run `scripts/doctor.*`, configure, build, test and assert
  `scripts/row-counts.tsv`. `gate-x64.ps1` runs Windows Debug/Release by
  default and the four Linux x64 rows with `-IncludeLinux`; `gate-x64.sh` is
  the Linux half and the native Linux x64 entry point. Both refuse a dirty
  tree, delete the selected preset build trees first, stop at the first
  failure, and refresh canonical `bin/` collections only after all rows pass.
- **`check-family.ps1` is not in this tree or its history.** It belonged to the
  frozen `kr232` sibling checkout. `gate-clean.ps1` and `install-tools.ps1`
  are likewise absent from the root and were never tracked there; they exist
  only as imported pre-merge copies under `krc/scripts/`.
- **The T2/M-37 paths are the imported pre-merge copies, not the active
  scripts.** The reviewed `scripts/gate-windows.ps1:26`, `gate-linux.sh:20`,
  `gate-clean.ps1`, `install-tools.ps1` and `verify-release.ps1:150-151` match
  `krc/scripts/*` and `krc/docs/kr-build-instructions.md`, which assume the
  six-checkout family layout. The audit is in `krc/scripts/README.md`; root
  documents now mark the imported material as historical.
- **H-13 was fixed in the reviewed `krc/scripts/gate-linux.sh`.** Its main
  option loop now accepts `--in-place`; its doctor is
  `$ROOT/scripts/doctor.sh` and a failing doctor stops the gate. The active
  root `scripts/gate-linux.sh` already accepted `--in-place` at the baseline.
  A six-scenario shell regression test covers both copies and simulates the
  pre-fix parser (`scripts/tests/test-gate-linux-options.sh`).
- **The execution-coverage hole (T3/M-38) is guarded independently of Q4.**
  `krc/cmake/ExecutedRows.cmake` counts the 637 VM-backed rows, reports
  `executed rows: 637/637 registered` on the Windows debug root configure, and
  fails a merged-root or configured-VM configure that drops any of them. A
  standalone component configure warns loudly with the 637 skipped rows.
  Row-count assertions in the gates still catch total-count drift.

## Options

| Option | What it means | Cost / risk |
|---|---|---|
| **A. Local gates are the documented procedure (recommended)** | Keep the root `scripts/` gates as the official, local-only process. State "no remote CI" explicitly and point the docs at `gate-x64.ps1` / `gate-linux.sh` / `gate-windows.ps1`. Do not recreate `check-family.ps1`; `gate-x64.ps1` is the merged-tree family entry point. | No new infrastructure. Enforcement remains a human/agent convention; a run is only as good as the local log. |
| **B. Add a local scheduled job** | Run `gate-x64.ps1 -IncludeLinux` (or Windows-only) on a timer on the dev host and keep timestamped logs. | Needs a machine that stays on and has the full Windows + WSL/SDL2 toolchain; still not independent of the dev host; adds a thing to maintain and keep out of the repo. |
| **C. Add remote CI** | Add a hosted workflow that provisions MSVC, WSL/Linux GCC/Clang, SDL2, the mirrors and release tooling, then runs the gate rows. | Highest cost and risk: new secrets/runners, Linux + Windows toolchain images, long build/test times, and a policy choice outside this review. Not justified by the current source-fix scope. |
| **D. Recreate a single `check-family.ps1` wrapper** | A new root script that delegates to `gate-x64.ps1`. | Mostly naming compatibility; `gate-x64.ps1` already performs the clean-build, row-count and canonical-refresh steps. Only worth doing if a caller depends on the old name. |

## Recommendation

**Option A.** Adopt the root gate scripts as the merged tree's family gate
(`scripts/gate-x64.ps1`; `-IncludeLinux` for the full six-row x64 matrix), state
plainly that there is no remote CI, and keep T1 open as a process risk rather
than a code defect. Do not add CI, a scheduled job, or a compatibility
`check-family.ps1` without a separate owner decision. If the owner wants a
routine check with less human discipline, option B is the smallest next step;
option C needs a CI-policy decision and dedicated infrastructure.

The review documents stay unchanged either way; the lead records the choice
and any follow-up task ID.

## Affected files

- `README.md` — build section now lists `gate-x64.ps1` and states that remote
  CI is not configured and `check-family.ps1` is absent.
- `AGENTS.md` — cadence names the local x64 gate and says there is no remote CI.
- `scripts/README.md`, `krc/scripts/README.md` — script inventory and the
  pre-merge audit of every T2/M-37 script.
- `krc/README.md`, `krc/docs/kr-build-instructions.md`, `krc/AGENTS.md`,
  `krc/AGENTS.local.md`, `docs/README.md` — imported-material banners.
- `krc/scripts/gate-linux.sh` — H-13 `--in-place` and doctor handling.
- `scripts/tests/test-gate-linux-options.sh` — regression test.
- `krc/cmake/ExecutedRows.cmake` and `krc/tests/CMakeLists.txt` — T3/M-38
  executed-row accounting (independent of Q4).

## Decision record

The lead records: option chosen, date, evidence link, affected task IDs
(T1, T2/M-37, H-13, T3/M-38), and whether a follow-up (for example a scheduled
local run or a CI project) is opened. Default if no decision is recorded:
option A — correct the documentation and script references, keep the
executed-row guard, and claim no CI.
