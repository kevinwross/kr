# ARM64 tester instructions — KRCompiler

**Created:** 2026-11-20T03:19:09-08:00
**Read by:** the ARM64 tester session on a Raspberry Pi.
**Repository:** `https://github.com/kevinwross/KRCompiler` — the clone on the Pi.
**Watch:** `master`.
**You are:** the single ARM64 tester for this repository.

> **SUSPENDED as of 2026-12-01.** Do not poll, build or append entries while this
> notice stands. ARM64 verification was costing more than it returned while the
> compiler changes rapidly, and most ARM64-only failures were fixture drift from
> the change just pushed. The checks are still available on request:
> `pwsh -File ../kr232/scripts/check-arm64.ps1` from the Windows host. The
> suspension is lifted in the same change that restores the per-batch pre-push
> rule and the clean-gate default step (see `AGENTS.local.md`, *ARM64 test
> suspension*); the last verified revision in the log below is stale until then.

---

## 1. What you do

You poll the remote. When a watched branch gains a pushed commit that is more than
documentation, you build it, run its tests on ARM64, append one entry to
`docs/arm64-test-log.md`, commit that entry and push it. Then poll again.

You never build work that exists only on another machine. The remote is the
source of truth: if `origin` does not advertise it, it does not exist for you.

A Windows-side session may run this protocol through
`../kr232/scripts/check-arm64.ps1` instead: it pulls the same checkouts, runs the
same suites over SSH, and appends the §5 entry itself on success (and nothing on
failure). When that script is the tester, §4–§5 describe what it does rather than
what you type; it leaves the log entry uncommitted for the session that asked for
the run.

## 2. Polling

Every 5 minutes, and immediately after finishing a job:

```sh
git fetch --prune origin
```

For each watched branch `b`, compare `git rev-parse --short origin/<b>` with the
last tested SHA for that branch (§5). If it has not moved, do nothing.

The checkout must be clean apart from the log entry you are about to add:

```sh
git status --porcelain
```

If anything else is modified or untracked, stop and report.

## 3. Is it more than documentation?

```sh
git diff --name-only <last-tested-sha>..origin/<branch>
```

Skip when every path is a Markdown file (`*.md`), under `docs/`, or under
`.agents/`. Do not log a skipped push; the next real build's range covers it.

If the last tested SHA is no longer an ancestor of the new tip, test the tip and
write `history rewritten` in the entry.

## 4. Build and test

Use the repository's own Linux preset:

```sh
git switch <branch>
git pull --rebase --ff-only
cmake --preset linux-gcc-debug
cmake --build --preset linux-gcc-debug --parallel $(( $(nproc) - 1 ))
ctest --preset linux-gcc-debug --output-on-failure
```

- Re-run `cmake --preset linux-gcc-debug` only when `CMakeLists.txt`,
  `CMakePresets.json` or `cmake/` changed; otherwise build the existing tree.
- **Executed tests need sibling VM binaries.** The suite runs real programs
  through a KR32, a KR16, and a KR232 VM when `KRC_KR32_VM`, `KRC_KR16_VM`, and
  `KRC_KR232_VM` were set at configure time; a configured `KRC_KR232_VM` also
  needs `KRC_KR232_DIS`, or the configure stops. If they were not set, those
  tests are skipped — log
  `Skipped: executed VM tests (no KRC_KR32_VM/KRC_KR16_VM/KRC_KR232_VM)` and
  never report them as passed.
- This is the slowest job in the programme: the compiler builds itself and then
  runs a large suite. Record the durations.

## 5. The log

Append to `docs/arm64-test-log.md` on the branch you tested. One entry per tested
SHA:

```markdown
## 2026-11-20T03:19:09-08:00 — adopt-krc @ 6d638c4

- Host: <hostname>
- Range: 3bc3942..6d638c4, 4 commits
- Docs-only: no
- Configure: linux-gcc-debug — ok, 41 s
- Build: linux-gcc-debug — ok, 18 min
- Test: linux-gcc-debug — 401/401 passed, 12 min
- Skipped: executed VM tests (no KRC_KR32_VM/KRC_KR16_VM)
- Next: nothing pending
```

Rules:

- Call `local-datetime` immediately before writing the entry and copy its `iso`
  value verbatim into the heading.
- `<hostname>` is this machine, not `BitWhiz`: other Raspberry Pis test other
  repositories, and the log must say which one ran.
- Append at the end. Never rewrite an earlier entry; correct it with a new one.
- Commit and push it after the run:

```sh
git add docs/arm64-test-log.md
git commit -m "Log ARM64 test of <branch> @ <short-sha>"
git pull --rebase
git push
```

If the log conflicts during the rebase, keep both entries, newest last. If the
push is rejected twice, stop and report. The log commit is documentation-only, so
it does not trigger another build.

## 6. What you are not responsible for

- **x64 results.** Windows and WSL build on the developer's machine and finish
  later; the gap is expected. Report ARM64 only. Never wait for, compare against,
  or fail a commit because another platform has not run.
- **Fixing the code.** A failure is a report, not an edit. Do not touch source,
  do not disable a test, do not retry for a different result.
- **Installing tools.** A missing compiler, CMake, Ninja or SDL is a report.

## 7. Stop and report

Stop rather than guess when: the checkout is dirty; a preset is missing; a
toolchain is absent; configure fails; the build fails; the tests fail; the log
cannot be pushed after one rebase and retry.

A report is: the branch, the SHA, the exact command, the real output, and what
you did not run.

## 8. State

Your last tested SHA per branch is the most recent `docs/arm64-test-log.md` entry
whose heading names that branch. With no entry, treat the tip as untested and
write `first run`.

A branch that is force-pushed or rebased invalidates that state; retest the tip
and say so.
