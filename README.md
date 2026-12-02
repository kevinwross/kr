# kr

One repository for the KR teaching machines — **kr32**, **kr232** and **kr216** — together
with their compiler (`krc`, `krld`), the shared host layer (`krcm`) and the debugger
(`krdbg`).

**Status:** P1 is complete (compiler, host layer and the top-level build in place; Windows
Debug, Windows Release and Linux from the mirror are green, the two packages install and a
separate consumer builds, and compiler parity is byte-identical). P2 has started with kr232
imported under `vm/kr232`. The five existing repositories remain the authoritative trees
until their phase replaces them.

**kr16 is out of scope.** It keeps its own repository and is not imported, built or released
from this tree. The compiler's kr16 target support is removed with it.

## Documents

| Document | Purpose |
|---|---|
| [migration.md](migration.md) | the plan: scope, target tree, build topology, agent concurrency, import plan, phases, risks, decisions |
| [cli-contract.md](cli-contract.md) | surface 2: commands, option table, exit policy, and the `krcm::app` driver |
| [gaps.md](gaps.md) | the living gap register and worklist |
| [p0-checklist.md](p0-checklist.md) | P0's execution checklist: measurements, licence, corpus, doctor baseline |
| [p0/](p0/) | P0 working papers — doctor baseline and the parity-corpus manifest |

## Ground rules

- The old repositories (`krcompiler`, `kr32`, `kr216`, `kr232`, `krdbg`) are read-only for
  sources: no tracked file is edited, added, deleted or committed there. Their gates may
  regenerate ignored build output.
- Linux builds run from the ext4 mirror (`~/mirrors/<repo>`), never from `/mnt/c`.
- Inner loop: Windows x64 Debug. Batch gate: Windows Debug + WSL. Milestone: Release,
  sanitize, and ARM64 when it is unsuspended.
