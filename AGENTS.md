# AGENTS.md — the merged KR tree

One repository for the KR teaching machines — **kr32**, **kr232** and **kr216** — their
compiler (`krc`, `krld`), the shared host layer (`krcm`) and the debugger. The plan is
[`migration.md`](migration.md); the CLI contract is [`cli-contract.md`](cli-contract.md);
the gap register is [`gaps.md`](gaps.md). **kr16 is out of scope**: it keeps its own
repository and is not imported, built or released from here.

## Build

A Developer PowerShell for VS 18 (Windows) or a WSL/`bash` shell (Linux) is assumed;
`cmake`, `ctest` and the compiler are not on a plain `PATH`.

```powershell
cmake --preset windows-msvc-debug        # one configure for the whole tree
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

```sh
cmake --preset linux-gcc-debug && cmake --build --preset linux-gcc-debug && ctest --preset linux-gcc-debug
```

Components also build standalone (`cmake -S krc -B krc/build/...`, same for `krcm`), which
is how a component change is checked before the root configure.
A standalone configure with tests on registers no VM-backed executed rows and warns with
the skipped count; configure the merged root for those rows.

## Cadence (`migration.md` §7.1a)

- **Inner loop:** Windows x64 Debug only, the touched target and the touched rows.
- **Batch gate:** the ordinary push gate is `scripts/gate-x64.ps1 -Batch`
  (Windows Debug + Linux GCC Debug, full suites, canonical refresh skipped; its
  Linux half is `scripts/gate-x64.sh --batch`). Keep the full six-row matrix
  `scripts/gate-x64.ps1 -IncludeLinux` for nightly/milestone gates and releases.
  There is no remote CI and no `check-family.ps1` in this tree; every gate is a
  local run.
- The suite runs at the presets' `jobs: 8`; builds use `-j 30`; one build directory per
  agent.
- **Linux builds run from the ext4 mirror** (`~/mirrors/<repo>`), never from `/mnt/c`.
- **ARM64 gate:** the Raspberry Pi builders are driven by `scripts/gate-arm64.ps1`;
  the current Carnation pair is `bitwhiz` (sanitize) and `bitsplit`
  (gcc-debug/clang-debug), with `-Site surprise` selecting the equivalent
  `bitsmack`/`bitscratch` pair on the separate Surprise network. Routine mode
  reuses persistent `~/repos/kr-arm64-routine` worktrees (incremental build trees;
  ccache is used when installed) and excludes the `extended` and ARM64-measured
  `arm64-extended` labels from `linux-sanitize`; the latter is the reviewable
  list in `scripts/arm64-extended-tests.txt`, with a small named set of slow
  kr232/kr216 rows kept in the routine smoke run. `-Full` runs the full
  four-preset clean matrix in fresh worktrees for nightly/milestone evidence.
  The complete procedure, single-host fallback and evidence rules are in
  [`docs/arm64-build-test.md`](docs/arm64-build-test.md). The x64 gate does not
  include ARM64.
- **Extended tests:** measured long rows carry `extended` (x64 sanitizer,
  `scripts/x64-extended-tests.txt`, 104 rows) or `arm64-extended` (ARM64
  sanitizer, `scripts/arm64-extended-tests.txt`, 186 rows); both label rows
  >=60 s on their platform's sanitize cost data except the same 17 named kept
  representatives in `scripts/extended-tests-policy.json`. Routine ARM64
  sanitize uses `gate-linux.sh --exclude-label "extended|arm64-extended"` and
  asserts the `[sanitize-quick-arm64]` count (1545 rows); x64's
  `[sanitize-quick]` is 1734 rows, and no x64 gate filters `extended`.
  `scripts/update-extended-tests.ps1` recomputes the two lists and both quick
  sections from CTest cost data (`-Check` by default, `-Update` to write). The
  full nightly matrix and `gate-arm64.ps1 -Full` include every row.
- **The default presets fill canonical collections** through the root `kr_bin` target:
  Release puts `krc`, `krld`, `kr32`, `kr216`, `kr232` in `<repo>/bin`; Debug puts
  them in `<repo>/bin/debug`. The clang and sanitizer check builds set
  `KR_BIN_COLLECT=OFF` and never overwrite those directories.

## Pushing

`scripts/push.ps1` is the root push helper. It classifies the commits a push
would publish (plus any uncommitted paths) as documentation-only (Markdown,
`docs/`, `.agents/`, `LICENSE`) or code. Documentation-only work needs no build.
Any code, test, fixture or script change runs the fast batch gate
`scripts/gate-x64.ps1 -Batch` on the clean tree and pushes only after its
`summary.txt` records PASS at HEAD; `-Full` runs the full six-row
`scripts/gate-x64.ps1 -IncludeLinux` gate instead. `-DryRun` prints the decision
and gate command without building or pushing. A dirty tree, a missing or failed
gate, or summary evidence for another revision refuses the push; the helper
never force-pushes. The inherited `krc/scripts/push.ps1` and the
`krc/AGENTS.local.md` / `krc/docs/kr-build-instructions.md` push instructions
describe the pre-merge component checkout, not this tree.

## Rules

- The five superseded repositories (`krcompiler`, `kr32`, `kr216`, `kr232`, `krdbg`) are
  frozen as reference only: no tracked file there is edited, and this tree neither
  builds nor reads them. The executed rows run the in-tree `kr32`/`kr216`/`kr232`
  targets, wired by the root as generator expressions.
- The debugger is hosted by the VM executables: `<vm> dbg <image>` runs the krdbg surface
  in process, and `krdbg_demo` remains the screenshot/headless test harness. The adapters
  live with the machines they debug (`vm/krN/src/adapter/`); the shared surface is in
  `debugger/surface/`.
- Host code lives in `krcm/`, `krc/`, `vm/kr232/` and (from P3) `debugger/`; guest code
  lives under `krc/targets/`, `krc/sysroot/` and each `vm/*/targets/`, and is compiled by
  `krc`, never by the host compiler.
- **Uniformity is a rule, not an aspiration.** The three VMs are operated the same way:
  same option names, device semantics, report formats, exit codes and diagnostic shapes;
  only the intended machine differences in `cli-contract.md` §9 are allowed. A gap that
  exists because one VM drifted is closed toward the family behaviour.
- The frozen parity corpus is [`p0/parity-corpus.tsv`](p0/parity-corpus.tsv); a phase that
  changes bytes it records has to explain the change, not normalise it.
- Measured row counts are in [`migration.md`](migration.md) §7.2 and
  [`p0/baseline.md`](p0/baseline.md); the gate asserts them per platform.
