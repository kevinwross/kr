# ARM64 testing

ARM64 (Raspberry Pi) verification was re-enabled for the current program
(2026-12-17). BitWhiz (Pi 5, aarch64, 4 cores, GCC 14.2.0, Clang 19.1.7,
CMake 3.31.6, Ninja 1.12.1) runs the four ARM64 rows concurrently and
independently; never serialize Windows or Linux work on it. The final ARM64
evidence at the verified tip is in `krc/implementation.md`; the current row
tables expect 1685 default / 1683 sanitize, with ARM64 tables at 1682 / 1680
(`krdbg_` 43, sanitize `kr232_` 41).

Historical ARM64 evidence before the re-enable:

- Bitsmack (Pi 5, GCC 14.2.0 / Clang 19.1.7): all four rows at `b879bed`
  (linux-gcc-debug 1403/1403, linux-clang-debug 1403/1403, linux-sanitize
  1401/1401, linux-gcc-release 1403/1403) and linux-gcc-release 1403/1403 at
  `15dec44`.
- Bitscratch (Pi 4, GCC 12.2.0 / Clang 14.0.6): linux-gcc-debug 1403/1403 and a
  clean sanitize build at `b879bed`; linux-gcc-release 1403/1403 at `15dec44`
  after the GCC 12 `-Werror=restrict` fix.
- 2026-12-17 baseline: BitWhiz at `6408e43` failed to build on the same two
  Linux-only `-Werror` items as Linux x64; after `3fa663c`/`545d3f2` its
  build-only pass at `545d3f2` was clean across all four presets. The 426cce7
  BitWhiz run passed debug/clang/release 1498/1498 and sanitize tests 1496/1496
  (the stale sanitize `kr232_` assertion was corrected; no rerun followed then).

The old instructions in this file described copying the compiler's VM test
binaries into `vm/`; that no longer applies: the merged tree builds all three VMs
itself and the root wires the executed rows to the in-tree `kr32`, `kr216` and
`kr232` targets. An ARM64 run configures the same presets on that host; there is
no binary-copy or `build/vm/` fallback any more.
