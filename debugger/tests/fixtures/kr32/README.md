# KR32 M3 fixture

`m3.kr32` is a deterministic KR32 executable built with `krc` and `krld` from
this tree. It carries a `.kdbg` section used by the krdbg KR32 adapter tests.

- Source: `m3.c`
- Runtime: `krc/targets/kr32/runtime/crt0.s`, plus `getchar.s` here; no libc is
  linked.
- Source path recorded in KDBG: `debugger/tests/fixtures/kr32/m3.c` (relative
  to the checkout root, the debugger's default source root)
- SHA-256: `C2271BCF8F31DA969C20CB19E92317977C9A54880C964DC219966BD747AADC6C`
- Rebuild command: `debugger/tests/fixtures/kr32/regenerate.ps1`

The fixture was regenerated on 2026-12-27 after RT-02 changed `crt0.s`
(`__krc_exit_now` added; the `CALL __krc_run_atexit` encoding changed), which
rebuilds the same source to the hash above and changes the `kr32-loaded` surface
golden accordingly.

The image is checked in. The script rebuilds it from the checkout root and
names the source relative to that root, so the recorded path resolves from a
checkout without `--source-root`. The rebuild links without `--gc-sections`, the
raw `krld` default: fixtures are the no-GC baseline, so the GC opt-out contract
does not change their bytes, and every link carries no implicit GC flag. KR32
emits each function in its own `.text.<symbol>` section, so the hand-written
`crt0.s`/`getchar.s` `.text` comes first at `0x10000` and the `m3.c` functions
follow in section-name order; the loaded byte total is unchanged, the image
bytes and the `kr32-loaded` surface hash are not.
`KRC`, `KRLD` and `KRC_SYSROOT` default to the Windows Debug component build;
set them for another build:

```powershell
$env:KRC = "build/windows-msvc-debug/krc/host/bin/Debug/krc.exe"
$env:KRLD = "build/windows-msvc-debug/krc/host/bin/Debug/krld.exe"
$env:KRC_SYSROOT = "build/windows-msvc-debug/krc/stage/sysroot"
./debugger/tests/fixtures/kr32/regenerate.ps1
```

`CheckFixtureDrift.cmake` rebuilds the image and compares it byte for byte, and
checks that every recorded source path resolves from the checkout root. It runs
anywhere CMake and the compiler do, and as the CTest row
`krdbg_kr32_fixtures_match_source` when the root build provides `krc` and
`krld`:

```powershell
cmake -DKRC="$env:KRC" -DKRLD="$env:KRLD" `
      -DSYSROOT="$env:KRC_SYSROOT" `
      -DFIXTURE_DIR="C:/Users/kevin/repos/kr/debugger/tests/fixtures/kr32" `
      -DWORK="build/kr32-fixture-drift" `
      -P debugger/tests/fixtures/kr32/CheckFixtureDrift.cmake
```
