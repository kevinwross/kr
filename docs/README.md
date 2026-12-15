# Documentation index

The merged tree's authoritative documents live at the repository root:

| Document | Purpose |
|---|---|
| [migration.md](../migration.md) | the approved plan: scope, target tree, topology, phases, risks, decisions, and the measured phase records |
| [cli-contract.md](../cli-contract.md) | CLI surface 2: grammar, commands, option table, exit policy, and the `krcm::app` driver |
| [gaps.md](../gaps.md) | the living gap register and worklist |
| [README.md](../README.md) | what the tree is, how to build, gate and release it |
| [AGENTS.md](../AGENTS.md) | standing instructions for working in the tree |
| [docs/dbg-command.md](dbg-command.md) | the in-VM debugger command: design, milestones and decisions |
| [docs/project-manager-plan.md](project-manager-plan.md) | folder-rooted multi-file project model, manifest, project manager UI, multi-target artifacts and build plan |
| [docs/code-size.md](code-size.md) | the checked code-size measurement: audit source set, metrics and baseline |
| [p0-checklist.md](../p0-checklist.md) | P0's execution checklist |
| [p0/](../p0/) | P0 working papers, including the frozen parity corpus |
| [scripts/](../scripts/) | the gate entry points (`gate-x64.ps1` for the Windows Debug/Release gate by default, with `-IncludeLinux` for the full six-row x64 matrix; `gate-x64.sh`, `gate-windows.ps1`, `gate-linux.sh`), `doctor`, the row-count table, the code-size measurement, and the release/verify scripts |

## Quarantined component documentation

`krc/docs/` and `debugger/docs/` were imported with their components from the
pre-merge repositories. They remain as reference and history: their paths, sibling
checkouts and family-gate instructions describe the layout before the merge, not
this tree. Where they disagree with the root documents above, the root documents
win. Decisions about a removed machine (for example the kr16 removal ADR under
`krc/docs/decisions/`) stay here as the record of that decision.
