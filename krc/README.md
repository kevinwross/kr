# KRCompiler

**Merged tree.** The compiler and linker are built from this repository's root with the root presets. [docs/KrcKrldUserGuide.md](docs/KrcKrldUserGuide.md) is the current user guide; [../README.md](../README.md) is the build/gate/release entry point and [docs/README.md](docs/README.md) the component documentation index. The status, plan and family-guide references below (`plan.md`, `implementation.md`, `docs/kr-build-instructions.md`) are imported pre-merge records.

KRCompiler is a retargetable C/C++ compiler for the KR-family virtual machines. It ships `krc` — the driver, assembler, and image writer — and `krld`, the linker. The tree holds a C11 and C++17 front end, a typed-SSA IR with a verifier and optimiser, per-target backends, the KRO object format, the KDBG symbol and debug format, and a per-target runtime and C library.

## Status

The plan is approved (2026-11-09). [implementation.md](implementation.md) is the live tracker: milestone status, test counts, gate evidence, and the running log live there and are not repeated here.

- **Complete locally:** M0 foundation, M1 C front end and sysroot, and M4 C core and debug format. M8 v1.0 hardening has all of its evidence and waits only on the `v1.0` tag.
- **In progress:** M2 and M3 backend and linker hardening, M5 C++ core, M6 C++11/14/17, and M9/M10 v1.1 runtime and language completion.
- **Remote CI is not configured.** The GitHub Actions workflow was removed on 2026-11-23 (`e3bed04`); every gate on record is a local run on the hosts named in [AGENTS.local.md](AGENTS.local.md).

## Targets

`krc --target=NAME` selects one of four profiles. Each document owns its target's data model and ABI rules.

| Target | Data model | Document |
|---|---|---|
| `kr32` | ILP32, 32-bit pointers | [docs/abi.md](docs/abi.md) |
| `kr216` | IP16 with a 32-bit `long` | [docs/abi-kr216.md](docs/abi-kr216.md) |
| `kr232` | ILP32 with no 64-bit integer | [docs/abi-kr232.md](docs/abi-kr232.md) |
| `kr64` | LP64 | [docs/targets/kr64.md](docs/targets/kr64.md) — profile only; `krc` has no kr64 code generator |

`krc --list-targets` prints the same set with each profile's capabilities; the descriptor fields are defined by [docs/targets/schema.md](docs/targets/schema.md).

## Build

The presets live at the repository root, where one configure builds the compiler and the
sibling `krcm` host layer:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

For compiler-only work, configure this directory standalone (the same project, without
`krcm`):

```powershell
cmake -S . -B build/windows-msvc-debug -G "Visual Studio 18 2026" -A x64 -DKRC_BUILD_TESTS=ON
```

`KRC_BUILD_TESTS=ON` (default) requires `KRC_BUILD_TARGET_RUNTIME=ON` (default): the
test rows compile and run the staged per-target runtime and sysroot, so turning the
runtime off also requires `-DKRC_BUILD_TESTS=OFF`. A hermetic build can pin the
revision stamped into `krc --version` with `-DKRC_BUILD_REVISION=<rev>`; otherwise the
configure runs `git rev-parse --short HEAD` and reports `unknown` without git.

### Linux (WSL, GCC)

Run the root presets in WSL from the tree (or its ext4 mirror). For compiler-only work
standalone:

```sh
cmake -S . -B build/linux-gcc-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DKRC_BUILD_TESTS=ON
```

Other root presets: `windows-msvc-release`, `linux-gcc-release`, `linux-clang-debug`, and
`linux-sanitize`. The Linux presets use Ninja and run inside WSL when the host is Windows.
The root [README.md](../README.md) and [scripts/README.md](../scripts/README.md) are the
current build and gate guide. [docs/kr-build-instructions.md](docs/kr-build-instructions.md)
is the imported pre-merge family guide, kept as history; [scripts/README.md](scripts/README.md)
audits the imported pre-merge gate scripts. A standalone configure with tests on works, but
registers no VM-backed executed rows and says so in a configure warning; use the merged root
for those rows.

## Build outputs

Under the root configure, host binaries are written to
`build/<preset>/krc/host/bin/<config>/`, and target-facing files are staged under
`build/<preset>/krc/stage/`: `stage/sysroot/` mirrors the installed sysroot,
`stage/sysroot/<target>/lib/` holds each staged runtime, and `stage/tests/` holds linked
test images. `build/<preset>/krc/kr232-images/` holds the KR232 images that the KR232 test
rows read. A standalone configure writes the same tree under this directory's
`build/<preset>/`. Target source lives under `targets/`; the host compiler never builds it
directly. See [docs/tree.md](docs/tree.md).

## What the tools do today

- **C front end:** preprocessor, lexer, C11 parser, and Sema; `-E`, `-fsyntax-only`, and `--dump-ast`.
- **C++ front end:** classes with single inheritance, virtual dispatch, RTTI, exceptions where the target supports them, function and class templates including partial specialisation, variadic packs and fold expressions, `constexpr` including `if constexpr`, lambdas with captures, structured bindings, `enum class`, range-for, and `auto`/`decltype`.
- **IR:** typed SSA with a verifier, a deterministic textual dump, and per-function statistics (`--dump-ir`, `--dump-stats`), plus mem2reg, inlining, and the optimisation pipeline.
- **Optimisation:** `-O0`, `-O1`/`-O`, `-O2` (the default), and `-Os`.
- **Backends:** KR32, KR216, and KR232 emit assembly (`-S`), KRO objects, and runnable images.
- **Linking:** `krld` links KRO objects and archives into `.kr32`, `.kr216`, and `.kr232` images with a deterministic map, section sizes, layout scripts, weak symbols, and section garbage collection. `krc image` exposes the same link from the driver.
- **Debug information:** KDBG v1 plus the v1.1 scope records; `krc --dump-symbols` prints text or JSON.
- **Runtime:** per-target `crt0`, the C string and memory library, `printf`, `malloc`, and host and file services where the target provides them.
- **Determinism:** the same inputs built twice must be byte-identical; the suite compares objects, images, and CLI output.
- **Tooling:** `krc_extract_fixtures`, `krc_gen_sysroot_bits`, and the install and packaging scripts.

```sh
krc -fsyntax-only path/to/file.c
krc --target=kr216 -fsyntax-only path/to/file.c
krc -E path/to/file.c
krc --dump-ast path/to/file.c
krc --dump-ir path/to/file.c
krc -S path/to/file.c
krc -c path/to/file.c -o path/to/file.kro
krld path/to/file.kro ... -o path/to/image.kr32
```

`krc --help` and `krc image --help` list the options; [docs/krc-user-manual.md](docs/krc-user-manual.md) explains them.

## Documentation

[docs/README.md](docs/README.md) is the index. Start with:

- [docs/krc-user-manual.md](docs/krc-user-manual.md) — building and linking C and C++ programs.
- [docs/kr-build-instructions.md](docs/kr-build-instructions.md) — imported pre-merge family build/gate guide (historical; root docs are current).
- [docs/tree.md](docs/tree.md) — the host/target boundary and the build output contract.
- [docs/release-notes.md](docs/release-notes.md) — what v1.0 contains and what it does not.

**Branches.** `master` is the shipped line. `adopt-krc`, `kdbg-v1-1`, and `libc` remain as history and as the revisions consumers pin; new work lands on `master`.
