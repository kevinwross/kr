# KR232 fixtures

Twelve checked-in containers exercise the kr232 adapter and its debug symbols.
They are built by `regenerate.ps1` from KRCompiler, kr232 and this repository's
sources, not hand-made:

| Fixture | Used for |
|---|---|
| `loaded.kr232` | layout, memory regions and the loaded-state golden |
| `nested_frames.kr232` | two-frame unwind and a frame-relative local |
| `session.kr232` | display output and a committed framebuffer |
| `kernel.kr232` | the kernel the adapter runs a user program under |
| `userprint.kr232` | a user program that prints through the kernel and exits 3 |
| `aggregate.kr232` | an array of structs and a scalar global for member expansion |
| `symbols_cpp.kr232` | single-file C++ symbol fixture: params/locals with kinds, struct and array aggregates, `this`, external and file-scope `static` globals, a `static` function |
| `symbols_pair.kr232` | two-unit C++ symbol fixture: cross-unit call and global, a `static` function and a `static` global per unit |
| `symbols_asm.kr232` | hand-written assembly: physical source lines, `.globl` function with an ENTER frame chain, `.globl` data objects, `.debug_var` local, one `.debug_line`-mapped block |
| `symbols_include.kr232` | startrekng-shaped include-heavy C++: header-defined classes, members and `this` |
| `promoted_o1.kr232` | `-O1` home-slot guarantee: a promotion-shaped local listed across its live range, an address-taken local, and a caller-frame read |
| `display.kr232` | DISPLAY stdio and input: SYS 1 writes the terminal page, SYS 2 reads a host-edited line, and a console-page marker proves COM stays the debug serial |

`display.kr232` links fixture-only SYS trampolines (`display_io.s`) rather than the full C runtime, so it stays small and so the image carries no host-specific sysroot path.

The symbol fixtures' sources live in `debugger/tests/fixtures/kr232/src/` and
their assertions are in `tests/test_kr232_symbols.cpp`. Each image links `crt0`
only (no libc), so the symbol images are 2-24 KB. The symbol fixtures are
compiled `-O0` for deterministic stepping except `promoted_o1.kr232`, which is
`-O1`; The fixtures pin `-O0`/`-O1` explicitly; `krc`'s default is `-O2`.

Fixture links are the no-GC baseline: `regenerate.ps1` and `CheckFixtureDrift.cmake`
invoke `krld` without `--gc-sections` (the raw default), so the GC opt-out
contract does not change their bytes. The external stng pilot likewise links
without GC, while the native stng row sets `gc_sections=false` so both paths keep
the same eleven program sources; the project builder's default-on GC path is
covered by its own unit tests.

`host_build.c`, `host_build_malloc.c` and `host_build_putchar.c` are source files
compiled at test time by `tests/test_host_build.cpp`; they are not fixture
containers.

## Regenerate

From the repository root, with `krc` and `krld` from the matching tree revision.
`KRC`, `KRLD` and `KRC_SYSROOT` default to the Windows Debug component build;
the runtime and kernel sources come from this tree's `krc/` and `vm/kr232/`:

```powershell
$env:KRC = "build/windows-msvc-debug/krc/host/bin/Debug/krc.exe"
$env:KRLD = "build/windows-msvc-debug/krc/host/bin/Debug/krld.exe"
$env:KRC_SYSROOT = "build/windows-msvc-debug/krc/stage/sysroot"
./debugger/tests/fixtures/kr232/regenerate.ps1
```

Every compile runs from the checkout root and names the source relative to it,
so a Windows build and a Linux build record the same forward-slash paths, and a
recorded path resolves from the checkout root (the debugger's default source
root) without `--source-root`. `CheckFixtureDrift.cmake` rebuilds the images,
compares them byte for byte, and checks that every recorded source path resolves
from the checkout root. It runs anywhere CMake and the compiler do, and as the
CTest row `krdbg_kr232_fixtures_match_source` when the root build provides
`krc` and `krld`:

```powershell
cmake -DKRC="$env:KRC" -DKRLD="$env:KRLD" `
      -DSYSROOT="$env:KRC_SYSROOT" `
      -DFIXTURE_DIR="C:/Users/kevin/repos/kr/debugger/tests/fixtures/kr232" `
      -DWORK="build/kr232-fixture-drift" `
      -P debugger/tests/fixtures/kr232/CheckFixtureDrift.cmake
```

On WSL the same check runs from the ext4 mirror (never from `/mnt/c`) with the
mirror's krc/krld, and the adapter build runs the tests:

```sh
sh ../krcompiler/scripts/kr-mirror.sh kr
cd ~/mirrors/kr
ctest --test-dir build/team-tooling-batch -R "kr232_symbols|fixtures_match_source" \
      --output-on-failure
```

A change to a fixture source, or a compiler revision that changes the emitted
debug records, means: rebuild the tools, run `regenerate.ps1` here, run the
drift check, and re-record any rendered golden the new image changes. The
`krdbg_kr232_startrekng_golden` hash is per host toolchain because that image is
built by `scripts/build-startrekng-kr232.ps1`, not committed; re-record both
platforms' values when the compiler changes.
