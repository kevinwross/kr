# Presenter font assets

The presenter owns the host font (ADR 0074, 2026-12-01 decision 2). This directory
carries the source assets and the evidence for them; the embedded glyph data
itself is compiled into `krcm::presenter`.

## The asset

| File | What it is |
|---|---|
| `JetBrainsMono-Regular-Subset.ttf` | Latin-1 subset of JetBrains Mono Regular, the source face |
| `OFL-JetBrainsMono.txt` | the SIL Open Font License 1.1 text that covers the face |
| `embed_glyphs.py` | the offline rasteriser that turns the face into `src/presenter/glyphs.cpp` |
| `README.md` | this provenance record |

The glyph data is rasterised, not loaded at runtime: `embed_glyphs.py` reads the
outlines of printable ASCII (U+0020..U+007E) and writes one byte of coverage per
pixel for an 8x16 cell. The bitmap is committed in `src/presenter/glyphs.cpp`, so a
normal CMake build needs neither Python nor a font library, and the package has no
font dependency beyond this data. Rendering (the `EmbeddedGlyphSource::draw` in
`src/presenter/content.cpp`) blends that coverage over the surface in integer
arithmetic, so the same text produces the same pixels on every host.

The cell is fixed at 8x16 because the shared display's default 80x30 grid then
composes to 640x480. The horizontal scale maps the face's monospaced advance onto
the full cell width; the vertical placement is centred on the printable set's own
bounding box (baseline row 13 at this scale), so the bitmap does not depend on the
face's hinting or line metrics.

## Origin and licence

The subset comes from the debugger tree, which copied it unchanged from the sibling
KR16 checkout's `resources/fonts/` on 2026-11-20:

- `../krdbg/third_party/fonts/JetBrainsMono-Regular-Subset.ttf`
  (copied into this directory unchanged)
- `../krdbg/third_party/fonts/OFL-JetBrainsMono.txt`
  (copied into this directory unchanged)
- the subset was produced by `../krdbg/third_party/fonts/subset.sh` from JetBrains
  Mono 2.304 with `pyftsubset --unicodes='U+0020-007E,U+00A0-00FF'`;
  the full upstream face is not committed.

JetBrains Mono is Copyright 2020 The JetBrains Mono Project Authors and is
licensed under the SIL Open Font License 1.1; the full licence text is
`OFL-JetBrainsMono.txt`. The OFL permits bundling and embedding the font with
software, including a rasterised form, provided the copyright and licence travel
with it; they do here, and the package installs this whole directory to
`<prefix>/share/krcm/presenter/fonts` (exposed to consumers as
`KRC_PRESENTER_FONTS_DIR`). `THIRD_PARTY_NOTICES.md` records the entry.

## Regeneration

```
python src/presenter/fonts/embed_glyphs.py [--preview preview.ppm]
```

The script uses only the Python 3 standard library. `--preview` writes a scaled PPM
of the bitmap for a visual check first. Then:

- `src/presenter/glyphs.cpp` is regenerated (checked in; do not edit by hand),
- `cmake/CheckPresenterAssets.cmake` re-checks that the licence, provenance and
  generation header are present and referenced,
- `tests/fixtures/presenter/golden.ppm` must be regenerated with
  `build/<preset>/host/bin/<Config>/krc_presenter_golden` and committed in the same
  change, because the golden screenshot covers the bitmap.

Regenerating the face or the rasteriser is a review event: the glyphs are the
package's font, and the golden screenshot is the behavioural test that covers them.
