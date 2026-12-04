# Host toolchain

The host runs the installed KRCompiler package; it never links the compiler and
never reads a KRCompiler build tree.

## Targets

krdbg loads three image formats, and its source builds through `krc`/`krld` cover
the same three. kr16 is out of scope for this tree, and kr64 has a compiler
profile but no code generator, so neither is a loadable or buildable target:
krdbg's target table is the compiler's runnable profiles (`krc::target`).

| Target | Image | Source build in krdbg |
|---|---|---|
| KR32 | `.kr32` | yes |
| KR216 | `.kr216` | yes — the staged kr216 runtime is compiled and linked |
| KR232 | `.kr232` | yes |

The matching adapter is built by the VM component (`vm/kr32`, `vm/kr216`,
`vm/kr232`); the debugger CMake sets its `KRDBG_HAVE_KR*` switch from the
`krdbg_kr*` targets that exist in the configure. A debugger-only configure
without the VM components builds the fake-target harness and no adapter.

The image fixtures under `tests/fixtures/<vm>/` are checked in. Rebuild them
with the `regenerate.ps1` or `regenerate.py` in that directory when their source
changes; each directory's README names the inputs.

## Pin

KRCompiler `402cfaf` (item 4.14) installs:

```text
<prefix>/bin/krc
<prefix>/bin/krld
<prefix>/share/krc/sysroot/kr32/lib/{crt0.s,fileio.s,eh.s,libkrcrt.kro}
<prefix>/share/krc/sysroot/kr216/lib/{crt0.s,syscalls.s,eh.s,libc.c,display.c}
<prefix>/share/krc/sysroot/kr232/lib/{crt0.s,...}
```

Pass the installed prefix with `--toolchain <prefix>` or set
`KRDBG_KRC_PREFIX`. `krdbg_host` validates `bin/krc`, `bin/krld` and the sysroot
before running either tool.

Configuring krdbg itself needs the package: pass `-DCMAKE_PREFIX_PATH=<prefix>`
to the configure step. `scripts/gate-windows.ps1` resolves that prefix from
`KRG_PREFIX`, `KRG_KRC` or `../build/family-prefix` and passes it; on Linux the
package must already be discoverable by CMake. The vendored KDBG copy under
`third_party/krc-debug/` supplies decoder source and the parity test; it does not
remove the `krc-debug`/`krc-toolchain` package requirement.

## Host commands

```sh
# build and load a C, C++ or assembly source
krdbg_demo --headless --load source.cpp --target kr32 \
    --toolchain build/m5-toolchain
krdbg_demo --headless --load source.c --target kr216 \
    --toolchain build/m5-toolchain
krdbg_demo --headless --load source.c --target kr232 \
    --toolchain build/m5-toolchain

# load an existing image directly
krdbg_demo --headless --load image.kr32 --source-root .
krdbg_demo --headless --load image.kr216
krdbg_demo --headless --load image.kr232

# rebuild a source-origin program (RESET)
krdbg_demo --headless --load source.c --target kr232 \
    --toolchain build/m5-toolchain --reset

# load the embedded KR32OS pair
krdbg_demo --headless --kernel
```

`--source-root` names the directory used to resolve KDBG source paths; the
default is the process working directory. Paths are normalized to `/` before
resolution.

## Load dialog filters

The LOAD button opens the platform picker with these filters, in order:

1. the active model's image type (`.kr216` in a kr216 session, `.kr32` in
   kr32, `.kr232` in kr232); with no active target, all machine images;
2. `Source and assembly files` — `.c`, `.cc`, `.cpp`, `.cxx` and `.s`;
3. `All machine images` — `.kr32`, `.kr216`, `.kr232` and `.bin`;
4. `All files`.

The active model filter is selected by default, so a kr232 session starts on
its own image type while C, C++ and assembly sources remain one choice away.
Linux uses the same filter order through `zenity` (with a `kdialog` fallback).

## Build recipes

- KR32 C/C++: `krc --target=kr32 --sysroot=<prefix>/share/krc/sysroot -O0 -c
  <source> -o <object>`, then `krld <object> <sysroot>/kr32/lib/crt0.s
  <sysroot>/kr32/lib/fileio.s <sysroot>/kr32/lib/eh.s
  <sysroot>/kr32/lib/libkrcrt.kro -o <image> --base=0x10000 --entry=_start
  --source-root=<root>`.
- KR32 assembly: the same `krld` link with the `.s` input instead of an object.
- KR232 C/C++: compile the source and the installed `kr232/lib/crt0.s` to KRO
  objects, then link every `.kro` in `kr232/lib` with `krld -o <image>.kr232
  --entry=_start`. A kr232 container records its own base, so the link takes no
  `--base`.
- KR216 C/C++: compile the source, compile the staged runtime
  (`kr216/lib/{crt0.s,syscalls.s,eh.s,libc.c,display.c}`), then link the objects
  with `krld -o <image>.kr216 --entry=_start` and no explicit `--target`. The
  host build chain drives this; a prebuilt image still loads directly.

The external settings contract is `krdbg_settings --describe-settings` and
`krdbg_settings --settings <file.json>`.
