# Compiler optimizations

This document is retired. Optimization passes belong to the krc compiler and are
documented in KRCompiler (`docs/optimize.md` and `docs/optimize-review.md`); the
`-O0`/`-O1` command-line switch is described in
KRCompiler `docs/krc-user-manual.md`.

The one KR32-side consequence is that an optimized image has fewer source-line
records per statement and may hold a local in a register instead of its frame
slot. [debug.md](debug.md) documents the `P` record the debugger reads for that
case.
