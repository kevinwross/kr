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
- **Batch gate:** Windows Debug + WSL Debug, full suites; Release at milestones. The
  local x64 gate is `scripts/gate-x64.ps1` (`-IncludeLinux` adds the four Linux rows;
  `scripts/gate-x64.sh` is its Linux half). There is no remote CI and no
  `check-family.ps1` in this tree; every gate is a local run.
- The suite runs at the presets' `jobs: 8`; builds use `-j 30`; one build directory per
  agent.
- **Linux builds run from the ext4 mirror** (`~/mirrors/<repo>`), never from `/mnt/c`.
- **ARM64 gate:** the Raspberry Pi builders are driven by `scripts/gate-arm64.ps1`;
  the current Carnation pair is `bitwhiz` (sanitize) and `bitsplit`
  (gcc-debug/clang-debug/gcc-release), with `-Site surprise` selecting the
  equivalent `bitsmack`/`bitscratch` pair on the separate Surprise network. The
  complete procedure, single-host fallback and evidence rules are in
  [`docs/arm64-build-test.md`](docs/arm64-build-test.md). The x64 gate does not
  include ARM64.
- **The default presets fill canonical collections** through the root `kr_bin` target:
  Release puts `krc`, `krld`, `kr32`, `kr216`, `kr232` in `<repo>/bin`; Debug puts
  them in `<repo>/bin/debug`. The clang and sanitizer check builds set
  `KR_BIN_COLLECT=OFF` and never overwrite those directories.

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
