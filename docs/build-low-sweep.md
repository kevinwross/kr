# BUILD-03 Low sweep — dispositions

**Date:** 2026-12-27
**Owner:** `build-review-impl` (BUILD-03)
**Scope:** plan §6.6 BUILD-03 and review §4/§7 build/tests/docs Low items.
`krc/implementation.md` and the review documents are not edited.

| Item (review wording) | Disposition | Evidence / commit |
|---|---|---|
| DGX Low — weak `krc_version`/`krc_list_targets` assertions | **FIX** | `krc_version` now requires a revision value (hex or `unknown`) and a compiler field; `krc_list_targets` runs `krc/tests/cmake/CheckListTargets.cmake`, asserting all four profile lines and rejecting a reappearing `kr16` line. `563f4cc`. |
| DGX Low — `tests/CMakeLists.txt` hard-fails on `KRC_BUILD_TESTS=ON` without `KRC_BUILD_TARGET_RUNTIME` (undocumented) | **FIX (DOC + message)** | Option help, `krc/README.md` and the fatal message state the dependency and how to resolve it; the dependency remains deliberate because the rows run the staged runtime/sysroot. `563f4cc`; configure failure verified. |
| Basalt Low — hardcoded generators in presets/bootstrap (VS 18 2026 / Ninja) | **DEFER / DOC** | The root presets and release scripts intentionally target the documented VS 18 2026 Windows / Ninja Linux host; root README now states the CMake 3.28 + generator requirement, and `krc/README` shows explicit `-G` for other generators. Making presets generator-agnostic needs a separate host-matrix decision (and Linux is deferred by policy). No code change. |
| Basalt Low — version stamp runs `git rev-parse` at configure time (non-hermetic) | **FIX** | `KRC_BUILD_REVISION` cache override pins the stamp and skips git; default remains `git rev-parse --short HEAD` or `unknown`. `563f4cc`; isolated configure with `-DKRC_BUILD_REVISION=deadbeef` emits `deadbeef` in `version_stamp.h`. |
| Basalt Low — staged sysroot omits `sysroot/kr216/include` | **FIX** | `krc_stage_sysroot` now copies `sysroot/kr216/include` alongside the other target include directories. `563f4cc`; staged tree contains `kr216/include/bits/{float,stdint,types}.h`; `test_sysroot_bits` still checks the checked-in copies against the generator. |
| Basalt Low — kr32 runtime compile lacks `--sysroot` | **FIX** | `libc.c` and `display.c` kr32 runtime compiles pass `--sysroot=${KRC_STAGE_SYSROOT}` like the kr232 packages. `563f4cc`; rebuilt `libkrcrt.kro` and `display.kro` hashes are unchanged (`C6697C93…`, `4ADA0014…`). |
| Basalt Low — `install(DIRECTORY ...)` has no explicit dependency on the stage target | **FIX (guard) / DOC** | Added an install-time guard before the sysroot install: a bare `cmake --install` on an unbuilt tree fails with an actionable "build krc_stage_sysroot" message; normal `cmake --build --target install` builds the ALL target first. `563f4cc`. |
| Basalt Low — `krc_tests` unit binary runs outside ctest | **NO-CODE (already fixed)** | `add_test(NAME krc_tests COMMAND krc_tests)` exists in `krc/tests/CMakeLists.txt`; ctest row #15 on the Windows debug configure. |
| Basalt Low — `WILL_FAIL`/regex inversion hazard | **DEFER (Q8 follow-up)** | Recorded in `docs/q8-tests-registry-spike.md`; sweeping `WILL_FAIL` rows to refusal-specific checks is a separate test-strengthening task and is not mixed into this sweep. |
| Basalt Low — `doctor.sh --need` shift-in-for-loop fragility | **FIX** | `krc/scripts/doctor.sh` parses `--need`/`--need=` in a while loop and accumulates multiple `--need` values. `2f23b54`; WSL test with `--need=cmake,git --need sh` reports all three and exits 0; missing tools remain non-zero. |
| Basalt Low — `kr-mirror.sh` writes the lock pid after acquisition | **FIX** | Lock opened for append so waiters cannot truncate the holder's pid; holder publishes pid immediately after `flock`, clears the lock on exit, and a failing waiter waits briefly for the pid before reporting unknown. `2f23b54`; WSL fake-rsync test: waiter reported holder PID 667 and the lock was cleared after exit. |
| Basalt Low — `verify-release.ps1` fixture check does not exercise the sysroot | **FIX** | Both `verify-release.ps1` and `.sh` now compile a guest that includes `<stdint.h>` and uses `uint32_t`, and the shell verifier passes `--sysroot` too, so the packaged sysroot is actually required after the build tree is removed. `2f23b54`; staged-sysroot compile/link/run test exits 42. |
| DGX Low — benchmark tables still carry KR16 data | **FIX (DOC)** | Closed by BUILD-02 `f703819`: `krc/benchmarks/README.md` explains the KR16 rows are pre-removal history, and release notes no longer present them as current target support. |

## Verification summary

- Windows Debug configure: executed rows **637/637**; `ctest -N` = **1801** (matches `[default]`).
- Linux GCC Debug configure in WSL: **637/637**; `ctest -N` = **1802** (matches `[linux]`).
- PASS rows: `krc_version`, `krc_list_targets`, `docs_install_links`, `third_party_consistency`; the four determinism rows from BUILD-02; the staged-sysroot guest compile/link/run (exit 42).
- The three BUILD-INT LNK rows are registered (ctest #1383–#1385); their runtime assertions depend on the accepted LNK code, which is on `review/integration` and not yet on `review/build`. The scripts were run directly against the LNK build and all three passed.
- No full-suite run in BUILD-03; targeted verification only.
