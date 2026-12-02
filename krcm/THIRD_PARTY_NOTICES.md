# Third-party notices — krcm

The shared host layer: `krcm::display`, `krcm::presenter` and `krcm::vmcli`.

## Presenter font

- Font: JetBrains Mono Regular, Latin-1 subset (`src/presenter/fonts/JetBrainsMono-Regular-Subset.ttf`)
- Project: https://github.com/JetBrains/JetBrainsMono
- Copyright: 2020 The JetBrains Mono Project Authors
- License: SIL Open Font License 1.1, full text in `src/presenter/fonts/OFL-JetBrainsMono.txt`
- Files: the subset face, the licence text, the provenance note and the offline rasteriser under `src/presenter/fonts/`, and the generated bitmap `src/presenter/glyphs.cpp`
- Embedded form: 8x16 grayscale ASCII coverage compiled into `krcm::presenter`; no font library is linked and no font file is loaded at runtime

The presenter owns the font asset under ADR 0074 decision 2, which records this as an
exception to ADR 0063's "the display package carries no font" rule and to the
definition-of-done's asset rule. The font is a bundled presentation asset, not an
external runtime dependency; its licence and provenance are installed with the
package and checked by `cmake/CheckPresenterAssets.cmake`.

