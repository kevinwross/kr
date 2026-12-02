# Testing workflow

The suite has two layers. `kr32_tests` is one doctest executable registered with
CTest once per test source file, so `ctest -j` runs the independent suites in
parallel. The remaining rows drive the built `kr32` executable: the CLI, the
krc-built example images, the debugger, the DAP server, the OS boot, and the
platform-boundary and provenance checks.

## Focused loop

Build the test executable, then run only the file that changed:

```powershell
& $cmake --build --preset windows-msvc-debug --target kr32_tests
& $ctest --preset windows-msvc-debug -R unit_test_machine --output-on-failure
```

```bash
cmake --build --preset linux-gcc-debug -j8 --target kr32_tests
ctest --preset linux-gcc-debug -R unit_test_machine --output-on-failure
```

The doctest filter selects the cases compiled from that file:

```powershell
.\build\windows-msvc\tests\Debug\kr32_tests.exe --source-file="*test_machine.cpp"
```

A single case can be selected by name with `--test-case="*substring*"`. The
`check-unit` target runs every `unit`-labelled row; `check` runs the whole suite.

## Rows

| Row | What it covers |
| --- | --- |
| `unit_test_encoding`, `unit_test_golden_vectors` | The v1 encoder and decoder, and the encodings of [isa-v1.md](isa-v1.md) §12 |
| `unit_test_machine`, `unit_test_privilege` | Integer execution, flags, faults, exceptions, paging, and control registers |
| `unit_test_fp`, `unit_test_matrix` | Scalar FP and the tile unit |
| `unit_test_container` | `.kr32` write/read round-trip, CRC, and rejection of malformed images |
| `unit_test_terminal`, `unit_test_graphics` | Terminal grid/scroll/palette and the graphics-command device |
| `unit_test_guest_headers` | The guest headers under `include/kr32/` compile against the krc sysroot |
| `unit_test_embedded_os` | The embedded BIOS and kernel pair |
| `unit_test_ui` | The portable debugger: layout, stepping, panels, settings, keyboard routing |
| `cli_version`, `cli_help` | The version tuple and the command list |
| `run_c_*`, `run_cxx_*`, `build_c_*` | The krc-built example images run to their expected output |
| `debug_dump` | `kr32 debug` on a krc-built image |
| `host_smoke`, `dap_smoke` | Host file services and the DAP handshake |
| `run_os_embedded`, `run_os_fixture` | KR32OS boots from the embedded pair and from the build's own images |
| `ui_smoke`, `ui_headless*` | SDL dummy initialization and headless frames of an image, a C++ source, and the OS |
| `boundary_clean`, `boundary_bad` | `src/ui` includes no OS or SDL header |
| `provenance_matches_manifest` | Every checked-in third-party file matches `third_party/provenance.json` |
| `kr32_os_images_match_source` | Two OS builds from the same sources, and the embedded copy, are byte-identical |

The test images in `build/<preset>/test-images/` are built at build time by
`tools/krc_image` through the installed krc package; no test invokes a compiler
command. The OS images in `build/<preset>/os-images/` are built by the configure
for the same reason, so a test never builds KR32OS itself. Both are
per-host outputs, not fixtures.

## Full gate

```powershell
pwsh -File scripts/run-gate.ps1            # Windows
```

```bash
bash scripts/run-gate.sh                   # WSL / Linux
```

Each script asks the family doctor first, configures the tree when it has no
`build.ninja`, builds, and runs every CTest row. The job count is sized for the
host, and the rules differ by platform:

- Windows runs one job per logical processor, or `FAMILY_JOBS` when the family
  gate divided the machine.
- Linux x86_64 is capped at eight jobs because GCC 15 in the WSL image
  intermittently crashes under a wider parallel build; ARM64 uses the processor
  count.
- The sanitizer preset is capped at four jobs on both platforms: it is CPU-bound
  and its per-test watchdog is 600 s.

Both scripts print the architecture, processor count, and job count before they
start. A preset's own `execution.jobs` is only the fallback for a bare
`ctest --preset`.

`linux-sanitize` configures with `KR32_BUILD_UI=OFF` and
`KR32_SANITIZE=ON`, so SDL2 is not needed and ASan/UBSan cover the machine, the
container, the host services, the disassembler, the debugger, and the CLI:

```bash
cmake --preset linux-sanitize -DCMAKE_PREFIX_PATH=<krc install>
cmake --build --preset linux-sanitize
ctest --preset linux-sanitize
```

A gate that starts from a `/mnt/c` path re-executes in `~/mirrors/<repo>`; see
the README.

## Adding a test

Add `tests/unit/test_<area>.cpp` to `KR32_TEST_SOURCES` in
`tests/CMakeLists.txt`. The per-file loop registers `unit_test_<area>`
automatically. Keep each file's runtime near a minute; split a long suite into
numbered files rather than raising the watchdog.

An integration row is an `add_test` in the same file that invokes
`$<TARGET_FILE:kr32>` or a CMake script under `cmake/`. Name it after the
behaviour it checks, give it a `LABELS` value when `-L` filtering helps, and
prefer a `PASS_REGULAR_EXPRESSION` on guest output over an exact transcript.
