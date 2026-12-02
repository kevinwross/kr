# 0077 — `-O2` is the default optimisation level

**Status:** accepted 2026-12-02 (owner decision).
**Relates to:** [ADR 0060](0060-o1-default.md) (superseded by this decision),
[ADR 0049](0049-register-allocation-wiring.md), [ADR 0069](0069-size-optimisation-tier.md).

## Context

ADR 0060 made `-O1` the default after the optimiser gate was met. Since then `-O2`
has been the level used by the most performance-sensitive work, and the debugger's
per-target table had to explain three different defaults (`-O1` for kr32/kr16,
`-O0` for kr216, `-O2` for kr232) that no longer reflect how the family is used.
The owner asked for one default level across all targets and for build scripts to
stop passing `-Ox` by hand unless a test is exercising the optimiser itself.

## Decision

- `krc`'s default optimisation level is **`-O2`** for every target. A build with no
  `-O` flag is byte-identical to one that names `-O2`; `krc_optimization_levels`
  asserts that identity, and `-O0`/`-O1` remain selectable levels.
- The debugger's host source build and `cc.optimization` resolve `-O2` for every
  target. The host leaves `-O2` off the `krc` command line because it is the
  default; a user or project may still pin `-O0`/`-O1` for promotion-sensitive
  debugging, and that lower level is passed through explicitly.
- Functional build scripts stop naming a level. Product/example builds
  (`kr32os`, `stng`) accept an override (`KR32OS_OPT`, `-DLEVEL=`) but otherwise
  let the compiler default apply. Diagnostics fixtures and rows that deliberately
  test a level (`krc_optimization_levels`, level-identity and debug-invariant
  fixtures, debugger stepping fixtures, the parity oracle) still name their level,
  because the level is the subject of that test.
- The frame-slot caveat is unchanged in substance: kr32 and kr16 promote locals at
  `-O2`, so a promotion-sensitive debugging session can still select `-O1`.

## Verification

`krc_optimization_levels` pins no-flag == `-O2`, `-O1`/`-O2` determinism, `-O0`
difference and `-Os` behaviour. `debugger` tests pin the `-O2` descriptor and
per-target resolution. The six gate configurations run every executed row at the
new default.
