# stng

A multi-file object-oriented Star Trek for the KR232 virtual machine. It is
compiled by `krc` and linked by `krld`; `build.cmake` is the build entry point,
the same shape as `cmake/BuildAndRunStartrekng.cmake` in the compiler tree.

## Layout

| File | Role |
|---|---|
| `game.cpp`, `game.h` | Turn order, navigation, combat and the command loop |
| `galaxy.cpp`, `galaxy.h` | The 8x8 galaxy and its quadrants |
| `quadrant.cpp`, `quadrant.h` | Objects inside one quadrant |
| `ship.cpp`, `ship.h` | The Enterprise, its devices and repairs |
| `klingon.cpp`, `klingon.h` | Klingon ships |
| `device.cpp`, `device.h` | Device state and damage |
| `library_computer.cpp`, `library_computer.h` | The library-computer reports |
| `random.cpp`, `random.h` | The deterministic random source |
| `display.h`, `input.h` | Abstract console interfaces |
| `kr232_display.cpp`, `kr232_display.h` | The display implementation over `krcm::display` and `<kr232/cons.h>` |
| `kr232_input.cpp`, `kr232_input.h` | Line input over `fgets` |
| `main.cpp` | Entry point: constructs the display, input, random and game |

## Build

From the kr232 repository root:

```powershell
cmake -DKRC=..\krcompiler\build\windows-msvc-debug\host\bin\Debug\krc.exe `
      -DKRLD=..\krcompiler\build\windows-msvc-debug\host\bin\Debug\krld.exe `
      -P examples\stng\build.cmake
```

The script compiles the eleven game units and the runtime pieces `stng` needs
(`crt0.s`, `fileio_full.s`, `libc_full.c`, `cons.c`, `display.c`,
`display_call.s`), all with `--target=kr232 --far-calls`, then links:

```
krld --entry=_start --base=0x200 crt0.o <runtime objects> <game objects> -o build/stng.kr232
```

Every unit needs `--far-calls`: `game.cpp`'s text is beyond the 16-bit branch
range, and without the flag `krld` refuses with *"a call or branch this far from
its target needs --far-calls"*. The runtime is compiled here rather than taken
from the sysroot because the game uses the console, display and file layers.

The native project build (`startrekng.kr232proj`, `krdbg` project builder) is a
single-target v2 `kr232` document describing the same recipe: the eleven program
units compiled far, the catalog's default `standard` runtime and library
packages, `--entry=_start --base=0x200`, `-O2`, no listings and no kernel. The
catalog's `full` runtime item is the `standard` item's fallback: stng needs
libc/stdio, so the first link misses symbols and the builder retries with the
full runtime units `crt0.s`, `libc_full.c`, `fileio_full.s` and `eh.s` compiled
wide from `krc/targets/kr232/runtime`. That retry no longer links the prebuilt
`kr232/lib/debug-runtime/far` package objects. The native builder uses the kr232
default `--gc-sections`; the external `build.cmake` recipe links without GC. The
debugger rows `kr232_scenario_stng_project` (external `build.cmake`) and
`kr232_scenario_stng_native_project` (native builder) exercise both paths; CTest
runs them as `krdbg_kr232_stng_external` and `krdbg_kr232_stng_native` against a
throwaway prefix assembled from the build tree, with the target catalog staged
under `share/krc/targets`.

Optional variables:

| Variable | Meaning |
|---|---|
| `WORK` | Output directory, default `examples/stng/build` |
| `LEVEL` | Optimisation level for every compile, for example `-O2` |
| `RUNTIME_DIR` | Guest runtime sources, default `../../../../krc/targets/kr232/runtime` |
| `VM`, `INPUT_FILE`, `MAX_STEPS` | Also run the image with the given stdin script |

## Run

```powershell
cmake -DKRC=... -DKRLD=... `
      -DVM=build\windows-msvc\kr232.exe `
      -DINPUT_FILE=script.txt -DMAX_STEPS=200000000 `
      -P examples\stng\build.cmake
```

The VM is started with `--max-steps`, `--console` and `--display=null` (presentation
is on by default, so a scripted run opts out of the window), and its exit status is
the script's. Without `INPUT_FILE` the image is built but not run.

## Status

The eighteen objects compile and the image links (about 3.66 MB). It now
constructs its objects and runs roughly 140,000 instructions before trapping at
address `0x00000000`, so the run path is still opt-in. Two compiler defects that
had blocked it are fixed in the compiler working tree: an in-class constructor
declaration lost its parameter types (the call became aggregate initialization,
so no constructor ran), and the KR232 backend sized `double` fields at 4-byte
alignment while IRGen writes them at 8 (a `Ship` constructor then overwrote the
adjacent display object's vptr). The remaining fault is deeper in the game and
is not yet diagnosed.

`WORK` defaults to `build/`; the `.kro` and `.o` files there are outputs and do
not belong in the source tree.
