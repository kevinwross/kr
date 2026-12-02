# P0 checklist — baselines, licence, parity corpus

**Status:** approved 2026-12-01; execution started. §0.1 is confirmed and the first family
gate has completed (summary in `p0/`). P0 produces measurements and
decisions only — no source change, no new build system, no edits to the five existing
repositories.

**Exit:** `baseline.md`, `licensing.md`, `parity-corpus.tsv` and `doctor-baseline.md` are
complete and reviewed; every `?` in the baseline table is filled with a measured number.
P1 starts only after that.

**Rules for the whole phase**

- **Sources frozen, build output allowed (owner decision, 2026-12-01).** No tracked file in
  `krcompiler`, `kr32`, `kr216`, `kr232` or `krdbg` is edited, added, deleted, committed,
  stashed or branch-switched. Their gates may regenerate ignored build output
  (`<repo>/build/`), the family prefix and logs outside the repositories, and the compiler
  gate's `vm/` copies — that is the scripts' normal behaviour and is what makes the
  measurements possible.
- Run gates from a normal shell with the Visual Studio environment loaded, not from a
  restricted agent sandbox (the gates need `git`, `cl`, `cmake` and WSL).
- Linux measurements run from the ext4 mirror, never from `/mnt/c` (D9).
- Every number recorded with its command, date, machine and commit; a number without those
  is not a baseline.

**Artifacts (P0 working papers at the repo root; P1 files them)**

| File | Content | Final home after P1 |
|---|---|---|
| `baseline.md` | the filled measurement table (§0.3), row-count reconciliation, per-suite wall time | `docs/history/` |
| `licensing.md` | the two MIT texts diffed, the merged text, the third-party inventory, the kr232/kr216 coverage statement | `docs/` |
| `parity-corpus.tsv` | one row per corpus item: repo, path, sha256, size, class | `scripts/parity/` |
| `doctor-baseline.md` | tool versions and their source, per host | `docs/` |

---

## 0.1 Freeze the repositories

- [x] For each of the five repos, record `git rev-parse HEAD`, the branch, and whether the
      worktree is clean. *(Confirmed above; P0 re-runs it as its first action.)*
- [x] Record the tags or branch heads that the plan cites: `krcompiler 33d0f35`,
      `kr32 5eb41a1`, `kr232 77c2850`, `kr216 b197400`, `krdbg c1b64d1`, plus
      `kr16 0cbe46a` as out-of-scope provenance.
- [x] Confirm no repository has uncommitted work that matters; list anything dirty rather
      than cleaning it. *(None dirty on 2026-12-01.)*
- [x] Record the five paths and the family root: family root `C:\Users\kevin\repos`, repos
      `krcompiler`, `kr32`, `kr216`, `kr232`, `krdbg` (and `kr16`, not imported).

```powershell
$family = 'C:\Users\kevin\repos'
foreach ($repo in 'krcompiler','kr32','kr216','kr232','krdbg') {
  Push-Location "$family\$repo"
  "=== $repo"
  git rev-parse --abbrev-ref HEAD
  git rev-parse HEAD
  git status --porcelain
  git log -1 --format='%h %ad %s' --date=short
  Pop-Location
}
```

```bash
for repo in krcompiler kr32 kr216 kr232 krdbg; do
  printf '=== %s\n' "$repo"
  git -C "/mnt/c/Users/kevin/repos/$repo" rev-parse --abbrev-ref HEAD
  git -C "/mnt/c/Users/kevin/repos/$repo" rev-parse HEAD
  git -C "/mnt/c/Users/kevin/repos/$repo" status --porcelain
done
```

## 0.2 Measure the gates

Run each repository's own gate, timed, and record rows, platform and pass/fail. Do not
"fix" a failure — a red baseline is a finding, recorded as such.

| Repo | Command | Preset | Expected rows (claim) |
|---|---|---|---|
| krcompiler | `pwsh -File scripts/gate-windows.ps1` | `windows-msvc-debug` | 1256 (Debug), 1256 (Release) |
| kr32 | `pwsh -File scripts/run-gate.ps1` | its documented preset | 49 |
| kr216 | `pwsh -File scripts/gate-windows.ps1` | `windows-msvc-debug` | 85 asserted; 84 present — UNCERTAIN |
| kr232 | `pwsh -File scripts/gate-windows.ps1` | `windows-msvc` (Ninja) | 42 with kernel |
| krdbg | `pwsh -File scripts/gate-windows.ps1` | `windows-msvc` | 5 bare; ~20-26 with adapters |
| family | `pwsh -File ..\kr232\scripts\check-family.ps1` | — | 18 rows |

- [x] Windows Debug rows for all five, with wall time, at the cadence's parallelism: builds `-j 30`, suites at the presets' `jobs: 8`.
- [x] Windows Release rows **once**, as the milestone row (`check-family.ps1` wave 3/4 does this; record per repo). Release is not a per-batch row.
- [x] Linux x64 rows from the mirror: `scripts/gate-linux.sh` per repo, or the family
      Linux wave from `check-family.ps1`. **Run the Windows and WSL suites concurrently** as
      the owner cadence requires (`migration.md` §7.1a), with a separate VM-binary copy per
      suite, and record any flake instead of retrying it silently (R18).
- [x] Confirm the Linux rows really ran from the mirror: the gate log must contain
      "building from the mirror at `$HOME/mirrors/<repo>`", and no `build/` tree may be
      created or updated under `/mnt/c`. `/mnt/c` is the rsync source only.
- [x] Linux ARM64 rows: **suspended**. `krcompiler/AGENTS.local.md` records the BitWhiz
      ARM64 step as suspended on 2026-12-01 and runnable only with `-IncludeArm64`; record
      the suspension as the baseline row, and do not report an unrun row as a pass.

**Freeze precondition confirmed 2026-12-01** by the family supervisor, and the HEADs were
re-verified locally (initially by reading `.git/HEAD`, because a restricted sandbox blocked
`git`'s pipes; under full access `git status` works directly):

| Repository | HEAD | Remote | Uncommitted |
|---|---|---|---|
| `krcompiler` | `33d0f35` | same | none |
| `kr32` | `5eb41a1` | same | none |
| `kr216` | `b197400` | same | none |
| `kr232` | `77c2850` | same | none |
| `krdbg` | `c1b64d1` | same | none |
| `kr16` (out of scope, not imported) | `0cbe46a` | same | none |

All six are clean, in sync with their remotes, and have no pending merge, rebase or
background job. P0 still re-runs the checks in §0.1 as its first action, so the checkpoint
is recorded rather than trusted.
- [x] The row count for each suite, measured with `ctest -N` on the tree the gate built, not
      read from prose.
- [x] Wall time per suite (the plan's per-phase estimates depend on it).

```powershell
# row counts, multi-config trees need -C
ctest --test-dir build\windows-msvc-debug -C Debug -N
# single-config (Ninja) trees do not
ctest --test-dir build\windows-msvc -N
```

```bash
# Linux, from the mirror
cd ~/mirrors/krcompiler && ctest --test-dir build/linux-gcc-debug -N
```

## 0.3 Reconcile the row counts

The prose already disagrees with the gates; P0 settles it. For each suite record:
**registered rows**, **asserted rows**, **skipped/conditional rows**, and the reason for any
difference.

- [x] kr216: 85 asserted by `check-family.ps1`, 84 in one generated tree, 27 host-only, and
      63/68/85 quoted in its tracker. Establish the truth for the gate preset and the
      full-option preset.
- [x] kr32: 49 in the full configure, 41/42 quoted for the OS-image variant. Establish which
      preset the family gate uses and what it registers.
- [x] krdbg: 5 bare, 26 distinct with all four adapters. Record the bare count, the
      all-adapters count, and which rows are gated on a built VM.
- [x] krcompiler: 1256 with the five prebuilt VM binaries, 877 without. Record which
      `KRC_*_VM` values produced 1256, and count the rows whose names contain `kr16` — that
      subset disappears in P1 when the target is deleted, and the plan needs the number.
- [x] Record the per-suite `Expected` values in `check-family.ps1` next to the measured
      rows, so the merged gate's table starts from facts.

```powershell
# kr16 subset forecast (rows named after the target), and the VM-gated subset
ctest --test-dir C:\Users\kevin\repos\krcompiler\build\windows-msvc-debug -C Debug -N |
  Select-String 'kr16' | Measure-Object
```

## 0.4 Licence reconciliation

- [x] Copy the two MIT texts aside and diff them (`kr32`/`krdbg` variant versus
      `kr16`/`krcompiler` variant); identify the copyright and holder lines that differ.
- [x] Confirm `kr232` and `kr216` have no `LICENSE` file, and record that the owner decision
      (Q12) covers them explicitly.
- [x] Inventory third-party material: doctest (versions and copies), stb_truetype
      (versions), SDL2 (presenter/krdbg) and SDL3 (kr16 only, not imported), Inter and
      JetBrains Mono fonts and their OFL texts, the vendored `krc-debug` in krdbg.
- [x] Verify the font licence obligation can be met by one asset tree owned by
      `krcm::presenter` and installed with it.
- [x] Draft the merged `LICENSE` text and a single `THIRD_PARTY_NOTICES.md` outline in
      `licensing.md`; do not commit either (P1 does).
- [x] Record the `krc-debug` decision: it becomes first-party `krc::debug`, so its
      third-party notice is removed, not duplicated.

```powershell
Get-FileHash C:\Users\kevin\repos\kr32\LICENSE, C:\Users\kevin\repos\kr16\LICENSE,
             C:\Users\kevin\repos\krcompiler\LICENSE, C:\Users\kevin\repos\krdbg\LICENSE
Compare-Object (Get-Content C:\Users\kevin\repos\kr32\LICENSE) `
               (Get-Content C:\Users\kevin\repos\krcompiler\LICENSE)
```

## 0.5 Parity corpus inventory

The goal is one manifest of everything the later phases will compare, with a hash and a
class, so "parity" means something specific before any code moves.

- [x] Enumerate the corpus in each repository, excluding `build/`, `.git/`, `dist/`, `vm/`
      and `third_party/`.
- [x] Classify each item: `guest-source`, `guest-image`, `guest-fixture`, `golden-text`,
      `golden-binary`, `golden-hash`, `runtime`, `sysroot`.
- [x] Hash every item (`sha256`) and record size; this is the comparison base.
- [x] Record where each **frozen** item is produced or consumed (the non-frozen items are consumed by their own suites, so their producer is implied).
- [x] Mark which items are **byte-frozen** (compared byte-for-byte) and which are
      **normalised text** (paths and timings stripped). Frozen at minimum: the
      `.lst` goldens, `presenter/golden.ppm`, `tests/fixtures/vmcli/surface1.json` (until
      surface 2 regenerates it), kr232's fixture hashes and kernel image, kr216's
      `hello-golden.ppm`, and krdbg's 23 `.hash` files.
- [x] Note the items that must **not** be compared yet: anything whose bytes embed a
      checkout path (kr32's OS images, guest images built without `--source-root`).

Manifest format (`parity-corpus.tsv`, tab-separated):

```
repo    path    sha256    bytes    class    producer    frozen?
```

Known anchors to confirm while enumerating (counts from the planning survey):

| Anchor | Expected |
|---|---|
| `krc/tests/fixtures` | ~697 files, the largest corpus in the family |
| `krc/tests/fixtures/vmcli/surface1.json` | 46,076 B, the schema golden (replaced by surface 2 later) |
| `krc/tests/fixtures/listing/*.lst` | four files, one per target; byte-frozen |
| `krc/tests/fixtures/presenter/golden.ppm` | pixel golden; byte-frozen |
| `kr232/tests/fixtures/*.{s,sym,hash,sha256}` | fixture sources and their checked hashes; kernel image hash row |
| `kr216/tests/fixtures/presenter/hello-golden.ppm` | 921,615 B, byte-compared |
| `krdbg/goldens/*.hash` | 23 files, some per-platform |
| `kr32/tests/fixtures`, `kr32os/**` | guest sources and trap fixtures; no committed image |

The generator below emits the first four columns; `class`, `producer` and `frozen?` are
filled by review, because only a reader knows whether a file is source, image or golden.

```powershell
$family = 'C:\Users\kevin\repos'
$exclude = '\\(build|\.git|dist|vm|third_party)\\'
foreach ($repo in 'krcompiler','kr32','kr216','kr232','krdbg') {
  Get-ChildItem "$family\$repo" -Recurse -File |
    Where-Object { $_.FullName -notmatch $exclude } |
    ForEach-Object {
      "{0}`t{1}`t{2}`t{3}" -f $repo,
        $_.FullName.Substring("$family\$repo".Length + 1),
        (Get-FileHash $_.FullName -Algorithm SHA256).Hash,
        $_.Length
    }
}
```

## 0.6 Doctor and toolchain baseline

- [x] Record `cmake`, `ctest` and `ninja` paths and versions (the gates use the Visual Studio
      bundled CMake, which is not on `PATH`).
- [x] Record the Visual Studio version and the MSVC toolset.
- [x] Record the WSL distribution, its kernel, and the ext4 mirror root.
- [x] Record Node.js version (the two `check-vmcli-schema.mjs` scripts and `check-isa.mjs`).
- [x] Record SDL2 version and how it is found (`find_package` versus `pkg-config`).
- [x] Record RAM, cores and free disk on each host — the gates are parallel and the
      migration will run several at once.
- [x] Run each repository's `doctor` and record which tools it reports and which it misses
      (`kr216`'s doctor path is known missing).

**Toolchain and doctor probe (2026-12-01, danger-full-access):**

| Tool | Path | Version |
|---|---|---|
| cmake / ctest | `...\Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\` | 4.3.1-msvc1 |
| ninja | `...\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe` | 1.13.2 |
| cl | `...\VC\Tools\MSVC\14.52.37025\bin\Hostx64\x64\cl.exe` | 19.52.37029 (toolset 14.52.37025) |
| git | `C:\Program Files\Git\cmd\git.exe` | 2.56.1.windows.1 |
| node | `C:\Program Files\nodejs\node.exe` | v26.13.1 |
| Visual Studio | `...\18\Community` | 18.12.1 (Developer PowerShell banner) |
| Windows SDK | `C:\Program Files (x86)\Windows Kits\10\Include` | present |
| WSL | Ubuntu 26.04.1 LTS, kernel 6.18.58.1-microsoft-standard-WSL2 | cmake 4.2.3, ninja 1.13.2, SDL2 2.32.10, ext4 `/home` with 943 GB free |

None of the Windows tools is on `PATH`; `Launch-VsDevShell.ps1 -Arch x64 -HostArch x64
-SkipAutomaticLocation` initializes cmake/ctest/ninja/cl and `INCLUDE`/`LIB`, and
`cmd /c "call ...\Common7\Tools\VsDevCmd.bat -arch=x64 -host_arch=x64 && ..."` is the
equivalent for cmd. Every agent command must initialize the environment itself, because each
tool call is a fresh process.

Verified under full access: `vswhere` resolves the installation; `Launch-VsDevShell` starts
"Visual Studio 2026 Developer PowerShell v18.12.1"; a probe project configured with CMake in
0.8 s, built with Ninja/MSVC and ran (exit 0). Under the earlier **restricted** sandbox the
same commands failed or hung — `vswhere` on named pipes, CMake in `try_compile` — which is
why the phase rules say gates run from an unrestricted shell.

Doctor results under full access:

- `scripts/doctor.ps1 -Repo krcompiler`: **exit 0**, cmake 4.3.1, git 2.56.1, node v26.13.1,
  cl path. Its `cl` row prints `unknown version` because `cl --version` is not a valid
  invocation — a doctor quirk, not a machine fault.
- `.agents/doctor.msvc.ps1`: **exit 0**, reports msvc 14.52.37025, the cl path, the studio
  path, the SDK and the cmake version.

Windows cmake is 4.3.1 and WSL cmake is 4.2.3; both satisfy the 3.28 minimum, and the
difference is recorded rather than harmonised.

## 0.7 Record and sign off

- [x] `baseline.md` filled: one block per suite with commit, preset, platform, rows,
      wall time, pass/fail and notes; the reconciliation section complete.
- [x] `licensing.md` reviewed: merged text, notices outline, coverage statement.
- [x] `parity-corpus.tsv` generated and spot-checked against the known frozen items.
- [x] `doctor-baseline.md` complete for both hosts.
- [x] The plan's §7.2 baseline table replaced with the measured numbers, and the P1/P2 exit
      row counts updated from measurements (including the kr16 subset that leaves in P1).
- [x] A one-page summary in the chat: what was measured, what disagreed with the prose, what
      is still uncertain.

## 0.8 Definition of done

- Every number in the summary came from a command run in this phase, with its date and
  commit.
- No file was modified in any of the five repositories.
- The four artifacts exist and are internally consistent (no row count that contradicts
  another table).
- The owner has reviewed the checklist's output and the measured values that feed P1's exit
  criteria.

## Appendix A — measurement table template

| Suite | Commit | Preset | Platform | Rows registered | Rows asserted | Skipped/conditional | Wall time | Result | Notes |
|---|---|---|---|---|---|---|---|---|---|
| krcompiler | | `windows-msvc-debug` | Win x64 | | 1256 | | | | |
| krcompiler | | `linux-gcc-debug` | WSL | | | | | | |
| kr32 | | | Win x64 | | 49 | | | | |
| kr32 | | | WSL | | | | | | |
| kr216 | | `windows-msvc-debug` | Win x64 | | 85 | | | | |
| kr232 | | `windows-msvc` | Win x64 | | 42 | | | | |
| krdbg (bare) | | `windows-msvc` | Win x64 | | 5 | | | | |
| krdbg (adapters) | | `windows-msvc` | Win x64 | | 26? | | | | |
| family | | — | Win x64 | | 18 | | | | |

## Appendix B — what P0 must not do

- Do not delete the kr16 target, or edit any `CMakeLists.txt`. That is P1.
- Do not rename or move a source file.
- Do not add a CI job, a build script, or a dependency.
- Do not "fix" a red gate; record it.
- Do not decide a capability question that belongs in `gaps.md`.
