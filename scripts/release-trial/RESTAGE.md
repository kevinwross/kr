# Trial restage runbook (`C:\kr`)

Tooling lives in `scripts/release-trial/`; evidence and rehearsal trees live in
`build/release-trial/` (ignored build output). Status 2026-12-16: **prepared and
rehearsed, not restaged.** `C:\kr` still carries the 2026-12-15 trial (its
`krc.exe` reports `41bf64f`) and the READMEs that mark the six candidates "ready
to promote". The plan is approved; the restage is held until the lead confirms
that the Phase 1/2 fixes are integrated and the Windows gate is green at the
final tip.

## What the restage includes

- Current Release tools (`bin/krc`, `krld`, `kr32`, `kr216`, `kr232`), sysroot,
  `share/krcm/presenter/fonts`, `sdk/{include,lib}` (CMake packages resolve
  `share/` from the `sdk/` layout) and the install-normalized `docs/`.
- Promoted flat examples: `binarytree.c`, `strings.c`, `containers.cpp`,
  `virtual.cpp`, `blackjack.cpp`, `tictactoe.cpp`, `startrek.cpp` (short
  `com 1 she 100 xxx` transcript), beside the original eleven. Pending:
  `cxx_tls.cpp`, `matrix.cpp`, `libc-test.c`, `fileio.c`.
- `runtime/` sources + `runtime/build.ps1` rebuilt prebuilt objects; `kros/`
  sources + rebuilt KR32OS and KR232 kernel images; updated trial READMEs from
  `scripts/release-trial/templates/`.

## Preconditions

1. Phase 1/2 fixes are integrated (tasks 183/184/185, including G-235) and the
   Windows Debug and Release gates are green at the final tip. The portable
   matrix is green at `426cce7`; G-235 changes KR216 `%f` from literal `%.2f`
   text to real numbers (exit 0 either way), so the restage should include it.
2. Working tree clean, `git status` empty, release canonical `bin` at the tip.
   Stage from the clean tip only: `stage.ps1` copies `runtime/` and the example
   sources from the checkout it lives in, so a dirty tree mixes uncommitted
   sources with the release tools (see the `promo-test` lesson in
   `build/release-trial/trial-report.md`).
3. Lead approval to replace `C:\kr` (the lead messages the go); back up the
   existing trial tree first.
4. The payload must include release-hygiene's docs-install normalization
   (`cmake/InstallDocs.cmake.in` / root CMakeLists): `stage.ps1` copies
   `share/doc/kr` unchanged and does not re-normalize or copy repository docs.
5. Build the payload from the final-tip Release build: `scripts/verify-release.ps1`
   (tracked) proves the archive and unpacks it; `build/release-verify/unpack/`
   is a valid `-Prefix`. A gated `build/windows-msvc-release` tree can instead
   be installed with `cmake --install ... --config Release`.

## Commands

Run from the repository root (`C:\Users\kevin\repos\kr`), in a shell where
`cmake` and the VS toolchain resolve (the same shell as the Windows gate).

```powershell
# 0. Final-tip archive/verify run: builds the release twice, compares the
#    archives byte for byte, unpacks one, and runs the VMs, the guest and the
#    krc/krcm SDK consumer from the unpacked archive in both layouts.
pwsh -NoProfile -File scripts/verify-release.ps1 -Keep

# 1. Choose the payload prefix. The unpacked archive is the released payload;
#    alternatively install the gated Release tree into a prefix.
$prefix = 'build\release-verify\unpack\kr-0.2.0-windows-x64'
# $prefix = 'build\release-trial\prefix-final'
# if (Test-Path $prefix) { Remove-Item -Recurse -Force $prefix }
# cmake --install build\windows-msvc-release --prefix $prefix --config Release

# 2. Back up and replace C:\kr. stage.ps1 needs -Force for a non-empty target
#    and refuses a target whose name does not look like a trial tree.
Copy-Item C:\kr 'C:\kr-backup-20261216' -Recurse -ErrorAction Stop
pwsh -NoProfile -File scripts/release-trial/stage.ps1 `
    -KrRoot C:\kr -Prefix $prefix -Force

# 3. Gate the restaged tree: portable matrix (no -Allow), KDBG audit, SDK probe,
#    live DAP probe.
pwsh -NoProfile -File scripts/release-trial/examples-matrix.ps1 `
    -Root C:\kr -Out build\release-trial\examples-matrix-trial.md
pwsh -NoProfile -File scripts/release-trial/kdbg-audit.ps1 `
    -Root C:\kr -Out build\release-trial\kdbg-audit-trial.md
pwsh -NoProfile -File scripts/release-trial/sdk-probe.ps1 -Prefix C:\kr\sdk -Tag trial
pwsh -NoProfile -File scripts/release-trial/dap-probe.ps1 -Root C:\kr -Tag trial

# 4. Record the evidence in build/release-trial/trial-report.md and report.
```

`stage.ps1` copies `share/krcm`, so the fonts are present; it refuses a prefix
that lacks `share/krcm/presenter/fonts`. It builds the prebuilt runtime objects
and the kros images, and removes the KR32OS `.kro`/`.s` intermediates from
`kros/kr32/images` (keeps the built images, maps and symbols).

Expected matrix result: 18 examples x 3 targets with the expected statuses
(`hello-class`, `exceptions`, `containers`, `virtual` = 42; others 0) and
`GameRegex` true for `blackjack.cpp`, `tictactoe.cpp` and `startrek.cpp` on all
three targets. KDBG audit: `missing=0 outside=0 failed=0` with `noKdbg=1`
(`bios.kr32`). SDK probe: `KRC_SYSROOT=<root>/share/krc/sysroot`,
`KRC_PRESENTER_FONTS_DIR=<root>/share/krcm/presenter/fonts`, PASS. DAP probe:
23 checks. With G-235, KR216 `types.c` prints `6.25` / `10.5625` and `floats.c`
prints `20` / `-20.142857`; at `426cce7` they print the format literally and
still exit 0.

## Rehearsal evidence (before the final restage)

- `build/release-trial/candidate/` — rehearsal restage from the clean-tip
  archive: `examples-matrix-candidate.md` (all rows expected, all games match),
  `kdbg-audit-candidate.md` (57 images, 303 sources, 0 missing/outside, 1
  no-KDBG), `sdk-probe-candidate.log` (SDK from `candidate\sdk` PASS),
  `dap-probe-candidate.log` (23 checks).
- `build/release-trial/tooling-check/` — smoke restage from the tracked
  `scripts/release-trial/stage.ps1` (proves the tracked location runs).
- `build/release-trial/promo-test/` — earlier rehearsal staged from the
  `234dd12` Release collection but with the then-dirty working-tree runtime
  (task-185 WIP `libc.c`): KR216 `types.c`/`floats.c` hit the instruction budget
  (exit 124). Mixed-tree artifact, not a `234dd12` regression; kept as the
  lesson. Its KDBG audit and DAP probe are in `kdbg-audit-promo.md` and
  `dap-probe-promo.log`.
- `build/release-trial/verify-release-clean.log` — archive/verify pipeline run at
  `426cce7` plus the packaging changes in a clean worktree (two byte-identical
  archives, unpacked run, SDK consumer in both layouts, PASS); the archive is
  kept in `build/release-trial/archive-clean/`.

## Rollback

`C:\kr` is replaced wholesale. Keep the backup until the restaged tree passes
the matrix, KDBG audit, SDK probe and DAP probe; then remove the backup. The
repository and the release archive are untouched by the staging script.
