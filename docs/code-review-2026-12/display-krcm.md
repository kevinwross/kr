# Code review: host-layer display stack (`krcm`)

**Date:** 2026-12-10T11:48:18-08:00
**Reviewer:** review-display (delegated by lead)
**Mode:** read-only; no builds or tests run (forbidden for this review). All evidence is from source inspection; line numbers are as of this reading.

## Scope

Reviewed in full: `krcm/src/display/`, `krcm/include/krcm/display/`, `krcm/src/presenter/` (including generated font data and `fonts/` tooling), `krcm/include/krcm/presenter/`, `krcm/cmake/` (`krcm-config.cmake.in`, `CheckDisplayPackage.cmake`, `CheckPresenterGolden.cmake`; the remaining Check* scripts skimmed). Skimmed at consumption boundaries only: `krcm/src/vmcli/` (header-only INTERFACE library), `krcm/src/app/` (no display-stack coupling found — the VMs wire the display), `krcm/src/surface2/` (root workstream R owns it; skim found only CLI flag plumbing, e.g. `--display-font-scale` default 130 matching the presenter default), and `krcm/tests/` for coverage cross-checks. Context consulted: root `AGENTS.md`, `gaps.md`, `krc/docs/decisions/0063` and `0064`, `krcm/docs/display-abi.md`, `krcm/docs/presenter.md`. VM adapter code and debugger UI are explicitly out of scope.

## Overall impression

This is a well-built layer. The display ABI is documented command-by-command with a normative status table, the service core validates every guest-supplied address and length before touching memory, the presenter keeps a neutral event loop with a clean dirty-cell diff, and the test suite is unusually thorough (word-count tables, golden PPMs, package-install consumer checks, parity matrices). Naming is consistent post-merge, intent is recorded in comments and ADRs, and the "fail loudly" convention is followed in the places it is stated (backend selection throws; CMake checks fail with context). No memory-safety defects or UB were found: every guest-facing path is bounds-checked, and the one off-by-one guard I found (DISP-04) is backstopped by the `DisplayMemory` contract rather than being an actual out-of-bounds read. The findings below are concentrated at the edges: one spec-contract divergence in error statuses (DISP-01), two cross-platform/silent-behaviour divergences in the presenter (DISP-02, DISP-03), and a cluster of robustness, API-design and comment-accuracy issues. None is a correctness emergency; all are cheap to fix.

## Findings

12 findings: 0 Critical, 0 High, 3 Medium, 9 Low. (Under the 15-finding cap; no truncation.)

### DISP-01 — Medium — Unknown command with a nonzero word count answers `-1`, not the required `-3`

**Location:** `krcm/src/display/display_service.cpp:55-57` (with `:40-49`, `:233`); contract at `krcm/include/krcm/display/display_service.h:48-54`; spec `krcm/docs/display-abi.md:103-106`

**Description.** `DisplayService::execute` gates on word count before it dispatches:

```cpp
if (words != required_words(command)) { return kStatusBadArgument; }   // :55-57
```

and `required_words` returns `0` for an unknown command (`:46-49` fallthrough `return 0;`, documented at `display_service.h:48-49`: "0 for a command with no block and for an unknown command number."). The switch's `return kStatusUnknownCommand;` (`:233`) is therefore reachable only when an unknown command arrives with exactly `words == 0`; any other word count is answered `kStatusBadArgument` (`-1`). This contradicts both contracts:

- `display_service.h:52-54`: "words must equal `required_words(command)` for a known command; otherwise the answer is `kStatusBadArgument` (an unknown command is `kStatusUnknownCommand`)." The parenthetical scopes the word gate to *known* commands.
- `display-abi.md:104-105` (§4): "An unknown command MUST answer `-3` rather than trap." — unconditionally.

The header's own contract sentence and the spec disagree in behaviour for the `(unknown command, words != 0)` input. The unit test covers only the benign case — `test_display_service.cpp:79` calls `fixture.call(static_cast<Command>(15), 0)` — so the divergence is untested (see DISP-10).

**Suggested action.** Check command validity before the word gate, e.g. return `kStatusUnknownCommand` for any command number outside 0..14 at the top of `execute`, then keep the word-count check for known commands. Add the `(15, 2)` test case. This also removes the now-subtle coupling between `required_words`'s fallthrough and dispatch order.

### DISP-02 — Medium — Win32 backend silently ignores `WindowConfig::fit`; the knob is dead there but live on SDL2

**Location:** `krcm/src/presenter/window_win32.cpp:94`, `:110`, `:311-313`; contrast `krcm/src/presenter/window_sdl2.cpp:131`, `:379-384`; knob documented at `krcm/include/krcm/presenter/window.h:64-66`; plumbed at `krcm/src/presenter/presenter.cpp:119-120`

**Description.** `window.h:64-66` documents the knob: "Letterbox the presented image to preserve its aspect. When false, the image is stretched to the client area." The SDL2 backend honours it (`window_sdl2.cpp:379`: `if (fit_) { ... fit_rect(...) }`, else `SDL_RenderCopy` with the full destination rect). The Win32 backend stores it and then never reads it:

```cpp
bool fit_ = true;            // :94
...
fit_ = config.fit;           // :110 — assigned, never read again
...
const Rect destination =
    fit_rect(image_width_, image_height_, client_width, client_height);  // :312-313 — unconditional
```

`fit_` is dead state in `window_win32.cpp` (grep confirms only the declaration and the assignment). An embedder that sets `fit = false` gets stretched output on Linux and letterboxed output on Windows — a silent cross-platform divergence in a library whose whole point is "the same host code runs on both". This also violates the tree's uniformity rule (root `AGENTS.md`: "A gap that exists because one VM drifted is closed toward the family behaviour" — the family behaviour here is the documented knob).

**Suggested action.** Honour `fit_` in the Win32 paint path (when `!fit_`, stretch the destination rect to the full client area), or — if letterboxing is deliberately the only Windows behaviour — delete the member and document the divergence in `window.h`. Honoring it is preferred.

### DISP-03 — Medium — Presenter silently drops oversized text modes; the FrameView path is sticky (image never re-presented)

**Location:** `krcm/src/presenter/presenter.cpp:324-325` and `:330-331` + `:354` + `:375-380`; caps at `krcm/include/krcm/display/surface.h:35-36` and `krcm/include/krcm/presenter/frame.h:39-40`

**Description.** Two paths drop a frame with no diagnostic, no stats counter and no error propagation:

1. `presenter.cpp:324-325` — geometry change whose *native* presentation size exceeds the Surface caps:
   ```cpp
   if (!krcm::display::Surface::mode_valid(width, height)) return;
   if (!presentation_.set_mode(width, height)) return;
   ```
   Silent, but state (`last_text_`, `has_text_`) is not yet updated, so the next pump retries — still silent, still dropped.

2. `presenter.cpp:375-380` — after the Surface accepts the mode and **after** the diff state has advanced (`:330-331 last_text_ = std::move(next); has_text_ = true;`) and the back buffer has been composed (`:353 flip()`), the scaled image can still exceed the FrameView caps:
   ```cpp
   if (scaled_width > FrameView::kMaxDimension ||
       scaled_height > FrameView::kMaxDimension ||
       static_cast<std::uint64_t>(scaled_width) * scaled_height > FrameView::kMaxPixels) {
       return;
   }
   ```
   Because `last_text_`/`has_text_` were already updated, the *next* pump computes an empty diff and returns at `:304-307` — the dropped image is **never** re-presented until the guest writes more text or changes geometry. A guest that sets a large grid and then stops typing sees a frozen or blank window with zero signal.

Both paths are reachable with ABI-legal geometry: SET_GRID validates rows/cols against `kMaximumFieldValue` (0xFFFF, `display_abi.h:67`; `display_service.cpp:198`), while the presenter caps at 4096 px / 16 M px. Example: a 300×30 grid at 200 % font scale composes a native 2400×480 image (passes `mode_valid`) but a scaled 4800×960 image (fails `FrameView::kMaxDimension`, `frame.h:39`) → silent sticky drop. A 600-column grid at 100 % fails `mode_valid` (4800 > 4096) → silent retryable drop. Note the presentation size uses the *native* glyph cell (`:312-315`, `glyphs.cell_width()`), while the scaled size uses the *scaled* metrics (`:316-319`, `cells.width`), so the two cap checks genuinely admit different geometry.

This is the one place the layer breaks its own "fail loudly" convention (`presenter.h:79-81` states it for backend selection), and the repo builds warnings-as-errors precisely to keep silent failure out.

**Suggested action.** Make the drop observable at minimum: add a dropped-frames counter to `Presenter::Stats` and/or a one-time diagnostic; better, avoid the stickiness by not advancing `last_text_`/`has_text_` until the image is actually presented (or remembering the failed geometry and retrying on the next pump). Consider clamping the font scale for oversized grids instead of dropping, if a frozen display is ever acceptable — but decide, and record the decision.

### DISP-04 — Low — `ReadLinePrefill` scan guard is off-by-one; correctness leans on the `DisplayMemory` contract

**Location:** `krcm/src/display/display_service.cpp:150-162` (guard `:151-152`, read `:156`); contract at `krcm/include/krcm/display/display_service.h:15-16`

**Description.** The prefill scan guards with:

```cpp
if (offset > memory.size() || prefill_address > memory.size() - offset) { ... return -1; }  // :151-152
```

This rejects only `prefill_address + offset > memory.size()`; the boundary case `prefill_address + offset == memory.size()` — one past the last valid byte — passes the guard and reaches `memory.read(...)` at `:156`. The read then fails *only because* every `DisplayMemory` implementation must honour the documented contract (`display_service.h:15-16`: "a range `valid_range()` rejects makes `read()` and `write()` return false"). A conforming implementation is safe, so this is not a live bug; but the guard is inconsistent with the rest of the function and file — `:143` uses `memory.valid_range(buffer, capacity)` directly, and `PutString` uses the strict form (`count > memory.size() - address`). The off-by-one guard misleads readers about where the real check lives and would silently degrade if a future `DisplayMemory` implementation ever returned true for a one-past-end range.

**Suggested action.** Tighten to `prefill_address >= memory.size() - offset` (equivalently, require `prefill_address + offset < memory.size()` for the byte at that offset), or replace the hand-rolled guard with a `valid_range` check on the scan window, matching `:143`.

### DISP-05 — Low — `GetKey` discards out-of-range key codes and burns one poll; the Win32 text filter is wider than the ABI key cap

**Location:** `krcm/src/display/display_service.cpp:180-185`; ABI cap `krcm/include/krcm/display/display_abi.h:80`; Win32 filter `krcm/src/presenter/window_win32.cpp:516-517`

**Description.**

```cpp
const int key = display.get_key();                       // :181 — pops the code
if (key == kStatusNotReady && display.input_closed()) { return kStatusEndOfInput; }
if (key < 0 || key > kMaximumKeyCode) { return kStatusNotReady; }  // :184 — code lost
```

A queued code above `kMaximumKeyCode` (0x7FFE) is popped and discarded, and the guest is told "nothing queued" — one poll consumed, the key silently eaten, no counter or diagnostic. The boundary is reachable: the Win32 backend's `WM_CHAR` filter (`window_win32.cpp:517`) admits codepoints `32 .. 0xD7FF`, so any embedder that forwards a non-ASCII character as a key (e.g. CJK U+4E00..U+9FFF) pushes a code the service then discards. The two ends of the pipeline disagree about what a legal key code is.

**Suggested action.** Either (a) reject out-of-range codes at push time so the queue never holds one, or (b) keep the code queued and return a distinguishing status, and in all cases count/log the discard. Align the Win32 filter ceiling with `kMaximumKeyCode` (or document why it is wider).

### DISP-06 — Low — Duplicate `fit` knobs: `PresenterConfig::fit` silently overrides `WindowConfig::fit`

**Location:** `krcm/include/krcm/presenter/presenter.h:30-32`; `krcm/include/krcm/presenter/window.h:64-66`; override at `krcm/src/presenter/presenter.cpp:119-120`

**Description.** `PresenterConfig` carries both a full `WindowConfig window;` (`presenter.h:30`) and its own `bool fit = true;` (`:32`, "Letterbox the content to its own aspect instead of stretching it."). The constructor does:

```cpp
WindowConfig window = config_.window;
window.fit = config_.fit;      // :120 — outer always wins
```

An embedder that sets `config.window.fit = false` (the natural place, since `WindowConfig` is the window's own struct and its doc is the normative one) is silently overridden by the default `PresenterConfig::fit = true`. Two knobs for one behaviour, with the less specific one always winning and no documentation of precedence.

**Suggested action.** Keep one source of truth — delete `PresenterConfig::fit` and use `config.window.fit`, or delete `WindowConfig::fit` and document it as set only by the presenter. If both must stay, document the precedence at `presenter.h:32`.

### DISP-07 — Low — Non-BMP text input is mishandled by both window backends (SDL garbles, Win32 drops)

**Location:** `krcm/src/presenter/window_sdl2.cpp:26-41` (used at `:259-261`); `krcm/src/presenter/window_win32.cpp:516-517`

**Description.** The SDL2 decoder handles 1–3-byte UTF-8 and otherwise returns the raw lead byte:

```cpp
// The first Unicode code point of an SDL_TEXTINPUT payload, 0 when empty.   // :26
...
return lead;                                                                  // :40
```

A 4-byte sequence (any non-BMP character, e.g. an emoji) yields its lead byte (0xF0–0xF7) as if it were the code point — the comment overstates what the function does. The Win32 backend takes the opposite approach: `WM_CHAR` filters `codepoint >= 32 && codepoint < 0xD800` (`window_win32.cpp:517`), so surrogate halves — and therefore every non-BMP character — are dropped with no pairing logic and no signal. Same user action (typing a emoji), two backends, two different wrong outcomes, and neither is documented.

**Suggested action.** Decide the family behaviour (the embedded font is ASCII-only, so dropping is defensible — but then both backends should drop *explicitly* and the comments should say so). At minimum: fix the `first_codepoint` comment, and on Win32 pair surrogate halves or document the BMP-only limit.

### DISP-08 — Low — SDL2 backend calls `SDL_Quit()` unconditionally, tearing down SDL state the host may own

**Location:** `krcm/src/presenter/window_sdl2.cpp:108`, `:118-120`, `:146-151`

**Description.** `open()` initialises video (`:108 SDL_Init(SDL_INIT_VIDEO)`), and on `SDL_CreateWindow` failure calls `SDL_Quit()` (`:119`); `close()` calls `SDL_Quit()` whenever a window exists (`:150`). `SDL_Init` is refcounted, but `SDL_Quit` is not: if the host application has initialised SDL for any other subsystem (audio, game controllers), the presenter's window close or a failed window open shuts down the host's entire SDL state. The presenter is a library; owning global SDL teardown is an integration hazard that is invisible from its headers.

**Suggested action.** Track whether this backend performed the init (check `SDL_WasInit(SDL_INIT_VIDEO)` before `SDL_Init`, or an `owns_sdl_` flag) and call `SDL_Quit()` only when owned; alternatively document in `window.h`/`presenter.md` that the SDL2 backend assumes exclusive SDL ownership.

### DISP-09 — Low — `TextWindowPolicy` does not refresh the window resize unit after a runtime font-scale change

**Location:** `krcm/src/presenter/text_window.cpp:40-57` (gate `:42`, `set_resize_unit` `:47-48`); runtime API at `krcm/src/presenter/presenter.cpp:137-145`, `krcm/include/krcm/presenter/presenter.h:90`; resize-unit semantics at `krcm/include/krcm/presenter/window.h:90-94`

**Description.** `Presenter::set_font_scale` is a public runtime knob (it clamps, stores, and forces a full repaint via `has_text_ = false`, `presenter.cpp:137-145`; exercised at runtime by `test_presenter.cpp:461-475`). `TextWindowPolicy::apply()` re-applies the window's drag-resize unit only when:

```cpp
if (!applied_ || text_ != last_text_ || locked != locked_) {   // :42
    ...
    presenter_.set_resize_unit(presenter_.text_cell_width(),
                               presenter_.text_cell_height());  // :47-48
```

Font scale is not in the gate. After a scale change, `snap_to_natural_size()` (`:54-56`, runs on every `apply()` while text is shown) does correct the window *size* with the new metrics (`:60-62`), but the OS resize *step* stays at the old cell dimensions until the guest next writes text or the grid lock toggles — the window then snaps to non-multiples of the new cell size mid-drag. Minor UX inconsistency, but it is a public-API path with a one-line fix. (Adjacent context: `gaps.md:129` G-214's residual note keeps the *standalone VM presenter's* font scaling separate from krdbg settings — that is about config plumbing, not this staleness; this finding is not a re-report of G-214.)

**Suggested action.** Include the current cell metrics (or a font-scale stamp) in the `apply()` change condition, e.g. compare `presenter_.text_cell_width()/height()` against the last applied unit.

### DISP-10 — Low — Test coverage gaps: `required_words(ReadLinePrefill)` unasserted; unknown-command-with-words untested

**Location:** `krcm/tests/unit/test_display_service.cpp:60-75`, `:77-83`

**Description.** The canonical word-count test asserts commands 0–13 (INFO through GET_CURSOR) but omits command 14, `ReadLinePrefill` (`required_words == 3`, `display_service.cpp:46-47`) — the newest command and the one with the most intricate validation. The unknown-command test covers only the benign shape:

```cpp
CHECK(fixture.call(static_cast<Command>(15), 0) == kStatusUnknownCommand);   // :79
```

so the `(unknown, words != 0)` path — exactly the divergence in DISP-01 — has no test. Both gaps are the reason DISP-01 and the `ReadLinePrefill` count could drift silently.

**Suggested action.** Add `CHECK(fixture.required_words(ReadLinePrefill) == 3)` (or the table's equivalent) and a `fixture.call(static_cast<Command>(15), 2)` case asserting `kStatusUnknownCommand` once DISP-01 is fixed.

### DISP-11 — Low — `glyphs.h` comment claims the renderer substitutes `'?''; it does not — out-of-range codes draw as nothing

**Location:** `krcm/src/presenter/glyphs.h:16-17`; actual behaviour `krcm/src/presenter/content.cpp:62-63`, `:84-89`; test evidence `krcm/tests/unit/test_presenter.cpp:727-728`

**Description.**

```cpp
// Printable ASCII only; a code outside the range draws as nothing (the renderer
// substitutes '?' the way a terminal does).        // glyphs.h:16-17
```

The main clause is right; the parenthetical is wrong. `EmbeddedGlyphSource::glyph_bitmap` returns `nullptr` for out-of-range codes (`content.cpp:85`), `draw()` returns without drawing (`content.cpp:62-63`), and no `'?'` substitution exists anywhere in the renderer (`test_presenter.cpp:727-728` asserts `glyph_bitmap(0) == nullptr` and `glyph_bitmap(200) == nullptr`). The comment describes terminal behaviour the presenter deliberately does not implement. Risk: a maintainer "fixes" `draw()` to match the comment and breaks the golden PPMs, or wastes time hunting for a `'?'` that never appears.

**Suggested action.** Delete or correct the parenthetical (e.g. "…draws as nothing; unlike a terminal, no '?' is substituted").

### DISP-12 — Low — Stale adoption/naming comments: `surface.h` says nothing adopts `Surface`; a CMake check still calls the package `krc-display`

**Location:** `krcm/include/krcm/display/surface.h:28-29`; `krcm/cmake/CheckDisplayPackage.cmake:3`, `:139`

**Description.** Two stale claims:

1. `surface.h:28`: "Nothing adopts it yet: the 16-bit machines are text-only, so this is the API and its tests." The presenter's text pipeline *does* adopt `Surface` internally — `content.h` includes it, `Presenter::Impl::presentation_` is a `Surface`, and `presenter.cpp` calls `set_mode`/`clear` (`:325-326`), `flip` (`:353`) and reads `front()`/`width()`/`stride()` (`:360`, `:386-387`). The narrower claim in `display-abi.md:354` ("no VM adopts it yet") is still accurate; the header's unqualified "Nothing adopts it yet" is not, and its stated reason (text-only machines) ignores the library's own consumer.
2. `CheckDisplayPackage.cmake:3` ("consumer evidence for krc-display") and the failure message at `:139` ("the installed krc-display package configured…") use the pre-merge package name; the target installed and consumed is `krcm::display` (per ADR 0063's history, `krc-display` is the old name).

**Suggested action.** Update both comments to name the actual adopter (`krcm::presenter` text pipeline) and the current package/target names.

## Checked, no issues found

- **ABI constants** (`display_abi.h`): `kAbiVersion = 3`, the six statuses, `kMaximumCellCode`/`kMaximumKeyCode`/`kMaximumFieldValue` and the command enum all match `display-abi.md` §3/§5 exactly.
- **Address/length validation** in every command handler: buffers checked with `valid_range` or the strict `count > size - address` pattern before use; `PutString`, `ReadLine`, `ReadLinePrefill` capacity and width checks match spec §6.
- **SET_GRID** (`display_service.cpp:194-202`): geometry validation, fixed-policy mismatch → `kStatusGridFixed` (-5), lock-only change still applied — matches spec §6.12 (`display-abi.md:275-289`); GET_CURSOR returning row/column/visibility with no lock field matches §6.15 (`:305-308`), and §6.12's "read back with INFO" is what INFO does.
- **Editor key filtering** (`text_display.cpp:329-338`): documented deliberate design at `:330-331`; `close_input()` partial-line delivery at EOF is per ADR 0064 decision 2.
- **`screenshot_ppm`** aliasing is documented (`presenter.h:142-145`) and the colour mask strips alpha correctly; not a bug.
- **Win32 input**: `WM_MOUSEWHEEL` maps cleanly to a wheel event; `WM_CHAR`/`WM_KEYDOWN`/`WM_KEYUP` mapping is consistent with the neutral event model (the non-BMP gap is DISP-07).
- **SDL2 wheel**: handled as a separate `SDL_MOUSEWHEEL` event (`window_sdl2.cpp:283-293`), not via button events; the X1/X2→Middle mapping (`:277-281`) is lossy but defensible — the ABI button mask has no X1/X2 and dropping events would be worse.
- **CMake**: `krcm/CMakeLists.txt` (backend selection, font-data installation, warnings-as-errors) is clean; `krcm-config.cmake.in` is clean; `tests/CMakeLists.txt` registers rows thoroughly; `CheckPresenterGolden.cmake` (SHA256 golden comparison with regeneration guidance) and the remaining Check* scripts fail loudly with context.
- **Font pipeline**: `fonts/embed_glyphs.py` is the provenance generator for `glyphs.cpp`; `CheckPresenterAssets.cmake`/`CheckPresenterPackage.cmake` keep the generated data and the public `EmbeddedGlyphSource` API consistent.
- **Boundary skims**: `krcm/src/vmcli/` is a header-only INTERFACE library with no display coupling; `krcm/src/app/` does not touch the display stack (VMs wire it); `krcm/src/surface2/` (workstream R) contains only CLI plumbing consistent with presenter defaults.

## gaps.md confirmation

No open display-stack gaps exist in `gaps.md`, and none of the findings above re-report a listed item:

- **G-002 / G-023** (display-related) were fixed earlier; **G-201–G-207** closed 2026-12-02.
- **G-208** (ARM64 gate, `gaps.md:124`) is context only: ARM64 testing is suspended per the 2026-12-01 note, and no ARM64-specific defect is claimed here — all findings are platform-neutral source facts, with DISP-02/DISP-07/DISP-08 being the Windows-vs-Linux divergences a future ARM64/Linux run would exercise.
- **G-214** (`gaps.md:129`) concerns krdbg settings plumbing and is explicitly noted as *not* the same issue as DISP-09.
- **G-213** (`gaps.md:128`, krdbg presentation preferences) is debugger-side and out of scope.

## Verdict

Ship-quality layer with no Critical or High defects. The three Medium items are worth scheduling before the next display-stack change: DISP-01 is a one-line contract fix with a test to match, DISP-02 restores the documented cross-platform knob, and DISP-03 removes a silent, sticky failure mode that contradicts the tree's fail-loudly convention.