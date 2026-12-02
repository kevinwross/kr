# Third-party notices

KRCompiler vendors the following third-party material: one test-only dependency and
one bundled presentation asset.

## doctest

- Project: https://github.com/doctest/doctest
- Version: as vendored from the sibling KR16 project (`../kr16/third_party/doctest`)
- License: MIT
- Files: `third_party/doctest/doctest.h`, `third_party/doctest/LICENSE.txt`

doctest is used only by the test suite. It is not part of the compiler, linker, runtime, or generated code.

## Presenter font

- Font: JetBrains Mono Regular, Latin-1 subset (`src/presenter/fonts/JetBrainsMono-Regular-Subset.ttf`)
- Project: https://github.com/JetBrains/JetBrainsMono
- Copyright: 2020 The JetBrains Mono Project Authors
- License: SIL Open Font License 1.1, full text in `src/presenter/fonts/OFL-JetBrainsMono.txt`
- Files: the subset face, the licence text, the provenance note and the offline rasteriser under `src/presenter/fonts/`, and the generated bitmap `src/presenter/glyphs.cpp`
- Embedded form: 8x16 grayscale ASCII coverage compiled into `krc::presenter`; no font library is linked and no font file is loaded at runtime

The presenter owns the font asset under ADR 0074 decision 2, which records this as an
exception to ADR 0063's "the display package carries no font" rule and to the
definition-of-done's asset rule. The font is a bundled presentation asset, not an
external runtime dependency; its licence and provenance are installed with the
package and checked by `cmake/CheckPresenterAssets.cmake`.
