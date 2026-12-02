# Licence reconciliation — 2026-12-01

P0 artifact (`p0-checklist.md` §0.4). Findings measured on the five repositories at their
frozen commits; the decision is Q12 in `migration.md` §10.

## Finding: one MIT text, not two

| Repository | `LICENSE` size | SHA-256 (first 12) | Line endings |
|---|---|---|---|
| `kr32` | 1 067 B | `1181E52BD750` | LF |
| `krdbg` | 1 067 B | `1181E52BD750` | LF |
| `krcompiler` | 1 088 B | `E388F238157D` | CRLF |
| `kr16` | 1 088 B | `E388F238157D` | CRLF |
| `kr216`, `kr232` | — | — | absent |

`Compare-Object` over the texts returns **no differences**. The 21-byte size gap is exactly
one `\r` per line: the "two MIT variants" recorded in the survey and in `migration.md` §5.6
were **line-ending drift, not different licences**. The text is the standard MIT licence,
`Copyright (c) 2026 Kevin Ross`.

So the decision is smaller than it looked: no relicensing, no negotiation. Normalise to LF,
add the two components that have no file, and state the coverage.

## Decision (Q12)

- One `LICENSE` at the root of the new tree, the MIT text above, LF, `Copyright (c) 2026
  Kevin Ross`.
- It covers **`krc`, `krcm`, `vm/kr32`, `vm/kr216`, `vm/kr232` and `debugger/`**. `kr16` is
  not imported and keeps its own licence in its own repository.
- The standalone `krc` toolchain release carries the same file, as it does today.

## Third-party inventory

| Item | Where today | Version | Licence | Obligation | Action in the merged tree |
|---|---|---|---|---|---|
| doctest | `krcompiler/third_party/doctest`, `kr32/third_party/doctest.h` | **2.4.11** in both (size differs by CRLF only) | MIT | notice + licence text | one copy with `krc`'s tests; PMIT notice row |
| stb_truetype | `krdbg/third_party/stb`, `kr32/third_party/stb`, `kr16/third_party/stb` | **1.26** everywhere (size differs by CRLF only) | public domain / MIT | notice | one copy, in `debugger/` (kr32's canvas leaves with its UI) |
| Inter (Regular/Bold) | `krc/src/presenter/fonts`, `krdbg/third_party/fonts`, `kr32` embedded | 3.19 / subset | OFL 1.1 | OFL text must travel with every distribution of the font | one asset tree owned by `krcm::presenter`, installed with it; krdbg's subsets stay until krdbg consumes the presenter |
| JetBrains Mono | same three places | 2.304 / subset | OFL 1.1 | as above | as above |
| SDL2 | system on WSL; presenter Linux backend, krdbg sdl2 backend | 2.32.10 | zlib | notice | one notice row; no bundled DLL |
| SDL3 | `kr16` only, `FetchContent` | 3.2.0 | zlib | — | **not imported**; kr16's UI stays behind |
| `krc-debug` (vendored) | `krdbg/third_party/krc-debug` | pin `bc6d7be` + ADR 0067 changes | MIT | notice while vendored | becomes first-party `krc::debug`; its third-party notice is **removed**, attribution kept in the ADR and history |

## Actions for P1

1. Commit `LICENSE` (MIT, LF) and a single `THIRD_PARTY_NOTICES.md` built from the table
   above, with one row per dependency and the full licence text for MIT/PD/OFL/zlib.
2. Ship the two OFL texts beside the presenter font install (`KRC_PRESENTER_FONTS_DIR`) and
   inside the debugger package, because OFL requires the licence with the font.
3. One provenance manifest (hash per vendored file and font) replacing `kr32`'s current
   `third_party/provenance.json` scope.
4. Drop the `krc-debug` notice once the vendored copy is deleted.

## Corrections to the plan

- `migration.md` §5.6 and **G-201** said "two different MIT texts"; the measurement shows one
  text with EOL drift.
- `gaps.md` **G-202** said doctest and stb_truetype are "in two versions"; both are one
  version each, with the same EOL drift. The real duplication is copies, not versions.
