# KR32 C++ toolchain (M9) plan

This document is retired. It recorded the design of the C++ front end that was
approved on 2026-11-02 and implemented inside this repository during M9. That
compiler was later removed: guest C and C++ is compiled by the installed krc
toolchain, and the krc adoption is recorded in
[adopt-krc-log.md](adopt-krc-log.md) and
[release-note-0.3.0.md](release-note-0.3.0.md).

The C++ design, language surface, ABI, and remaining work now live in
KRCompiler: `docs/plan.md`, `docs/implementation.md`, `docs/abi.md`, and
`docs/cxx-front-end-gaps.md`.

This repository retains the machine side the plan assumed: the calling
convention and frame shape a debugger unwinds are documented in
[KR32ProgrammersReference.md](KR32ProgrammersReference.md) §9, and the debug
records the compiler emits are [debug.md](debug.md)'s subject.
