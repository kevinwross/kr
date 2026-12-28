# CI and build trees

There is no hosted CI. Every gate runs on hardware this project owns, and each is a
script in `scripts/`:

| Platform | Runner | Gate |
|---|---|---|
| Windows x64 | this machine | `scripts/gate-windows.ps1` |
| Linux x64 | WSL | `scripts/gate-linux.sh` |
| Linux ARM64 | BitWhiz/Bitsplit (Raspberry Pi, aarch64) | root `scripts/gate-arm64.ps1`; see [ARM64 build and test](../../docs/arm64-build-test.md) |
| Adapter layout | this machine | `scripts/check-two-adapters.ps1` |

`gate-windows.ps1` and `gate-linux.sh` are the x64 host matrix: each configures, builds
and runs `ctest --preset`, so the unit binaries run as ctest rows. The ARM64 gate is
separate: the merged tree's root `docs/arm64-build-test.md` procedure and
`scripts/gate-arm64.ps1` run the native Linux presets over SSH on the BitWhiz and
Bitsplit Raspberry Pi builders.

`check-two-adapters.ps1` configures the kr216 and kr232 adapters and runs the
`krdbg_tests` binary to keep the render goldens independent of the linked
layout. On Windows it builds only `krdbg_tests`; the Linux gate builds the whole
two-adapter tree, including `krdbg_kr232_tests`.

Packaging is run by hand at a tag, not by a workflow:

| Target | Script |
|---|---|
| Windows | `scripts/package-windows.ps1` |
| Linux | `scripts/package-linux-tarball.sh` |

The ARM64 verification path is described in
[ARM64 build and test](../../docs/arm64-build-test.md).

Until 2026-11-23 this repository had a GitHub Actions workflow that re-ran the same
steps on hosted runners. It was removed: those runners cost minutes for a pipeline
whose toolchain nobody here chose, and the scripts above were always the gate.
