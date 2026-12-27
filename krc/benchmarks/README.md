# Benchmarks — imported pre-merge measurements

`size.tsv` and `ticks.tsv` are the pre-merge compiler's measurement tables,
captured with `MeasureSize.cmake` / `MeasureTicks.cmake` and
`programs/bench.c`. They are retained as measured history, not as current
target-support claims:

- The tables include **KR16** rows. KR16 was removed from the merged tree by
  [ADR 0076](../docs/decisions/0076-remove-kr16-target.md); those rows are
  pre-removal data and cannot be reproduced by the current compiler.
- The merged tree has three code-generation targets (KR32, KR216, KR232); no
  script in the root `scripts/` directory reads these tables for a gate.
- The current checked code-size measurement and audit source set are in the
  root [`docs/code-size.md`](../../docs/code-size.md) and
  [`scripts/measure-code-size.py`](../../scripts/measure-code-size.py).

Do not delete the KR16 rows to make the tables look current: they are part of
the v1.0 record. New measurements should go under a new table or the current
code-size/allocator scripts, with the target set stated explicitly.
