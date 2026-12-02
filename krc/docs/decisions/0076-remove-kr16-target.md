# ADR 0076 — Remove the kr16 VM target

Status: accepted (2026-12-01, migration decision Q4/Q5 in `migration.md`)

## Context

The merged tree covers kr32, kr216 and kr232 only. kr16 keeps its own repository and is
neither imported, built nor released from here (`migration.md` §2). The compiler still
carries the full kr16 target: a 16-bit profile, a backend, assembler, encoder, object
writer, image writer, a `targets/kr16` runtime, `sysroot/kr16`, its fixtures and six unit
test files. Keeping them would mean maintaining a target nothing can run.

Two constraints make this a boundary change rather than a delete:

- `krc::toolchain`'s public `Target` enum and the drivers' container/KDBG target ids are
  positional: 1 = KR32, 2 = KR16, 3 = KR64, 4 = KR216, 5 = KR232. Ids 3-5 are serialized in
  images and symbol records for the surviving targets.
- The surface-1 vmcli schema (`include/krc/vmcli/spec.h`, frozen as
  `tests/fixtures/vmcli/surface1.json`) names kr16 among its values. Surface 2 replaces that
  schema in P2; until then the golden is one of the frozen parity entries.

## Decision

1. **Delete the target**: `TargetId::Kr16`, its profile, `src/backend/kr16_*`,
   `src/asm/kr16_*`, `src/linker/kr16_image.*`, the kr16-only cmake helpers,
   `targets/kr16`, `sysroot/kr16`, the kr16 fixtures and unit tests, and the rows that
   compile or run for kr16. The kr16 rows disappear with it, and P1 measured the
   result: **1010 rows with the VM overrides** (752 when no VM binaries are found).
2. **Keep the serialized ids stable for the survivors.** KR32, KR64, KR216 and KR232 keep
   ids 1, 3, 4 and 5. The enum shrinks; the id mapping stays explicit. No surviving target's
   images, objects or KDBG records change a byte.
3. **The surface-1 schema stays frozen.** `surface1.json` is not edited and kr16 remains a
   recognized spelling in the schema until surface 2 lands in P2. The driver rejects it with
   a diagnostic that names the removal ("kr16 is not a target in this toolchain") rather than
   a generic parse error. `--dump-schema` output is unchanged in P1.
4. **KR64 stays a descriptor-only profile** with no runnable image, as today.
5. **Documentation is history, not deletees.** `docs/targets/kr16.md`, `docs/abi-kr16.md` and
   the kr16 ADRs stay as historical reference; the user manual lists kr32, kr216 and kr232 as
   the runnable targets.
6. **Parity records the removal.** The kr16 corpus entries (fixtures, listing golden,
   runtime sources) are listed in the parity allowlist as intended deletions; the frozen
   manifest `p0/parity-corpus.tsv` is a record of the old trees and is never edited.

## Consequences

- The compiler's Windows Debug suite measured **1010 rows** after the removal (752 without
  VM binaries), down from 1256; the Linux row count is re-measured by the gate rather than
  assumed (the arithmetic estimate is ~644, since Linux registered 890 before).
- No surviving target's ABI, object format, symbol format or image container changes, so the
  boundary matrix should show no byte difference outside kr16's own artifacts.
- `krc --list-targets` names three runnable targets and kr64's profile-only status is
  unchanged.

## Rejected alternatives

- **Keep the backend as dead code.** It would keep compiling and testing kr16 output that
  nothing can run, and keeps the runtime/sysroot/fixture surface alive.
- **Renumber the surviving targets.** It would rewrite serialized ids for kr32, kr216 and
  kr232, breaking the parity oracle and every existing image, for no benefit.
- **Remove kr16 from the surface-1 schema now.** It would change a frozen golden outside the
  phase that replaces the schema, destroying the P1 comparison base.
