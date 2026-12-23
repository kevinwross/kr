# The shared host presenter: `krcm::presenter`

| Field | Value |
|---|---|
| Status | **Implemented** — null, Win32 and SDL2 backends; the three VM front ends present through it, with a presentation font scale and a text-window resize policy |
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
#include <krcm/presenter/text_window.h>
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
The SDL2 backend scopes its SDL lifetime to the presenter: each open's
`SDL_Init(SDL_INIT_VIDEO)` is paired with `SDL_QuitSubSystem(SDL_INIT_VIDEO)`, and
the presenter never calls the process-global `SDL_Quit()`. A host's SDL state
(initialized before or after the presenter opens), a second presenter window and
the host's ownership of the global SDL lifecycle all survive a presenter close.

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
  font's 8x16 native cell: the background rectangle, then the glyph blended in the
  foreground colour; the visible cursor is an inverse block. The composed grid is
  then scaled to the presentation font scale (§7).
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
`TextInput` is one printable BMP code point in `0x20`–`0xD7FF` on both backends:
`text_codepoint_from_utf8()` (SDL2) and `text_codepoint_from_win32()` (WM_CHAR) drop
non-BMP input explicitly — SDL2's four-byte UTF-8 and Win32's surrogate halves are
not emitted as a lead byte or a partial code point. Text is character/cell input, so it
is wider than a guest key (`0x0000`–`0x7FFE`); `TextDisplay::push_key` ignores codes
above that key range.
The Win32 virtual-key and SDL2 keycode translators are pure functions in the header
so they are tested on every host, including the backend a build does not carry.

`window.h` carries the platform surface: `Window` (open, size, title, poll, present),
`WindowConfig` (client size, resizable, hidden, fit) and `create_window()`. A
backend letterboxes when `fit` is true (the default), using the shared `fit_rect()`
aspect-fit maths, and stretches the image to the whole client area when it is false,
using `present_rect()`. `WindowConfig::fit` is the only fit knob; a presenter takes
it through `PresenterConfig::window.fit` and both backends use the same destination.
The null window keeps nothing and produces no input;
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
golden, fit destination and Win32 paint, dirty-diff repaint counts, frame gating,
dropped-frame retry, PPM output, font assets, text-input decoding and the SDL2
teardown-scoping case), the
screenshot golden, the source-asset check row and the external
`find_package(krc-presenter)` consumer. No interactive window test is part of the
suite: the Win32 backend is compiled and linked but never opened by a test. The SDL2
ownership case opens hidden windows under `SDL_VIDEODRIVER=dummy` on Linux; no test
requires a display.

## 7. Presentation font scale

`PresenterConfig::font_scale` sizes a text-display presentation in percent,
`kMinFontScale`..`kMaxFontScale` (50-200) with `kDefaultFontScale` **130** — the same
default and range as the debugger's `ui.display_font_scale` DISPLAY setting. It is a
presentation property, not guest state: the display ABI is unchanged and a guest
still reads its own `INFO` geometry.

The presenter composes the grid at the font's native 8x16 cell and then scales the
whole composed image by the font scale, so the output is one deterministic
nearest-neighbour pass over integer cell geometry: `text_cell_metrics()` rounds each
axis to the nearest pixel (`130%` is a 10x21 cell), the image is
`cols × cell_width` by `rows × cell_height`, and `text_cell_width()` /
`text_cell_height()` report the result for a host that sizes or hit-tests a window.
At 100% the native buffer is presented directly. `set_font_scale()` clamps and forces
the next text frame to repaint whole; a **frame** (framebuffer) is presented at its
own native size and is never scaled. A text image the `Surface` or `FrameView` limits
refuse is not committed: `PresenterStats::dropped_text_frames` counts the refusal,
the pending frame is retried on the next pump, and the diff does not advance past an
image that was never presented.

`text_cell_at()` maps a client pixel to a cell through the same destination the
backend draws with — the aspect fit or the full-client stretch — so a host does not
keep a second copy of the hit-test arithmetic; it returns false for a frame, before
the first text present, or outside the image.

## 8. Text-window resize policy

A text-display window resizes in display cells. `Presenter::resize_client()` changes
the client area (a host opens the window at the grid's natural size at the configured
scale and keeps it there); `set_resize_unit(cell_width, cell_height)` makes a user
drag snap to whole cells; `set_resizable(false)` removes the user's resize
affordance. `resize_unit_width()`/`resize_unit_height()` report the step last handed
to the backend. `text_grid_for_client_size()` is the shared maths a host uses to turn a
client size into the grid a drag asks for: each axis is rounded to the nearest cell,
at least 1x1, and checked against `TextDisplay::valid_geometry`; false means "refuse
the drag and snap back".

The host-side policy the VM front ends apply (the same in all three machines) is
`krcm::presenter::TextWindowPolicy`: construct it with the presenter and the
`TextDisplay`, call `set_text()` with the content each pump resolves, `on_resize()`
with every backend resize, and `apply()` after painting. `apply()` also refreshes the
resize unit when a runtime `set_font_scale()` changes the cell metrics.

- **unlocked grid** — a drag changes the host grid (the guest observes the new
  geometry through `INFO`/`display_get_grid()`); the window then snaps to the new
  whole-cell natural size.
- **guest-locked grid** (`TextDisplay::set_grid(rows, cols, true)`) — the guest owns
  the geometry: user resizing is disabled and any resize the host receives is
  followed by a snap back to the locked natural size. A guest `set_grid()` while the
  window is open moves the window to the new natural size.
- **framebuffer content** — no resize unit and free resizing: the presenter
  letterboxes the committed frame, exactly as before.

The null backend records `resize_client()` in its client size, so all of this is
testable headlessly; the platform backends implement the calls with the window style
(Win32) or `SDL_SetWindowResizable`/`SDL_SetWindowSize` (SDL2) and snap the drag to
the resize unit.
