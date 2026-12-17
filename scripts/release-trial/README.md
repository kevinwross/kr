# Release-trial tooling

Tracked tooling for staging and verifying the proposed `kr/` release layout
(`C:\kr` during the trial): the release install payload plus `examples/`,
`runtime/`, `kros/`, `sdk/` and `docs/`. The generated evidence and the trial
report stay under `build/release-trial/` (ignored build output).

`RESTAGE.md` is the runbook for replacing `C:\kr`: preconditions, exact
commands, expected results, rollback. `promotion-list.md` maps every example
from its repository source to its trial destination (`examples/`, `pending/`,
the target directories) and lists what is not staged.

| File | Purpose |
|---|---|
| `stage.ps1` | Stages the tree from `-Prefix` (a Release install prefix or an unpacked release archive) plus the repository sources: release payload, promoted/pending/target examples, runtime sources, `runtime/build.ps1` prebuilt objects, kros sources and rebuilt KR32OS/KR232 kernel images, and the trial READMEs. Replaces the target; an existing non-empty target needs `-Force` and a trial-shaped name. |
| `templates/` | Trial README (`trial-README.md`), examples README/pending README, runtime README and build recipe, kros READMEs and the staged KR32OS build script. `stage.ps1` copies these; edit them here, not in `C:\kr`. |
| `examples-matrix.ps1` | Builds and runs the 18 flat portable examples and the scripted games on all three targets of a staged tree (`-Root`, optional `-Allow name:target` for known failures), checks expected exit statuses and game transcripts, and writes a Markdown summary and the trial tree's `examples/build/`. |
| `kdbg-audit.ps1` | Dumps `--dump-symbols` for every image under `examples/build/` and `kros/` and fails on absolute paths, paths outside `-Root`, or missing files; one image without a `.kdbg` section (`bios.kr32`) is reported as `noKdbg`. |
| `sdk-probe.ps1` + `sdk-probe/` | Configures, builds and runs a minimal CMake consumer against `-Prefix` (`<tree>\sdk` for the release layout or a flat prefix): checks the exported `krc`/`krcm` targets, that `KRC_SYSROOT`, `KRC_KR32_RUNTIME_DIR` and `KRC_PRESENTER_FONTS_DIR` exist, and links `krcm::display`. Work output: `build/release-trial/sdk-probe-<tag>`. |
| `dap-probe.ps1` | Drives `debugger/tests/check_dap.cmake` against `<root>\bin\kr32.exe dbg --dap` with the matrix's `examples/build/kr32/members.kr32`: breakpoint at `examples/members.cpp`, `main` frame, `list` local, source served. Work output: `build/release-trial/dap-probe-<tag>`. |
| `make-worktree-crlf.ps1` | Converts a worktree's tracked text to the main checkout's CRLF EOL state (path list from the reference repo's `git ls-files --eol`), so the release archive can be tested for EOL independence at one revision and one build root. |
| `compare-archives.ps1` | Extracts two release archives and compares their relative file sets and SHA-256 values; writes a Markdown difference list. |
| `check-tree-lf.ps1` | Checks that a staged trial tree's non-binary text (excluding the generated `examples/build` output) is canonical LF; evidence for G-248. |
| `promotion-list.md` | Source→destination promotion list, pending set, target directories, what is not staged. |
| `RESTAGE.md` | Restage runbook: preconditions, final-tip archive/verify, backup, stager, matrix, KDBG audit, SDK probe, DAP probe, rollback. |

## Inputs and assumptions

- `-Prefix` must be a complete Release install (or the unpacked archive from
  `scripts/verify-release.ps1 -Keep`): `bin/{krc,krld,kr32,kr216,kr232}`, `share/krc/sysroot`,
  `share/krcm/presenter/fonts`, `include/`, `lib/cmake/{krc,krcm}`, `share/doc/kr`.
  `stage.ps1` refuses a prefix without the fonts.
- Stage from a clean checkout: the stager copies `runtime/` and the example
  sources from the tree it lives in, so a dirty tree would mix uncommitted
  sources with the release tools.
- Game fixtures are read from `krc/tests/fixtures/games/` in the repository;
  the short startrek transcript is written under `<root>/examples/build/`.
- Windows PowerShell; the stager, matrix, audit, SDK and DAP scripts are
  PowerShell. The Linux release/verify mirror is active (`scripts/release.sh`,
  `scripts/verify-release.sh`: `--build-dir`/`--out-dir`, pack LF fold, canonical
  snapshot guard, LF assertion); the trial stager/matrix/audit/SDK/DAP remain
  Windows-only. `runtime/build.sh` and a kros shell script remain follow-ups.

## Relationship to the release scripts

`scripts/release.ps1` / `.sh` build the deterministic release archive and
`SHA256SUMS`; `scripts/verify-release.ps1` / `.sh` build it twice, compare,
unpack and exercise the unpacked archive (VMs, debugger, guest, and on Windows
the `krc`/`krcm` SDK consumer in flat and `sdk/` layouts). Those scripts are
tracked under `scripts/` and are not part of this directory. On Windows,
`release.ps1 -BuildDir` configures `KR_BIN_COLLECT=OFF` and `verify-release.ps1`
snapshots canonical `bin/` before, during and after the run and fails if it
changes, so archive verification never edits the collections (task-192). The
archive's text entries are canonical LF (LF line endings and a final LF): the
install folds installed source text (`include/**`, `share/krc/sysroot/**`,
`share/krcm/**`, `share/doc/kr/**`), `release.ps1` folds generated `lib/cmake/**`
and any remaining text at pack, and `verify-release.ps1` fails on a CR byte or a
missing final LF. The archive is therefore identical whether the checkout
carries CRLF or LF text (task-194). The trial payload can be the unpacked
archive from `verify-release.ps1 -Keep`; see `RESTAGE.md`.

`stage.ps1` also normalizes the staged tree itself to canonical LF (G-248): the
staged `runtime/`, `kros/` and example sources, `LICENSE`/`VERSION` and the KR32
`.s` stubs copied into the sysroot are folded after the runtime/kernel builds,
and the three sysroot stubs (`crt0.s`, `fileio.s`, `eh.s`) are copied as LF by
`templates/runtime-build.ps1` so a standalone runtime rebuild from a CRLF
checkout cannot reintroduce CRLF. Binary assets (`.exe`, `.lib`, `.kro`,
`.kr32`, `.sym`, `.meta`, `.bin`, `.ttf`, ...) and generated `examples/build`
output are skipped; `check-tree-lf.ps1` verifies the result. G-248 is closed by
the `d930188` restage: `check-tree-lf` reports 301 text files canonical LF in
`C:\kr` after the probes.

## Evidence

`build/release-trial/trial-report.md` is the trial report; the directory also
holds the rehearsal trees (`candidate/`, `promo-test/`, `tooling-check/`), the
clean-tip archive (`archive-clean/`), the final-restage logs
(`verify-release-final.log`, `stage-trial.log`, `*-trial.*`), the EOL proof
(`verify-eol-lf.log`, `verify-eol-crlf.log`, `archive-eol-lf/`,
`archive-eol-crlf/`), the G-248 rehearsal (`stage-g248-rehearsal.log`, `*-g248.*`,
`g248-check/`), and the logs named per rehearsal. `RESTAGE.md` records the
restages at `b35f3e0`, `a620387`, `d930188` and `df47be8` (the final P1/P2
normalized archive, `ee529a9b…`; G-248 closed), the verifier/EOL hardening runs,
the G-248 staged-tree normalization, and the aborted `8978302` mid-run attempt
(`task215-8978302-aborted/`).
