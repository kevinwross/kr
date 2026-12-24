# Trial restage runbook (`C:\kr`)

Tooling lives in `scripts/release-trial/`; evidence and rehearsal trees live in
`build/release-trial/` (ignored build output). Status 2026-12-23: final gap batch
**restaged at `455483d`** from the verified archive (SHA-256
`ff3a5db625f693c56ea38656b3acb2d59c50165ae9c7b531794c230ec5c43bd9`; see the
final section; `C:\kr` was absent on that date so no backup was needed). The
2026-12-17 P1/P2 record follows:
**restaged at `df47be8` from the normalized LF archive** (clean final tip; P1/P2
Windows gate at `b149b12`, 1720/1720; `8978302` is the docs-only gate record;
`df47be8` is the Linux-only `-Werror` fix that default-initializes two new
`Symbol` member-pointer fields; Linux x64 reran at `df47be8`, BitWhiz
independent). `C:\kr` carries tools reporting `df47be8`, and its staged text is
canonical LF (G-248 closed). Backups: previous `d930188` tree at
`C:\kr-backup-20261217-0902`; `a620387` at `C:\kr-backup-20261217-0635`;
`b35f3e0` at `C:\kr-backup-20261217-0105`; `41bf64f` at
`C:\kr-backup-20261216-2342`. The runbook below is both the procedure and the
record; the `b35f3e0`, `a620387`, `d930188` and `df47be8` runs are recorded near
the end.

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

## Final restage record (`b35f3e0`, 2026-12-16)

- **Archive/verify**: PASS. Two Release builds produced byte-identical
  `kr-0.2.0-windows-x64.zip` (162 files, SHA-256
  `acdf01ac9b4b66268ace34b94b62f3d1fa089b770ea0d14e9bb9be236403d7a1`), matching
  `SHA256SUMS`; unpacked archive ran the 3 VMs + debuggers, guest exit 42, SDK
  consumer in flat and `sdk/` layouts. Log:
  `build/release-trial/verify-release-final.log`. The verified archive and
  `SHA256SUMS` are published to `build/releases/`.
- **Payload**: `build/release-verify/unpack/kr-0.2.0-windows-x64`; backup
  `C:\kr-backup-20261216-2342` (597 files); stager log
  `build/release-trial/stage-trial.log`.
- **Restaged tree**: `b35f3e0` tools; 12 install-normalized docs; 18 flat
  portable examples, 4 pending, `kr32/` 5 files, `kr232/` 9 files, no `kr216/`;
  KR32OS 18 images + KR232 kernel; rebuilt runtime prebuilt objects; fonts;
  `sdk/`. 520 files total, 164 of them generated `examples/build/` output.
- **Matrix** (no `-Allow`): all 18 expected statuses, all 3 games match on all 3
  targets; KR216 `types.c` `6.25`/`10.5625`, `floats.c` `-20.142857`, startrek
  short transcript lines present —
  `build/release-trial/examples-matrix-trial.md`.
- **KDBG audit**: 57 images, 303 sources, 0 missing, 0 outside, 1 no-KDBG
  (`bios.kr32`), 0 failed — `build/release-trial/kdbg-audit-trial.md`.
- **SDK probe**: `KRC_SYSROOT=C:/kr/share/krc/sysroot`,
  `KRC_PRESENTER_FONTS_DIR=C:/kr/share/krcm/presenter/fonts`, PASS —
  `build/release-trial/sdk-probe-trial.log`.
- **DAP probe**: 23 checks, PASS — `build/release-trial/dap-probe-trial.log`.
- **Canonical collection**: the verifier's `-BuildDir` builds (default
  `KR_BIN_COLLECT=ON` at the time) copied `krc.exe`/`krld.exe` into `bin/`; the
  Release collection was restored from the gate build tree
  (`build/windows-msvc-release`, revision `69f697b`) with
  `refresh-canonical-bins.ps1 -Configuration Release -SkipBuild -BuildDir
  build\windows-msvc-release -Revision 69f697b3cc6dd1b4fcfe50dc21b6a02f791a64a9`;
  all five executable hashes match
  `build/release-trial/canonical-release-before-verify.txt`, and
  `-Check -Configuration Release -AllowStaleRevision` passes. **Fixed in
  task-192** (below). Details and residuals: `build/release-trial/trial-report.md`.

### Verifier hardening (task-192)

`scripts/release.ps1 -BuildDir` now configures with `-DKR_BIN_COLLECT=OFF`, and
`scripts/verify-release.ps1` snapshots `bin/` (every file, including `.revision`,
sysroot and `bin/debug`) before the builds, after both builds and at the end;
any change fails the run. Exercised from a clean worktree at `fba69b6` with the
fix applied: `verify-release.ps1 -Keep` → **PASS**, two builds byte-identical
(`kr-0.2.0-windows-x64.zip`, 162 files, SHA-256
`bcef8897ef5776887b7ad8a474e5a3c29e300f14e1109a241a2f75f245b9058f`),
`verify-release: canonical bin/ absent before and after` (the worktree had no
`bin/`; configure cache showed `KR_BIN_COLLECT:BOOL=OFF`), and the main
checkout's 195-file `bin/` snapshot was identical before/after
(`refresh-canonical-bins.ps1 -Check -Configuration Release
-AllowStaleRevision` PASS). The archive has the same 162-entry set as the
`b35f3e0` archive; 55 text files differ only by EOL (main working tree CRLF vs
the worktree's tracked LF) and 13 binaries/stamps by revision/build root — see
`build/release-trial/task-192-report.md` and `task192-archive-compare.md`.
`release.sh`/`verify-release.sh` got the Linux guard in task-201 (see below).

### Archive EOL determinism (task-194)

Contract: every text entry in the release archive is canonical LF (LF line
endings, final LF); binary assets are untouched. `cmake/NormalizeInstalledText.cmake`
(registered by `CMakeLists.txt` as an install script) folds `include/**`,
`share/krc/sysroot/**`, `share/krcm/**` and `share/doc/kr/**` to LF at install;
`scripts/release.ps1` folds the generated `lib/cmake/**` files (and any other
remaining CR/no-final-LF text) byte-exactly at pack; `scripts/verify-release.ps1`
fails when an unpacked archive text entry has a CR or no final LF. A source file
without a final newline gains one (9 installed files — the only content change);
an `@NAME@` pattern in source text fails the install loudly because
`file(CONFIGURE)` would substitute it.

Proof at `a3b5c4d` in a clean worktree (same revision and build root; only the
EOL state changed — the main checkout's 1088 CRLF text paths converted to CRLF):

- LF state: verify PASS, two builds byte-identical, archive SHA-256
  `d9d56ebdfe02e770734b326ccb6f482cc542f32d3ae1f28c3bc9f3b93b7a3493`, install 10 /
  pack 9 text files folded.
- CRLF state: verify PASS, two builds byte-identical, **same archive hash**,
  install 58 / pack 9 folded.
- CRLF vs LF archives: 162/162 files identical; `installed text assets are LF
  (134 file(s) checked)` in both; canonical `bin/` untouched.

The hash remains path/revision dependent (13 host binaries/stamps/libs); vs the
b35f3e0 main-checkout archive the other differences are 56 EOL-only files and 9
final-newline additions. `C:\kr` still carries the pre-fix b35f3e0 payload (CRLF
installed text), so it needs a re-stage from a normalized archive for exact
payload parity (EOL-only; functional behaviour unchanged) — left untouched here.
`release.sh`/`verify-release.sh` are now active on Linux (task-201: `--build-dir`/`--out-dir`, pack LF fold, canonical snapshot guard, LF assertion). Full record:
`build/release-trial/task-194-report.md`, logs `verify-eol-lf.log` /
`verify-eol-crlf.log`, archives `archive-eol-lf/` / `archive-eol-crlf/`.

### Staged-tree canonical LF (G-248)

`stage.ps1` runs `Normalize-StagedTree` after the runtime and kernel builds:
every non-binary file outside the generated `examples/build/` output is folded
to LF + final LF — staged `runtime/`, `kros/` and example sources,
`LICENSE`/`VERSION`, READMEs, `kros/kr32/images/kernel.map` and the KR32 sysroot
stubs. Binary assets are skipped by extension (`.exe`, `.lib`, `.kro`, `.kr32`,
`.kr216`, `.kr232`, `.bin`, `.meta`, `.sym`, `.ttf`, ...); the stage fails if any
non-binary text is left non-canonical. `templates/runtime-build.ps1` copies the
four KR32 stubs (`crt0.s`, `fileio.s`, `eh.s`, `display_call.s`) into the
sysroot as LF, so a standalone runtime rebuild from a CRLF checkout cannot
reintroduce CRLF. `scripts/release-trial/check-tree-lf.ps1 -Root <tree>`
verifies a staged tree independently.

Rehearsal at `e72afef` from the main CRLF checkout (scratch build
`build/release-trial/prep-tree` + `prep-out`; archive `646f55d4…`, 162 files;
staged tree `build/release-trial/g248-check`): `stage: normalized 56 text
file(s) to canonical LF (301 text files checked; generated examples/build
excluded)`; `check-tree-lf: 301 text file(s) are canonical LF`; repo sources
that are CRLF (`krc/targets/kr32/runtime/crt0.s` CR=38,
`krc/examples/blackjack.cpp` CR=385, `LICENSE` CR=21) are LF in the tree and the
sysroot `crt0.s`/`eh.s`/`fileio.s` stubs are CR=0, while binaries stay untouched
(`kernel.sym` CR=414, `libkrcrt.kro` CR=275, `krc.exe` CR=6497). Canonical
`bin/` unchanged (195 files). Probes on the rehearsal tree: matrix 18/18
expected + games; KDBG 57 images / 317 sources / 0 missing / 0 outside / 1
no-KDBG; SDK and DAP (23 checks) pass. `build/releases/` and `C:\kr` were not
touched during preparation. Full evidence:
`build/release-trial/stage-g248-rehearsal.log`, `*-g248.*`,
`examples-matrix-g248.md`, `kdbg-audit-g248.md`, `sdk-probe-g248.log`,
`dap-probe-g248.log`.

G-248 is closed by the final `d930188` restage (below): `stage: normalized 47
text file(s) to canonical LF (301 text files checked; generated examples/build
excluded)` and `check-tree-lf: 301 text file(s) are canonical LF` after the
probes; `C:\kr` is fully canonical LF outside binaries and generated
`examples/build`.

## Final normalized restage (`a620387`, 2026-12-17)

- **Verify from the clean main checkout**: `scripts/verify-release.ps1 -Keep` →
  PASS. Install folded 58 text files (main CRLF state), pack folded 9; LF
  assertion `installed text assets are LF (134 file(s) checked)`; two builds
  byte-identical `kr-0.2.0-windows-x64.zip` (162 files, SHA-256
  `2e3cab5fe4501ecc1471f0c36f93eeddc6df069922e3ab11f0315320a276d3fd`);
  `verify-release: canonical bin/ unchanged (195 file(s))`; main `bin/` snapshot
  identical before/after (`task195-canonical-before/after.txt`),
  `refresh-canonical-bins.ps1 -Check -Configuration Release
  -AllowStaleRevision` PASS (revision `d2063ab`). VMs/debuggers/guest exit 42/SDK
  flat+sdk pass. Log: `build/release-trial/verify-release-a620387.log`.
- **Publish**: `build/releases/` replaced with the normalized archive and
  matching `SHA256SUMS` (`2e3cab5f…`); copy at
  `build/release-trial/archive-a620387/`.
- **Backup + stage**: old `C:\kr` (`b35f3e0`, 520 files) → `C:\kr-backup-20261217-0105`;
  staged from `build/release-verify/unpack/kr-0.2.0-windows-x64` at `a620387`
  via `scripts/release-trial/stage.ps1 -Force`. `C:\kr\bin\krc.exe` reports
  `a620387`; 520 files (164 generated under `examples/build/`); 18 flat
  portable, 4 pending, `kr32/` 5, `kr232/` 9, no `kr216/`; 12 LF-normalized
  docs; fonts; 18 KR32OS images + KR232 kernel. Log:
  `build/release-trial/stage-trial2.log`.
- **Probes against `C:\kr`**: matrix 18/18 expected + all games match on all 3
  (`examples-matrix-a620387.md`); KDBG 57 images / 303 sources / 0 missing / 0
  outside / 1 no-KDBG (`kdbg-audit-a620387.md`); SDK PASS with
  `KRC_SYSROOT=C:/kr/share/krc/sysroot` (`sdk-probe-a620387.log`); DAP 23
  checks (`dap-probe-a620387.log`). KR216 `types.c`/`floats.c` print
  `6.25`/`10.5625` and `-20.142857`; startrek's short transcript is present.
- Trial-tree text note: the archive's installed payload is all-LF; `C:\kr`'s
  `runtime/` and example sources (staged from the main CRLF working tree) and
  the three `share/krc/sysroot/kr32/lib/*.s` stubs copied by `runtime/build.ps1`
  remain CRLF; this does not affect the archive contract or the probes.

## Final restage at `d930188` (normalized archive, G-248 closed, 2026-12-17)

- **Verify from the clean main checkout at `d930188`**:
  `scripts/verify-release.ps1 -Keep` → PASS (`verify-release-d930188.log`).
  Install folded 58 source text files (main CRLF state), pack folded 9; two
  builds byte-identical: `kr-0.2.0-windows-x64.zip`, 162 files, 14,615,792
  bytes, SHA-256
  `b76ea907fb2c17401b882bfa1b00e52cb9edc02298c4a5da47c3c2d4bf7d3143`;
  `installed text assets are LF (134 file(s) checked)`;
  `verify-release: canonical bin/ unchanged (195 file(s))`; main `bin/` snapshot
  identical before/after (`task203-final-canonical-before/after.txt`),
  `refresh-canonical-bins.ps1 -Check -Configuration Release
  -AllowStaleRevision` PASS (revision `caa9fd5`; `d930188` changes no code since
  the gate). VMs/debuggers/guest exit 42/SDK flat+sdk pass.
- **Publish**: `build/releases/` replaced with the normalized archive and
  matching `SHA256SUMS` (`b76ea907…`); copy at
  `build/release-trial/archive-d930188/`. Windows-only: no Linux archive is
  published here; `linux-x64` reports its own hash separately.
- **Backup + stage**: old `C:\kr` (`a620387`, 520 files) →
  `C:\kr-backup-20261217-0635`; staged from
  `build/release-verify/unpack/kr-0.2.0-windows-x64` at `d930188` via
  `stage.ps1 -Force` (`stage-final.log`). `C:\kr\bin\krc.exe` reports
  `d930188`; 520 files (164 generated under `examples/build/`; 356 shipped); 18
  flat portable, 5 pending (4 + README), `kr32/` 5, `kr232/` 9, no `kr216/`;
  12 docs; 4 fonts; 18 KR32OS images + KR232 kernel. `stage: normalized 47 text
  file(s) to canonical LF (301 text files checked; generated examples/build
  excluded)`; `check-tree-lf: 301 text file(s) are canonical LF` after the
  probes (G-248 closed). Binaries untouched (`kernel.sym`, `.kro`, `krc.exe`).
- **Probes against `C:\kr`**: matrix 18/18 expected + all games on all 3
  (`examples-matrix-d930188.md`); KDBG 57 images / 317 sources / 0 missing / 0
  outside / 1 no-KDBG (`kdbg-audit-d930188.md`); SDK PASS with
  `KRC_SYSROOT=C:/kr/share/krc/sysroot` and
  `KRC_FONTS=C:/kr/share/krcm/presenter/fonts` (`sdk-probe-d930188.log`); DAP 23
  checks (`dap-probe-d930188.log`). KR216 `types.c`/`floats.c` print
  `6.25`/`10.5625` and `-20.142857`; startrek's short transcript is present.
- Residuals: canonical Release remains `caa9fd5` (no code after the gate;
  `d930188` is docs/CMake-docs/scripts); Linux `.sh` mirror is task-201's
  separate work (no trial `.sh` staging; `linux-x64` publishes no archive in
  `build/releases`); ARM64 is independent on BitWhiz; the archive hash remains
  revision/build-root dependent (13 files).

## Final restage at `df47be8` (P1/P2 payload, 2026-12-17)

- **Verify from the clean main checkout at `df47be8`**:
  `scripts/verify-release.ps1 -Keep` → PASS (`verify-release-df47be8.log`).
  Install folded 58 source text files (main CRLF state), pack folded 9; two
  builds byte-identical: `kr-0.2.0-windows-x64.zip`, 162 files, 14,812,612
  bytes, SHA-256
  `ee529a9bf31667108cbbe003082693e217644d29e9dfd33c6c621871bda113cc`;
  `installed text assets are LF (134 file(s) checked)`;
  `verify-release: canonical bin/ unchanged (195 file(s))`; main `bin/` snapshot
  identical before/after (`task215-canonical-before/after.txt`),
  `refresh-canonical-bins.ps1 -Check -Configuration Release
  -AllowStaleRevision` PASS (revision `df47be8`; the Windows gate refreshed the
  canonical collection to the final tip). VMs/debuggers/guest exit 42/SDK
  flat+sdk pass. HEAD stayed `df47be8` throughout the run.
- **Publish**: `build/releases/` replaced with the normalized archive and
  matching `SHA256SUMS` (`ee529a9b…`); copy at
  `build/release-trial/archive-df47be8/`. Older normalized archives kept at
  `archive-d930188/` (`b76ea907…`) and `archive-a620387/` (`2e3cab5f…`).
  Windows-only: no Linux archive is published here.
- **Backup + stage**: old `C:\kr` (`d930188`, 520 files) →
  `C:\kr-backup-20261217-0902`; staged from
  `build/release-verify/unpack/kr-0.2.0-windows-x64` at `df47be8` via
  `stage.ps1 -Force` (`stage-df47be8.log`). `C:\kr\bin\krc.exe` reports
  `df47be8`; 520 files (164 generated under `examples/build/`; 356 shipped); 18
  flat portable, 5 pending (4 + README), `kr32/` 5, `kr232/` 9, no `kr216/`;
  12 docs; 4 fonts; 18 KR32OS images + KR232 kernel. `stage: normalized 47 text
  file(s) to canonical LF (301 text files checked; generated examples/build
  excluded)`; `check-tree-lf: 301 text file(s) are canonical LF` after the
  probes (G-248 remains closed). Binaries untouched (`kernel.sym`, `.kro`,
  `krc.exe`).
- **Probes against `C:\kr`**: matrix 18/18 expected + all games on all 3
  (`examples-matrix-df47be8.md`); KDBG 57 images / 317 sources / 0 missing / 0
  outside / 1 no-KDBG (`kdbg-audit-df47be8.md`); SDK PASS with
  `KRC_SYSROOT=C:/kr/share/krc/sysroot` and
  `KRC_FONTS=C:/kr/share/krcm/presenter/fonts` (`sdk-probe-df47be8.log`); DAP 23
  checks (`dap-probe-df47be8.log`). KR216 `types.c`/`floats.c` print
  `6.25`/`10.5625` and `-20.142857`; startrek's short transcript is present.
- **Aborted `8978302` attempt**: the first P1/P2 run started on `8978302` and
  failed its archive comparison because `df47be8` landed mid-run: 162 entries
  each, 161 identical, only `include/krc/frontend/sema.h` differed (`8978302`
  41,495 B vs `df47be8` 41,510 B, the two default member initializers); the
  change is header-only so binaries and stamps matched. That was a mid-run
  source change, not a determinism regression; nothing was published, and the
  run was redone at clean `df47be8`. Evidence:
  `build/release-trial/task215-8978302-aborted/` and
  `task215-8978302-midrun-diff.md`.
- Residuals: Linux x64 final gates at `df47be8` are running (BitWhiz
  independent); canonical Release is `df47be8` (matches the tip); the archive
  hash remains revision/build-root dependent (13 files); G-248 remains closed;
  the Linux `.sh` mirror is task-201's separate work.

## Rollback

`C:\kr` is replaced wholesale. Keep the backup until the restaged tree passes
the matrix, KDBG audit, SDK probe and DAP probe; then remove the backup. The
repository and the release archive are untouched by the staging script.

## Final gap-batch restage — 2026-12-23 (`455483d`)

- **Tip / payload:** clean `455483d99bc7471efdb9286c7f2c3c18c4041435`; x64 clean
  gate PASS (Windows Debug/Release 1796/1796; Linux gcc-debug, clang-debug,
  gcc-release 1797/1797; sanitize 1795/1795; canonical Windows+Linux refreshed at
  `455483d`, 91 sysroot files). ARM64 at the same tip: BitWhiz gcc-debug and
  BitSplit gcc-release both 1794/1794.
- **Archive:** `build/releases/kr-0.2.0-windows-x64.zip` — 218 entries,
  15,957,570 bytes, SHA-256
  `ff3a5db625f693c56ea38656b3acb2d59c50165ae9c7b531794c230ec5c43bd9`,
  with matching `build/releases/SHA256SUMS`; `verify-release.ps1 -Keep` PASS
  (two byte-identical builds, LF text assets, canonical `bin/` unchanged).
  Log: `build/release-trial/verify-release-455483d.log` (the first attempt hit
  a transient file lock while packing the second build; retry PASS, failed log
  retained as `...-attempt1.log`).
- **Stage:** `C:\kr` was absent, so no backup; staged from
  `build/release-verify/unpack/kr-0.2.0-windows-x64` with
  `stage.ps1 -Revision 455483d -Force` (`stage-455483d.log`). krc reports
  `455483d`; catalogs are at `C:\kr\share\krc\targets\{kr32,kr216,kr232}`;
  580 files (164 generated `examples/build/*`, 416 shipped/static).
- **Probes against `C:\kr`:** examples matrix 18 examples x 3 targets PASS and
  all three games' regexes true; KDBG audit 57 images / 331 sources / 0
  missing / 0 outside / 0 failed / 1 no-KDBG (`bios.kr32`); SDK probe PASS;
  DAP probe 23 checks / 14 requests; `check-tree-lf` 360 text files canonical
  LF; catalog single-source builds on all three targets PASS (kr32/kr216
  standard runtimes; kr232 catalog-derived `standard` -> `full` fallback).
  Evidence: `build/release-trial/examples-matrix-455483d.md`,
  `kdbg-audit-455483d.md`, `sdk-probe-455483d.log`,
  `dap-probe-455483d.log`, `check-tree-lf-455483d.log`,
  `catalog-single-source-455483d.log`, `recut-455483d.md`.
- **Residual:** G-255 stays partially fixed on multiple-inheritance adjustments
  only (owner decision: do not implement multiple inheritance); G-264 is fixed.
