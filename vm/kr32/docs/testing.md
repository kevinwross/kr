# Testing workflow

The suite has two layers. `kr32_tests` is one doctest executable registered with
CTest once per test source file, so `ctest -j` runs the independent suites in
parallel. The remaining rows drive the built `kr32` executable: the CLI and the
surface-2 application, the krc-built example images, the in-VM debugger, the OS
boot, presentation and keyboard input, and the OS-image reproducibility checks.

## Focused loop

Build the test executable, then run only the row that changed:

```powershell
& $cmake --build --preset windows-msvc-debug -j 30 --target kr32_tests
& $ctest --preset windows-msvc-debug -R kr32_unit_test_machine --output-on-failure
```

```bash
cmake --build --preset linux-gcc-debug -j 8 --target kr32_tests
ctest --preset linux-gcc-debug -R kr32_unit_test_machine --output-on-failure
```

The doctest filter selects the cases compiled from that file:

```powershell
.\build\windows-msvc-debug\vm\kr32\tests\Debug\kr32_tests.exe --source-file="*test_machine.cpp"
```

A single case can be selected by name with `--test-case="*substring*"`. The
unit rows carry CTest's `unit` label, so `ctest -L unit` runs every one of them.

## Rows

| Row | What it covers |
| --- | --- |
| `kr32_unit_test_encoding`, `kr32_unit_test_golden_vectors` | The v1 encoder and decoder, and the encodings of [isa-v1.md](isa-v1.md) §12 |
| `kr32_unit_test_machine`, `kr32_unit_test_privilege` | Integer execution, flags, faults, exceptions, paging, and control registers |
| `kr32_unit_test_fp`, `kr32_unit_test_matrix` | Scalar FP and the tile unit |
| `kr32_unit_test_container` | `.kr32` write/read round-trip, CRC, and rejection of malformed images |
| `kr32_unit_test_terminal`, `kr32_unit_test_graphics` | Terminal grid/scroll/palette and the graphics-command device |
| `kr32_unit_test_bulk_memory` | The host-serviced bulk memory calls and their range validation (G-218) |
| `kr32_unit_test_text_display`, `kr32_unit_test_adapter_display` | The common display device (SYS 60) through the machine, and through the `kr32 dbg` adapter: DISPLAY view, output, bad block/range/unknown statuses, and line/key input |
| `kr32_unit_test_guest_headers` | The guest headers under `include/kr32/` compile against the krc sysroot |
| `kr32_unit_test_embedded_os` | The embedded BIOS and kernel pair |
| `kr32_unit_test_version` | The version tuple agrees with [isa-v1.md](isa-v1.md)'s frozen status line |
| `kr32_unit_test_fault_report` | Fault symbols parse and label a listing |
| `kr32_keyboard_encoding` | The text-to-event keyboard convention (G-020) |
| `kr32_keyboard_input`, `kr32_keyboard_input_file` | The two `--keyboard-input*` spellings reach the engine |
| `kr32_version`, `kr32_help`, `kr32_help_command`, `kr32_dump_schema` | The version string, the command list, per-command help, and the surface-2 schema dump |
| `kr32_run_c_*`, `kr32_build_c_*`, `kr32_run_cxx_*` | The krc-built example images run to their expected output |
| `kr32_run_c_hello_zero_budget` | A zero step budget halts the hello image |
| `kr32_display_screenshot`, `kr32_dump_frame_hash`, `kr32_display_window_smoke` | Presentation (G-002): the guest frame is presented, written as PPM, and hashed |
| `kr32_display_device`, `kr32_display_line_editor`, `kr32_display_input_keys` | The common display ABI (G-023) under `kr32 vm`: commands and statuses, scripted line editor, and raw keys, read back with `--dump display` |
| `kr32_os_display_syscall`, `kr32_os_display_screen` | The common display ABI from KR32OS user mode through kernel vector 79: the program's status marker and the rendered screen |
| `kr32_trap_*` | Fault reports: the access shape, the labelled instruction, the caller chain, and the frameless scan |
| `kr32_dbg_headless_image`, `kr32_dbg_headless_os` | The in-VM debugger surface in headless mode |
| `kr32_app` | The surface-2 application: every declared option is consumed and each command runs in process |
| `kr32_unknown_option`, `kr32_na_option`, `kr32_missing_image` | The CLI rejection shapes |
| `kr32_vm_disassembly`, `kr32_dis_command`, `kr32_size_command` | `vm --dump disassembly`, `dis`, and `size` |
| `kr32_host_smoke` | Host file services through a krc-built image |
| `kr32_run_os_embedded`, `kr32_run_os_fixture`, `kr32_os_bulk_memory` | KR32OS boots from the embedded pair and from build images, and user-mode bulk memory runs under it |
| `kr32_os_images_match_source`, `kr32_os_images_no_build_paths` | The OS images are byte-identical across builds and carry no checkout paths (G-108) |

The test images in `build/<preset>/vm/kr32/test-images/` are built at build time
by the in-tree `krc` toolchain through the `kr32_krc_image` helper; no test
invokes a compiler command. The OS images in `build/<preset>/vm/kr32/os-images/` are
built from the same compiler by `kr32os/build.{ps1,sh}`, so a test never builds
KR32OS itself. Both are per-host outputs, not fixtures.

## Full gate

The merged tree has one gate per platform; run it from the repository root:

```powershell
pwsh -File scripts/gate-windows.ps1
```

```bash
bash scripts/gate-linux.sh
```

Both run the family doctor, configure, build, every CTest row and the
`scripts/row-counts.tsv` assertion (migration.md §7.2), so a row that vanished
without the count table being updated fails the gate. A batch gate runs Windows
Debug and Linux Debug; a milestone adds Release, and `--sanitize` adds the
sanitizer build. Job counts and platform rules are owned by the scripts and
migration.md §7.1a.

## Adding a test

Add `tests/unit/test_<area>.cpp` to `KR32_TEST_SOURCES` in
`tests/CMakeLists.txt`. The per-file loop registers `kr32_unit_test_<area>`
automatically. Keep each file's runtime near a minute; split a long suite into
numbered files rather than raising the watchdog.

An integration row is an `add_test` in the same file that invokes
`$<TARGET_FILE:kr32>` or a CMake script under `../cmake/`. Name it after the
behaviour it checks, give it a `LABELS` value when `-L` filtering helps, and
prefer a `PASS_REGULAR_EXPRESSION` on guest output over an exact transcript.
