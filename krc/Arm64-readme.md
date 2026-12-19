# ARM64 testing

ARM64 (Raspberry Pi) verification was re-enabled for the current program
(2026-12-17). BitWhiz (Pi 5, aarch64, 4 cores, GCC 14.2.0, Clang 19.1.7,
CMake 3.31.6, Ninja 1.12.1) runs the four ARM64 rows concurrently and
independently; never serialize Windows or Linux work on it. The final ARM64
evidence at the verified tip is in `krc/implementation.md`; the current row
tables expect 1720 default / 1718 sanitize, with ARM64 tables at 1682 / 1680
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

## Two-host ARM64 split (validated 2026-12-18)

Bitsplit is the second ARM64 builder. The validated split:

- **BitWhiz** (Pi 5, 16 GB RAM, 512 GB NVMe root): `linux-sanitize` only.
- **Bitsplit** (Pi 5, 4 GB RAM, **512 GB NVMe root** — upgraded 2026-12-18;
  old 119 GB eMMC present but not root, Rev 1.0): `linux-gcc-debug`,
  `linux-clang-debug`, `linux-gcc-release` sequentially.

At `cc1568b`, Bitsplit rows passed **982 / 1,027 / 724 s** (ctest 680.90 /
731.30 / 236.20 s; 1717/1717 each) for a **2,733 s** row total / 2,738 s window.
BitWhiz `linux-sanitize` (rerun after an external power outage) passed
**5,055 s** row / 5,078 s window, 1715/1715 tests (ctest 4,493.56 s).
Bitsplit is ~+3% slower than BitWhiz on the same rows (eMMC + 4 GB + BOINC
overlap) and is ready for routine three-row use; sanitize remains BitWhiz-only
(4 GB RAM would be tight).

**Projected concurrent window:** max(5,078, 2,738) = **5,078 s**, versus
**7,883 s** single-host at `cc1568b` — **−2,805 s (−35.6%)**; Bitsplit finishes
~2.3 ks earlier, so sanitize governs the split. Caveat: the outage rerun made
the two halves sequential (Bitsplit 18:14–19:00Z; BitWhiz rerun 19:39–21:04Z),
so the ~36% saving is projected from the measured row/window times, not yet
observed with both hosts running concurrently.

**BOINC / Einstein@Home** is left untouched. Bitsplit prefs suspend at >50%
non-BOINC CPU/max 60% CPU; Einstein overlapped only the first 14–18 s of each
row, resumed briefly in low-load gaps, and used ~2.8% of four-core time.
MemAvailable minimum 1.04 GB during the release build, no OOM, temp max
76.3°C, `throttled=0x0`. BitWhiz BOINC flapped similarly but never affected the
run; `ps` state is not suspension evidence — use `boinccmd`/CPU.

Evidence: `build/gate-arm64/bitsplit/cc1568b/` (57 files incl. BOINC
transitions, memory/OOM and test comparison) and
`build/gate-arm64/bitwhiz/cc1568b-split-rerun/`; the first sanitize attempt
interrupted by the power outage is kept at `cc1568b-split/` with
`INTERRUPTED.md` and is not evidence.

## Bitsplit NVMe upgrade test (2026-12-18, `d985669`)

Bitsplit was upgraded from 119 GB eMMC root to a 512 GB NVMe (T-FORCE
TM8FFE512G, `/dev/nvme0n1p2`, 468G ext4, `rw,noatime`). The same three-row
task at clean `d985669` (docs-only after `cc1568b`) passed with 1717/1717 each:

| preset | row eMMC -> NVMe | build+collect | ctest |
|---|---:|---:|---:|
| linux-gcc-debug | 982 -> **950 s** (-3.3%) | 299 -> **288 s** (-3.7%) | 680.90 -> **659.03 s** (-3.2%) |
| linux-clang-debug | 1027 -> **1003 s** (-2.3%) | 293 -> **287 s** (-2.0%) | 731.30 -> **712.42 s** (-2.6%) |
| linux-gcc-release | 724 -> **673 s** (-7.0%) | 485 -> **463 s** (-4.5%) | 236.20 -> **208.17 s** (-11.9%) |
| **total** | 2733 -> **2626 s** (-3.9%) | 1077 -> **1038 s** (-3.6%) | 1648.40 -> **1579.62 s** (-4.2%) |

Window 2738 -> 2634 s (-3.8%). NVMe helped most on I/O-heavy rows (release
`krdbg_*` -41%, `krc_link_*`; per-test sums -3.2%/-2.4%/-10.7%). Comparison is
as-operated, not a controlled A/B (fresh boot, no boincmgr/desktop load, hotter
ambient, Einstein baseline ~100% vs ~90-95%), so NVMe is the main but not
isolated factor.

New watch item: Bitsplit hit the **soft temperature limit** (`throttled=0x80000`,
first during debug ctest at 80.7°C; active `0x80008` in 3 clang samples,
80.7-81.8°C, clock 2366/2311 MHz). Max temp **82.9°C**, fan 4; no hard throttle
(0x4), arm-freq cap (0x2) or under-voltage (0x1), no OOM/failure. Thermal
headroom is now the limiting resource for Bitsplit timing runs; monitor
cooling/ambient. MemAvailable min 1247 MB, swap <=236 MB, no OOM; BOINC left
untouched (self-suspended 13-21 s into rows, brief low-load resumes, ~3.2% CPU).
Evidence: `build/gate-arm64/bitsplit/d985669/` (55 files, SHA-256 verified).
