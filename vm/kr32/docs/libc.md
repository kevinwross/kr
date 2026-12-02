# Guest C runtime and libc

This document is retired. The guest C runtime and libc are part of the installed
`krc-toolchain` package, not of this repository: `printf`, `malloc`, the string
and memory routines, the startup code, the exception runtime, and the C and C++
headers all ship in the krc sysroot and KR32 runtime directory that the configure
finds through `KRC_SYSROOT` and `KRC_KR32_RUNTIME_DIR`.

The user manual for those headers and functions is KRCompiler
`docs/krc-user-manual.md`.

What this repository still owns is the small set of **guest device headers** that
describe KR32 hardware to a program:

| Header | Device |
| --- | --- |
| `include/kr32/cons.h` | host terminal (page 8) |
| `include/kr32/fb.h` | framebuffer control and surfaces |
| `include/kr32/gfx.h` | graphics command device (page 9) |
| `include/kr32/input.h` | keyboard |
| `include/kr32/sys.h` | host syscall vectors |
| `include/kr32/matrix.hpp`, `include/kr32/thread.hpp` | the tile unit and the thread ABI |

Their contracts are owned by [devices.md](devices.md),
[terminal.md](terminal.md), [graphics.md](graphics.md), and
[host.md](host.md).
