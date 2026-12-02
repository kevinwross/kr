# The shared host presenter: `krcm::presenter`

| Field | Value |
|---|---|
| Status | **Implemented** — null, Win32 and SDL2 backends; consumed by no VM yet |
| Date | 2026-12-01 |
| Authority | [ADR 0074](decisions/0074-vm-host-surfaces.md), including the 2026-12-01 implementation decisions |
| Applies to | KRCompiler's `krcm::presenter` package: the VMs that will render their devices through it, and `krdbg` when it becomes a consumer |
| Related | [display-abi.md](display-abi.md) (`krcm::display`: the device, the `Surface` and the `GlyphSource` interface), [kr-build-instructions.md](kr-build-instructions.md) (SDL2 provisioning) |

`krcm::presenter` is the host presentation layer the VM family shares. It owns the
window, the neutral event loop, the font, the dirty-cell text diff, the aspect fit
and the frame gate; each VM keeps its own device model and its own machine loop and
pumps the presenter between steps. It is a sibling package of `krcm::display`:
`krcm::display` stays dependency-free (no window, no font), and the presenter owns
everything a screen needs.

```cmake
find_package(krc-presenter CONFIG REQUIRED)
target_link_libraries(my_vm PRIVATE krcm::presenter)
```

```cpp
#include <krcm/presenter/content.h>
#include <krcm/presenter/event.h>
#include <krcm/presenter/frame.h>
#include <krcm/presenter/presenter.h>
#include <krcm/presenter/window.h>
```

## 1. Package and backends

The static library `krc-presenter` exports as `krcm::presenter` and is installed
like `krc-display`: headers under `include/krc/presenter`, the archive, and a
`krc-presenter-config.cmake` in the shared `krc-targets` export set.
`krcm::display` is a public dependency because the presenter renders its
`TextDisplay` and composes through its `GlyphSource` and `Surface`.

| Backend | Where | Notes |
|---|---|---|
| Null | every build | Always compiled. Accepts presents, produces no events; the headless loop, tests and screenshots use it. |
| Win32 | Windows | The Windows platform backend. Links user32/gdi32; the package ships no SDL2 DLL. |
| SDL2 | Linux | The Linux platform backend, and required in the installed Linux package. Configure fails loudly if SDL2 is missing. |

`KRC_PRESENTER_SDL2` selects the Linux backend (default on). It is forced off on
Windows — the decision is Win32 plus no SDL2 DLL — and on a Linux source build
`-DKRC_PRESENTER_SDL2=OFF` produces a null-only development build whose package is
not installed, because the decided Linux package always carries SDL2.
`krc-presenter-config.cmake` names the backend it was built with
(`KRC_PRESENTER_BACKEND`) and resolves `SDL2::SDL2` for a Linux consumer.

`Backend::Auto` (the default) means the compiled backend; `Backend::Null` is
available everywhere, so a host can run headless without a second build.
`backend_available()` reports what a build carries and `create_window()` returns
null for a backend that was not compiled.

## 2. Content: a frame or a text display

A presenter renders one of two things, selected by `Content`:

- **`Content::of_text(const krcm::display::TextDisplay&)`** — the display device's
  character grid. The presenter snapshots the cells and cursor, diffs them against
  the last painted snapshot, and repaints only changed cells plus the old and new
  cursor cells. A cell is composed into a `krcm::display::Surface` at the embedded
  font's 8x16 cell: the background rectangle, then the glyph blended in the
  foreground colour; the visible cursor is an inverse block.
- **`Content::of_frame(const krcm::presenter::FrameAccessor&)`** — a VM's committed
  framebuffer. `FrameAccessor` is the contract a VM implements over its own storage
  (width, height, stride in pixels, XRGB8888 pixels, and a commit counter).
  `FrameView` is a non-owning view of one committed frame; the presenter copies
  nothing into a `Surface`, which is used only for text rendering.

`TextDisplay` and `FrameAccessor` are borrowed, not owned: they must outlive the
presenter's use of the content. Passing the same kind and address to
`set_content()` again keeps the current snapshot, so a VM can call it every step.

## 3. The neutral event loop

`Presenter::pump()` is one iteration: drain the backend's events, then paint and
present changed content. `Presenter::run(options)` calls it in a loop until a quit
arrives or an option limit is reached and returns the number of pumps; it never
sleeps, so a VM that wants pacing pumps itself. `poll_event()` returns neutral
events; the quit event is not queued because it stops the presenter. A host that
generates input itself uses `post_event()`.

`event.h` is the neutral model: a `Key` for non-text keys (Left and Right reuse the
shared display ABI's codes, so `display_key_code()` forwards them without a second
table), `Modifiers`, `MouseButton`, and `EventType` for quit, resize, key, text,
mouse, wheel and focus. Printable input arrives as `TextInput` with a code point; a
chord such as Ctrl+C carries the key's ASCII value in `codepoint` on the key event.
The Win32 virtual-key and SDL2 keycode translators are pure functions in the header
so they are tested on every host, including the backend a build does not carry.

`window.h` carries the platform surface: `Window` (open, size, title, poll, present),
`WindowConfig` (client size, resizable, hidden, fit) and `create_window()`. A
backend letterboxes rather than stretches when `fit` is set, using the shared
`fit_rect()` aspect-fit maths. The null window keeps nothing and produces no input;
that is what makes a headless run deterministic.

## 4. Frame gating and the headless loop

A frame is presented when the accessor's commit counter changes. A VM that does not
track commits returns 0 and the presenter falls back to the frame's deterministic
content hash, so an unchanged frame is still not uploaded every pump. Text content
is gated by the dirty-cell diff: an unchanged snapshot presents nothing.

`Presenter::presentation_width()`, `presentation_height()` and
`presentation_hash()` describe the last presented image at its native size, and
`screenshot_ppm(path)` writes it as a binary P6 PPM at that size. A null-backend run
plus a screenshot is host-independent: the glyph bitmap is compiled data, every
drawing operation is integer arithmetic, and the frame hash hashes bytes in a fixed
order. The committed golden in `tests/fixtures/presenter/golden.ppm` is compared
byte for byte by `cmake/CheckPresenterGolden.cmake`.

## 5. Font ownership and licensing

The presenter owns the host font (ADR 0074 decision 2), a documented exception to
ADR 0063's "the display package carries no font". `content.h` exposes
`EmbeddedGlyphSource` — an 8x16 grayscale bitmap for printable ASCII, implementing
`krcm::display::GlyphSource` — and `embedded_glyphs()`, the package's single source.
A code outside U+0020..U+007E draws nothing.

The asset is a committed bitmap rasterised offline from the Latin-1 subset of
**JetBrains Mono Regular** (SIL Open Font License 1.1), so the package has no font
library and no runtime face. The provenance, the licence text, the source subset and
the rasteriser live in `src/presenter/fonts/` (see its `README.md`), are installed to
`<prefix>/share/krcm/presenter/fonts`, and are exposed to consumers as
`KRC_PRESENTER_FONTS_DIR`. `THIRD_PARTY_NOTICES.md` records the entry, and
`cmake/CheckPresenterAssets.cmake` checks that the licence and provenance are
present and referenced. The embedded data is `src/presenter/glyphs.cpp`, generated
by `src/presenter/fonts/embed_glyphs.py`; regenerating the face is a review event
that also regenerates the screenshot golden.

## 6. Determinism and tests

The presentation core is standard-library-only apart from the selected backend
(`<windows.h>` on Windows, `<SDL.h>` on Linux). The package's tests are the
`presenter:*` doctest cases in `tests/unit/test_presenter.cpp` (event mapping, fit
golden, dirty-diff repaint counts, frame gating, PPM output, font assets), the
screenshot golden, the source-asset check row and the external
`find_package(krc-presenter)` consumer. An interactive window test is not part of
the suite: the Win32 and SDL2 backends are compiled and linked on their hosts but no
test opens an OS window.
