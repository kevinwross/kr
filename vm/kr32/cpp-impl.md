# KR32 C++ toolchain implementation plan (M9)

This document is retired. It was the live tracker for the in-repo C++ front end
(M9.1-M9.10), which has been removed from this repository; guest C and C++ is
compiled by the installed krc toolchain.

The implementation record and the remaining C++ work are in KRCompiler:
`docs/implementation.md`, `docs/plan.md`, and `docs/cxx-front-end-gaps.md`. The
C++ corpus differences accepted as permanent are in
[docs/cxx-gap-signoff.md](docs/cxx-gap-signoff.md), and the toolchain move itself
is in [docs/adopt-krc-log.md](docs/adopt-krc-log.md).

What remains in this repository is the runtime contract the compiler targets:
the ISA ([docs/isa-v1.md](docs/isa-v1.md)), the container
([docs/container.md](docs/container.md)), the debug records
([docs/debug.md](docs/debug.md)), and the host services
([docs/host.md](docs/host.md)).
