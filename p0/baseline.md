# Baseline — first family gate, 2026-12-01

P0 artifact (`p0-checklist.md` §0.2–0.3). One full family gate on the host described in
[doctor-baseline.md](doctor-baseline.md). Every number here is measured, not quoted from the
repositories' prose.

## Run

| | |
|---|---|
| Command | `check-family.ps1 -Jobs 4` (dev shell initialized; no `-Only`, so the roster's kr16 was included) |
| Start → end | 23:16:20 → 23:21:35 = **5 min 15 s** |
| Result | **20 of 20 rows passed**, no flake |
| Commits | krcompiler `33d0f35`, kr32 `5eb41a1`, kr216 `b197400`, kr232 `77c2850`, krdbg `c1b64d1`, kr16 `0cbe46a` (out of scope) |
| Log | `p0/family-gate-1.log` (gitignored; 6 583 lines) |
| After the run | `git status --porcelain` empty in all five imported repositories — only ignored build output was written |

## Windows x64 (Debug unless stated)

| Suite | Rows | Result | Time |
|---|---|---|---|
| `krcompiler` build | — | pass | 18 s |
| `krcompiler` suite | **1256** | pass | 169 s |
| `kr32` gate | **49** | pass | 28 s |
| `kr216` gate | **85** | pass | 24 s |
| `kr232` gate | **42** (kernel enabled) | pass | 8 s |
| `krdbg` gate (bare) | **5** | pass | 8 s |
| `kr16` gate (out of scope) | **68** | pass | 55 s |
| `krcompiler` Release build | — | pass | 16 s |
| `krcompiler` Release suite | **1256** | pass | 44 s |
| `kr32` Release | **49** | pass | 13 s |
| `kr216` Release | **85** | pass | 6 s |
| `kr232` Release | **42** | pass | 1 s |
| `krdbg` Release | **5** | pass | 12 s |
| `kr16` Release | **68** | pass | 8 s |

The gate's own assertions (`check-family.ps1`) match the measurement where it asserts one:
`krcompiler` 1256/1256, `kr32` 49, `kr16` 68, `kr216` 85, `krdbg` 5, and `kr232` 0 — the
last meaning "this repository asserts its own count", which its gate does at 42.

## Linux x64 (WSL, from `~/mirrors/<repo>`)

| Suite | Rows | Result |
|---|---|---|
| `krcompiler` (three presets) | **890** each | pass ×3 |
| `kr32` | **49** | pass |
| `kr216` | **85** | pass |
| `kr232` | **42** | pass |
| `krdbg` bare | **5** | pass |
| `krdbg` adapter build | **92** | pass |
| `kr16` (out of scope) | **66** (1 skipped) | pass |

Whole Linux wave: **140 s**, run in the background under the Windows waves. Mirrors confirmed:
every gate log shows it building from `~/mirrors/<repo>`, and no `build/` tree was created on
`/mnt/c`.

## Reconciliation

| Question | Measured answer |
|---|---|
| Why Windows 1256 but Linux 890? | **366 rows are VM-gated** on Windows: the mirror has no runnable Linux VM binaries in `vm/`, so executed rows do not register. The repositories' prose claims 877/379; the measured pair is **890/366**. |
| kr216's 63/68/85 drift | **85** on Windows and Linux, matching its gate's assertion. |
| kr32's 41/42/49 drift | **49** on both platforms with the full configure. |
| krdbg's 5 vs 26 | **5** bare; **92** on the preset that builds adapters (Linux), so the adapter rows are real and gated on the build option. |
| Rows that P1's kr16-target deletion will remove | **245** rows contain `kr16` in their `ctest -N` name — far more than the ~41 the survey estimated, because target-multiplied rows carry the target as a suffix (`…_asm_kr16`). Measured after P1's removal: **1010 rows** with VM overrides, 752 without VM binaries. |

## Parity corpus

`p0/parity-corpus.tsv`: **2 004** files (excluding `build/`, `.git/`, `dist/`, `vm/`,
`third_party/`, `.agents/`), classified automatically:

| Class | Count |
|---|---|
| fixture | 774 |
| host-source | 424 |
| text | 403 |
| guest-source | 305 |
| other | 64 |
| golden-hash | 28 |
| golden-text | 4 |
| golden-binary | 2 |

**35 entries are flagged frozen**, and the spot-check confirms the expected set: the four
`.lst` listings, `krc`'s presenter `golden.ppm`, `vmcli/surface1.json`, the five kr232
fixture hash files, kr216's `hello-golden.ppm`, and krdbg's 23 goldens. Producers are filled
for those 35 (which row or check consumes each); the other 1 969 rows carry `producer=review`
because their consuming suite is implied by their location. One heuristic artifact:
`surface1.json` classifies as `fixture` (the `tests/fixtures/` rule wins over the extension
rule), so the class column needs the review pass before it is used.

**Not compared yet.** Guest images built with absolute source paths (kr32's OS images today)
are excluded from byte comparison until the `--source-root` work lands (R4/G-108), and
`surface1.json` describes a contract that surface 2 replaces.

## Still open in P0

- Licence reconciliation (`p0-checklist.md` §0.4): the two MIT texts, the merged text, the
  third-party inventory.
- Corpus review: confirm the automatic classes and fill `producer` for the frozen entries.
- Parity harness skeleton: start at P1, once the corpus classes are confirmed.

## Historical record: `libc-test.c` drift (2026-12-16)

`p0/parity-corpus.tsv` records the five old trees and is never edited (ADR 0076,
decision 6); its row `kr32 examples/libc-test.c` (1380 bytes, SHA-256
`FDF2133C11A36840AE76EEF403B64685E6957C82ACF35E808F4A63CF35835F5E`) still
matches the frozen `kr32` repository.

The merged tree's copy at `vm/kr32/examples/libc-test.c` drifted in the
shared-heap batch (`34e7c2e`) when the example moved to the struct
`_heapwalk(&info)` API: it is now 3929 bytes, SHA-256
`31C9D662634C0529DD617D25717A730C5C263B116313A0661B8E2B6A5B1753B2`. The manifest
row stays frozen as the old-tree record; a comparison of the merged tree must use
the merged-tree hash, not the snapshot.
