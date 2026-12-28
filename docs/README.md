# Documentation index

The merged tree's authoritative documents live at the repository root:

| Document | Purpose |
|---|---|
| [migration.md](../migration.md) | the approved plan: scope, target tree, topology, phases, risks, decisions, and the measured phase records |
| [cli-contract.md](../cli-contract.md) | CLI surface 2: grammar, commands, option table, exit policy, and the `krcm::app` driver |
| [gaps.md](../gaps.md) | the living gap register and worklist |
| [README.md](../README.md) | what the tree is, how to build, gate and release it |
| [AGENTS.md](../AGENTS.md) | standing instructions for working in the tree |
| [docs/arm64-build-test.md](arm64-build-test.md) | canonical native ARM64 build/test procedure for the Raspberry Pi builders at Carnation (`bitwhiz`/`bitsplit`) and Surprise (`bitsmack`/`bitscratch`); two-host split, site fallback, single-host fallback, `scripts/gate-arm64.ps1` |
| [docs/dbg-command.md](dbg-command.md) | the in-VM debugger command: design, milestones and decisions |
| [docs/project-manager-plan.md](project-manager-plan.md) | folder-rooted multi-file project model, manifest, project manager UI, multi-target artifacts and build plan |
| [docs/project-workflow-implementation.md](project-workflow-implementation.md) | approved implementation contract for the recents-first home, single-target catalog-driven projects, PROJECT/return navigation, kr232 kernel pair and Build-card memory map ([mockups](mockups/project-workflow/README.md)) |
| [docs/project-multi-target-v3.md](project-multi-target-v3.md) | version-3 multi-target `.krproj` schema, profile resolution/validation API, discovery/coexistence and the pending host/builder/UI wiring (ADR 0086) |
| [docs/code-size.md](code-size.md) | the checked code-size measurement: audit source set, metrics and baseline |
| [docs/q4-family-gate-decision-brief.md](q4-family-gate-decision-brief.md) | Q4 decision record: local gates are the documented procedure; no remote CI |
| [docs/q8-tests-registry-spike.md](q8-tests-registry-spike.md) | Q8 spike on the compiler test registry: measurements, options, defer recommendation |
| [docs/implementation-tracker-split-proposal.md](implementation-tracker-split-proposal.md) | proposal (lead-owned) to split historical gate evidence out of `krc/implementation.md` |
| [docs/sanitizer-platform-gap.md](sanitizer-platform-gap.md) | MSVC/Linux sanitizer platform gap: evidence, disposition and closure options |
| [docs/build-low-sweep.md](build-low-sweep.md) | BUILD-03 Low-sweep dispositions for build/tests/scripts/docs items |
| [p0-checklist.md](../p0-checklist.md) | P0's execution checklist |
| [p0/](../p0/) | P0 working papers, including the frozen parity corpus |
| [scripts/](../scripts/) | the gate entry points (`gate-x64.ps1` for the Windows Debug/Release gate by default, with `-IncludeLinux` for the full six-row x64 matrix; `gate-x64.sh`, `gate-windows.ps1`, `gate-linux.sh`), `doctor`, the row-count table, the code-size measurement, and the release/verify scripts |

## Current guides and references (release documents)

These five documents are current for the merged tree at 0.2.0; they are not
quarantined or imported history. The release archive installs them beside the
root documents under `share/doc/kr/`, and the release-layout trial stages the
same set under `docs/`.

| Document | Purpose |
|---|---|
| [KR32 Programmer's Reference](../vm/kr32/docs/KR32ProgrammersReference.md) | running, programming, debugging and every instruction of the KR32 machine |
| [KR232 Programmer's Reference](../vm/kr232/docs/KR232ProgrammersReference.md) | the KR232 machine, ABI, runtime, devices and instruction reference |
| [KR216 Programmer's Reference](../vm/kr216/docs/KR216ProgrammersReference.md) | the KR216 machine, ABI, runtime and instruction reference |
| [krc and krld user guide](../krc/docs/KrcKrldUserGuide.md) | building, linking and targeting guest programs; exit codes and troubleshooting |
| [KRDbg User Guide](../debugger/docs/KRDbgUserGuide.md) | the embedded `<vm> dbg` debugger, window, headless automation and DAP |

## Link policy

Links in the current documents are relative to their place in the source tree.
Owner specifications under `vm/*/docs`, `krc/docs`, `krcm/docs` and
`debugger/docs` are source-tree documents; the release tree ships the root
documents and the five guides/references. The install step flattens them into
`share/doc/kr/`: links between shipped documents become basename links, links
into the wider owner set become `(source tree: path)` references, and every
installed copy is LF. The source tree keeps its relative links, so every link
resolves in both places; the `docs_install_links` row checks the installed
form.

## Imported component documentation

`krc/docs/`, `krc/scripts/`, `krc/AGENTS.md`, `krc/AGENTS.local.md` and
`debugger/docs/` were imported with their components from the pre-merge
repositories. Most of that material remains as reference and history: its
paths, sibling checkouts and family-gate instructions describe the layout
before the merge, not this tree. The audit of the reviewed pre-merge gate
scripts and the states of the files named by T2/M-37 is
[`krc/scripts/README.md`](../krc/scripts/README.md). The current exceptions are
`krc/docs/KrcKrldUserGuide.md`, `debugger/docs/KRDbgUserGuide.md`,
`debugger/docs/dap.md` (the DAP endpoint) and the task owners those guides link
(`projects.md`, `settings.md`, `toolchain.md`, `register-promoted-locals.md`).
Where imported documents disagree with the root documents or the current
guides, the root documents win. Decisions about a removed machine (for example
the kr16 removal ADR under `krc/docs/decisions/`) stay here as the record of
that decision.
