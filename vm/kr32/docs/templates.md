# C++ templates

This document is retired. C++ template support is implemented by the krc C++
front end, which lives in KRCompiler; the surface it accepts is documented there
(KRCompiler `docs/plan.md` and `docs/implementation.md`, with the known gaps in
`docs/cxx-front-end-gaps.md`).

This repository consumes the result: it loads the `.kr32` image that `krc` and
`krld` produce, runs it, and reads the debug records. A template limitation is a
KRCompiler issue, not a KR32 issue, unless the debugger displays the resulting
debug records incorrectly, which is [debug.md](debug.md)'s subject.
