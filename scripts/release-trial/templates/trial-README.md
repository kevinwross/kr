# `C:\kr` release-layout trial

This is the trial tree for the proposed `kr/` release layout, staged from the
repository at `@REVISION@`. It is not a finished release: see the trial notes
below. The source checkout's `build/release-trial/trial-report.md` is the full
report on the layout, the evidence and what remains.

## Layout

```text
kr/
  VERSION                 0.2.0 (trial)
  bin/                    host tools for this Windows x64 tree
  examples/               portable examples (flat) + target-specific subdirs
    pending/              candidates that are not yet portable
  runtime/                guest runtime sources: common/, kr32/, kr216/, kr232/
  kros/                   OS / kernel / BIOS sources and built images
  share/krc/sysroot/      krc's sysroot: headers + compiled runtime objects + prebuilt/
  share/krcm/             presenter font assets (KRC_PRESENTER_FONTS_DIR)
  sdk/                    host-facing include/ and lib/ CMake packages
  docs/                   copied release docs + dbg command design
```

`bin`, `share/krc/sysroot`, `share/krcm`, `sdk/include`, `sdk/lib` and `docs` come
from the Release install; `runtime/`, `kros/` and the example sources are staged
from the repository and patched only where the layout changes a relative include
(see `runtime/README.md`). The CMake packages sit under `sdk/` with `share/` one
level above; `krc-config.cmake` and `krcm-config.cmake` resolve `KRC_SYSROOT` and
`KRC_PRESENTER_FONTS_DIR` from the package prefix or its parent, so
`CMAKE_PREFIX_PATH=<root>\sdk` works from this layout.

## Examples

`examples/` holds the portable set: the original eleven plus the Batch 2
candidates `binarytree.c`, `strings.c`, `containers.cpp`, `virtual.cpp`,
`blackjack.cpp`, `tictactoe.cpp` and `startrek.cpp`. `startrek` is promoted with
the short `com 1 she 100 xxx` transcript that fits the default 30-row page; the
long 13-command transcript remains a KR216/KR232 display-page limit (G-234).
`examples/pending/` keeps the four still-blocked candidates; target-specific
sources live in `examples/kr32/` and `examples/kr232/`. `examples/README.md` has
the matrix, expected statuses and recipes; `examples/build/` is generated output
and is not part of the shipped tree.

## Runtime

`runtime/` holds the runtime sources; `runtime/build.ps1` rebuilds the prebuilt
objects in `share/krc/sysroot` from them, and the example recipes link those
objects. The generic toolchain build chain instead compiles the runtime source
copies kept in `share/krc/sysroot`; both paths are supported and record
release-root-relative debug paths (`runtime/...` for the prebuilt path,
`share/krc/sysroot/...` for the toolchain path). `runtime/README.md` states the
contract and the layout details.

## Source-level debugging

Run the VMs from this directory (or anywhere): the debugger detects the prefix
root from `bin/` plus `share/krc/sysroot/`, so recorded debug paths such as
`examples/helloworld.cpp`, `runtime/kr32/libc.c`, `share/krc/sysroot/...` and
`kros/kr232/kernel/kernel.s` resolve under this root.

```powershell
# Example: build and load the portable hello on KR32
$root = (Get-Location).Path
.\runtime\build.ps1
.\bin\krc.exe -c --target=kr32 --source-root=$root --sysroot="$root\share\krc\sysroot" `
  examples\helloworld.cpp -o examples\build\kr32\helloworld.kro
.\bin\krld.exe examples\build\kr32\helloworld.kro `
  share\krc\sysroot\kr32\lib\libkrcrt.kro `
  share\krc\sysroot\kr32\lib\display.kro share\krc\sysroot\kr32\lib\display_call.s `
  runtime\kr32\crt0.s runtime\kr32\fileio.s runtime\kr32\eh.s `
  -o examples\build\kr32\helloworld.kr32
.\bin\kr32.exe dbg examples\build\kr32\helloworld.kr32
```

See `examples/README.md` for all three targets and `runtime/README.md` for the
runtime contract and rebuild recipe.

## Trial notes

- The debugger root detection and DISPLAY-input parity are in the staged tools;
  every example image records release-root-relative paths. The KDBG audit and
  the example matrix results are in `build/release-trial/trial-report.md`.
- `kros/kr32/` is the complete KR32OS source tree with its images built by the
  staged `build.ps1`; `kros/kr232/` holds the minimal test kernel and its image;
  `kros/kr216/` is a placeholder. KR32OS kernel images carry `kros/kr32/...`
  debug paths, but the in-VM debugger's OS loader is retired, so live kernel
  stepping is only demonstrated for the KR232 test kernel. `bios.kr32` has no
  KDBG.
- KR32 stdio input reads the DISPLAY line editor, as KR216/KR232 do; the three
  games run from `--display-inputfile` and exit 0 on all three targets.
- Known display limit: startrek's long 13-command transcript scrolls off the
  default 30-row page on KR216/KR232 (G-234); the short `com 1 she 100 xxx`
  transcript is the portable check. KR216 `%f`/`%o`/`%X`/`%p` were unsupported
  at `234dd12` (`%.2f` printed literally, exit 0); the restaged runtime carries
  the G-235 fix, so `%f` prints real numbers (`examples/types.c`, `floats.c`).
- The release documentation set is in `docs/` (`KR32ProgrammersReference.md`,
  `KR232ProgrammersReference.md`, `KR216ProgrammersReference.md`,
  `KrcKrldUserGuide.md`, `KRDbgUserGuide.md`, `dbg-command.md`) and is wired into
  the release install list. The install step normalizes the flat docs tree's
  links and line endings; `stage.ps1` copies that installed `docs/` unchanged.
- `VERSION` is 0.2.0; the trial tree is staged by
  `scripts/release-trial/stage.ps1` from a Release install prefix (or an
  unpacked release archive) plus the repository sources.
