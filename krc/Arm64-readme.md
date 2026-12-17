# ARM64 testing (deferred for now)

ARM64 (Raspberry Pi) testing is deferred by the owner (2026-12-15) for now while
we work on smaller target-based projects. Bitsmack and Bitscratch are available
again, but do not schedule new ARM64 builds until the deferral is lifted. See
`krc/AGENTS.local.md` for the policy and the `## Gate verification` block of
`krc/implementation.md` for the evidence.

Last verification before the deferral:

- Bitsmack (Pi 5, GCC 14.2.0 / Clang 19.1.7): all four rows at `b879bed`
  (linux-gcc-debug 1403/1403, linux-clang-debug 1403/1403, linux-sanitize
  1401/1401, linux-gcc-release 1403/1403) and linux-gcc-release 1403/1403 at
  `15dec44`.
- Bitscratch (Pi 4, GCC 12.2.0 / Clang 14.0.6): linux-gcc-debug 1403/1403 and a
  clean sanitize build at `b879bed`; linux-gcc-release 1403/1403 at `15dec44`
  after the GCC 12 `-Werror=restrict` fix.

Post-deferral target work (KR216 free-list heap `6ce40df`; sub-word cast fix and
fixture refresh `963aacb`/`8e35a97`) was verified on Windows only; Linux x64 and
their row-count tables now expect 1685 default / 1683 sanitize (ARM64 1682 /
1680). The current program is verified on Windows, Linux x64 and ARM64; clean
gates are recorded in `krc/implementation.md`. ARM64 is suspended after the
426cce7 BitWhiz check until the owner re-enables it. Last completed ARM64 run:
426cce7 — debug/clang/release 1498/1498 PASS; sanitize tests 1496/1496 PASS with
only the stale sanitize `kr232_` row assertion failing (39 found vs 41; corrected
to 40 in this tip; no rerun per suspension). Linux x64 host builds remain deferred.
Do not schedule host builds to close that gap until the deferral is lifted.

The old instructions in this file described copying the compiler's VM test
binaries into `vm/`; that no longer applies: the merged tree builds all three VMs
itself and the root wires the executed rows to the in-tree `kr32`, `kr216` and
`kr232` targets. An ARM64 run configures the same presets on that host; there is
no binary-copy or `build/vm/` fallback any more.
