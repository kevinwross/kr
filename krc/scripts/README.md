# krc/scripts — imported pre-merge gate scripts

These scripts were imported with the compiler component from the pre-merge
`krcompiler` repository. They are **historical reference**, not entry points for
the merged tree: the merged tree's gate, doctor, mirror, canonical-bin and
release scripts live in the repository root [`scripts/`](../../scripts/README.md).
Root documents ([`README.md`](../../README.md), [`AGENTS.md`](../../AGENTS.md))
and root scripts win wherever they disagree with this directory.

## Layout these scripts assume

They expect the old six-checkout family layout, with `krcompiler` as the
repository holding `krc` and one sibling checkout per machine:

```text
<family>/
  krcompiler/     this component (the gate scripts' ROOT)
  kr32/
  kr16/
  kr232/          scripts/check-family.ps1 and scripts/check-arm64.ps1
  kr216/
  krdbg/
```

They run the component's presets (`windows-msvc-*`, `linux-gcc-*`,
`linux-clang-debug`, `linux-sanitize`) from that component root, discover VM
binaries in sibling build trees, and mirror the family under
`/mnt/c/Users/*/repos/<repo>` and `~/mirrors/<repo>`. The merged tree has one
root preset set, in-tree VM targets, and its own scripts; none of those
assumptions hold for the active build. See
[`krc/docs/kr-build-instructions.md`](../docs/kr-build-instructions.md) for the
imported family guide and [`docs/README.md`](../../docs/README.md) for the
imported-document boundary.

## Review audit (T2/M-37 and H-13)

This is every script or build document named by the T2/M-37 and H-13 findings in
`review-combined-ds.md`, with its status in the merged tree:

| Reviewed path (relative to `krc/`) | Status in the merged tree | Current replacement |
|---|---|---|
| `scripts/gate-windows.ps1` | Imported pre-merge. Line 26 passes `-Repo krcompiler` and the script runs the old component presets. | [`scripts/gate-windows.ps1`](../../scripts/gate-windows.ps1) |
| `scripts/gate-linux.sh` | Imported pre-merge. **H-13 fixed here**: `--in-place` is accepted by the main option loop, and the doctor is now `$ROOT/scripts/doctor.sh` with its exit status checked (T2/M-37). The preset/mirror layout remains pre-merge. | [`scripts/gate-linux.sh`](../../scripts/gate-linux.sh) |
| `scripts/gate-clean.ps1` | Imported pre-merge. Hard-codes the six repositories and `/mnt/c/Users/*/repos/krcompiler`; not runnable in the merged layout. | Clean-build x64 gate [`scripts/gate-x64.ps1`](../../scripts/gate-x64.ps1) / [`gate-x64.sh`](../../scripts/gate-x64.sh); no `gate-clean.ps1` exists or ever existed in the merged tree's history. |
| `scripts/install-tools.ps1` | Imported pre-merge. Maps tools onto `krcompiler`, `kr32`, `kr216`, `kr232` checkout paths. | Not needed: root [`scripts/refresh-canonical-bins.ps1`](../../scripts/refresh-canonical-bins.ps1) / `.sh` fill `bin/` and `bin/debug/`; the presets build the in-tree tools. |
| `scripts/verify-release.ps1` | Imported pre-merge. Its VM fallback looks in `../kr32/...` sibling build trees. | [`scripts/verify-release.ps1`](../../scripts/verify-release.ps1) / [`.sh`](../../scripts/verify-release.sh); use `vm/krc_kr32.exe` or `KRC_KR32_VM` for the imported copy. |
| `docs/kr-build-instructions.md` | Imported pre-merge guide; lives at [`krc/docs/kr-build-instructions.md`](../docs/kr-build-instructions.md). The root has no `docs/kr-build-instructions.md`. | [`README.md`](../../README.md), [`scripts/README.md`](../../scripts/README.md), [`migration.md`](../../migration.md) |
| `README.md` | Root merged-tree README; uses root presets and root gate scripts. | `README.md` at the repository root |

`check-family.ps1` from T1 is also absent from this tree and its history; it
belonged to the `kr232` sibling checkout. The merged tree's local family gate is
[`scripts/gate-x64.ps1`](../../scripts/gate-x64.ps1) (`-IncludeLinux` for the
full x64 matrix; [`gate-x64.sh`](../../scripts/gate-x64.sh) is its Linux half).
There is no remote CI. See
[`docs/q4-family-gate-decision-brief.md`](../../docs/q4-family-gate-decision-brief.md)
for the Q4 decision brief.

The other files here (`bootstrap.*`, `check-lf-identity.ps1`, `doctor.*`,
`kr-mirror.sh`, `package.ps1`, `push.ps1`) are part of the same imported
pre-merge tooling and are left as history; the merged-tree equivalents are the
root `scripts/` files listed in [`scripts/README.md`](../../scripts/README.md).
