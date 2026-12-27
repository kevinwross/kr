# kr216 fixtures

Six checked-in `K216` containers exercise the kr216 adapter. They are built by
`regenerate.ps1` from the in-tree kr216 runtime and this repository's sources,
not hand-made:

| Fixture | Used for |
|---|---|
| `loaded.kr216` | layout, memory regions, register/memory round-trips, variable-length disassembly, step/run/reset and the loaded state |
| `session.kr216` | file-scope globals and an aggregate, a three-frame ENTER chain with frame-relative locals, a never-read parameter whose store-only alloca is coalesced onto its ABI home, a never-read local whose store-only alloca is coalesced onto its call result's slot, console output and input, and an exit status of 7 |
| `session_o1.kr216` | the same program at `-O1`, where frame arithmetic is folded into direct `[SP+N]` loads/stores and `LEA` and the store-only SSA locals coalesce onto their value slots; the frame-label tests use it to cover the folded operands and the slots that become labelable, and the coalesced never-read local test reads `outer.status` through its call-result home |
| `symbols_cpp.kr216` | a class member function's `this` and its locals, and a member global's type record |
| `symbols_asm.kr216` | a hand-written `_start` (no KDBG records) calling a C helper with source lines and a parameter |
| `display.kr216` | DISPLAY stdio and input: display_puts writes the shared text display, display_read_line reads a host-edited line, the key and click queues are polled, and a marker proves COM stays the debug serial |

`host_build.c` is a source file compiled at test time by
`tests/test_host_build.cpp`; it is not a fixture container.

The sources live in `src/` and the assertions are in
`tests/test_kr216_adapter.cpp` and `tests/test_kr216_scenarios.cpp`. The minimal
images link `crt0`, the no-op `__krc_run_atexit` hook crt0 calls
(`src/atexit_stub.s`, since these fixtures link no libc), the runtime's write
trampoline and a fixture-only read trampoline (`src/console_read.s`); no libc,
0.8-4 KB. `display.kr216` links the fixture-side display wrappers
`src/display_abi.c`, the SYS trampolines and the same atexit stub: no libc and
no sysroot headers, so its bytes are reproducible on Windows and Linux.
The C/C++ fixtures are compiled `-O0` so a named local is in its frame slot at
every source line; `session_o1.kr216` is the deliberate `-O1` case. `-O2` is not
a supported debug level until the kr216 producer emits register locations.

The C source in the assembly fixture is what gives that image its source lines:
the kr216 assembler emits no KDBG records for `.s` text (the kr216 producer is a
C/C++ backend), so a `.s`-only image has physical disassembly but no line table.
That limit is stated in `docs/debugging-kr216.md` as well.

`session.kr216`, `session_o1.kr216` and `symbols_cpp.kr216` carry the resolution
identity rule: external functions name their symbol in `V`/`W`/`K`, while weak
C++ members and internal statics use the per-object debug id; `F` keeps the
display name, and `K.name` is the display name for internal/weak definitions and
the symbol for external ones. In particular the wrapper `main` and user `main` display
as two `main` rows with identities `main` and `__krc_user_main`; the krdbg
adapter test `kr216_adapter_distinguishes_wrapper_and_user_main` pins that.
The other fixtures have no wrapper, weak method or internal static with
variables, so their bytes did not change. Fixture links omit `--gc-sections`, so
the GC debug trim does not touch them.

Fixture links are the no-GC baseline: `regenerate.ps1` and `CheckFixtureDrift.cmake`
invoke `krld` without `--gc-sections` (the raw default), so the GC opt-out
contract does not change their bytes. Each compile names an explicit `-O0`/`-O1`
level and a checkout-relative source path, which keeps regeneration byte-stable
across hosts.

## Regenerate

From the repository root, with `krc` and `krld` from the matching tree revision.
`KRC` and `KRLD` default to the Windows Debug component build; the runtime
sources default to this tree's `krc/targets/kr216`, and `KRCOMPILER_SOURCE`
overrides that root if needed:

```powershell
$env:KRC = "build/windows-msvc-debug/krc/host/bin/Debug/krc.exe"
$env:KRLD = "build/windows-msvc-debug/krc/host/bin/Debug/krld.exe"
./debugger/tests/fixtures/kr216/regenerate.ps1
```

The script writes the containers here with forward-slash source paths relative
to the repository root, so a Windows build and a Linux build record the same
paths. The debugger's default source root is the checkout root, so a fixture's
source pane resolves with no `--source-root`. `CheckFixtureDrift.cmake` rebuilds
them and compares the result byte for byte; it runs anywhere CMake and the
compiler do:

```powershell
cmake -DKRC="$env:KRC" -DKRLD="$env:KRLD" `
      -DSOURCES="C:/Users/kevin/repos/kr/krc" `
      -DFIXTURE_DIR="C:/Users/kevin/repos/kr/debugger/tests/fixtures/kr216" `
      -DWORK="build/kr216-drift" `
      -P debugger/tests/fixtures/kr216/CheckFixtureDrift.cmake
```

The same check is a CTest row when `KRDBG_KR216_KRC` and `KRDBG_KR216_KRLD` name
the tools at configure time:

```powershell
cmake -S . -B build/kr216-check -G Ninja `
      -DKRDBG_KR216_ADAPTER=ON -DKRDBG_KR216_ROOT=../kr216 `
      -DCMAKE_PREFIX_PATH=../build/family-prefix `
      -DKRDBG_KR216_KRC="$env:KRC" -DKRDBG_KR216_KRLD="$env:KRLD"
ctest --test-dir build/kr216-check -R kr216 --output-on-failure
```

A change to a fixture source, or a compiler revision that changes the emitted
debug records, means: rebuild the prefix, run `regenerate.ps1` here, run the
drift check, and update any test expectation the new image changes.
