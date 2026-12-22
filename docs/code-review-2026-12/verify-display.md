# Verification: display-stack review findings vs HEAD

**Date:** 2026-12-22T14:40:19-08:00
**Verifier:** verify-display (delegated by lead)
**Mode:** read-only; no builds or tests run. Source inspection plus read-only `git diff`/`log`.
**Baseline:** review of 2026-12-10 at `85f607e` ([display-krcm.md](display-krcm.md)).
**Current:** `main` at `1cdb6b0aad6373c1991e728701f74961ca8228e6` (156 commits later).

## What changed since the review

`git diff 85f607e..HEAD` over the display/presenter trees touches **only** the display
service and ABI headers — the ABI v4 text-display viewport work (commit `5f2881e`):

- `krcm/src/display/display_service.cpp` (+43), `krcm/include/krcm/display/display_service.h`
  (+3/-1), `krcm/include/krcm/display/display_abi.h` (+19/-4, `kAbiVersion` 3→4, commands
  `SetViewport=15`, `GetViewport=16`, `ResetViewport=17`, `struct Viewport`),
  `krcm/include/krcm/display/text_display.h`, `krcm/src/display/text_display.cpp`.
- Tests: `test_display_service.cpp` (+132), `test_display_text.cpp` (+218),
  `display_parity_matrix.h`, `display-abi.md` (+599/-…), `krcm-config.cmake.in`.

**`krcm/src/presenter/` and `krcm/include/krcm/presenter/` have a zero-line diff** — every
presenter finding cites unchanged code at unchanged line numbers. `surface.h` and
`CheckDisplayPackage.cmake` are also unchanged.

## Verdict table

| ID | Severity | Verdict | Current location |
|---|---|---|---|
| DISP-01 | Medium | STILL VALID (line drift) | `display_service.cpp:61-63`, `:54-55`, `:268` |
| DISP-02 | Medium | STILL VALID (no drift) | `window_win32.cpp:94`, `:110`, `:313` |
| DISP-03 | Medium | STILL VALID (no drift) | `presenter.cpp:324`, `:330`, `:353`, `:375-380` |
| DISP-04 | Low | STILL VALID (line drift) | `display_service.cpp:160-161`, `:165` |
| DISP-05 | Low | STILL VALID (line drift) | `display_service.cpp:191-196`; `display_abi.h:85` |
| DISP-06 | Low | STILL VALID (no drift) | `presenter.h:30-32`; `presenter.cpp:120` |
| DISP-07 | Low | STILL VALID (no drift) | `window_sdl2.cpp:26-41`; `window_win32.cpp:517` |
| DISP-08 | Low | STILL VALID (no drift) | `window_sdl2.cpp:108`, `:119`, `:150` |
| DISP-09 | Low | STILL VALID (no drift) | `text_window.cpp:42`, `:47-48` |
| DISP-10 | Low | STILL VALID (line drift) | `test_display_service.cpp:60-78`, `:80-86` |
| DISP-11 | Low | STILL VALID (no drift) | `glyphs.h:16-17` |
| DISP-12 | Low | STILL VALID (minor citation fix) | `surface.h:28-29`; `CheckDisplayPackage.cmake:2`, `:139` |

**Counts: 12 STILL VALID, 0 FIXED, 0 PARTIAL, 0 NO LONGER APPLICABLE.** No finding changed
status; four shifted line numbers, one citation corrected.

## Evidence per finding

### DISP-01 — unknown-command word-count gate: STILL VALID (line drift)

The gate is unchanged, only shifted by the +6 lines the viewport cases added to
`required_words`:

- `display_service.cpp:61-63` — `if (words != required_words(command)) { return
  kStatusBadArgument; }` still runs **before** the dispatch switch.
- `display_service.cpp:54-55` — `required_words` still falls through to `return 0;` for an
  unknown command (the new `SetViewport/GetViewport/ResetViewport` cases occupy `:48-53`).
- `display_service.cpp:268` — `return kStatusUnknownCommand;` is still reachable only when
  `words == 0`.
- The contract texts are unchanged in substance: `display_service.h:53-55` ("words must equal
  `required_words(command)` **for a known command**; … an unknown command is
  `kStatusUnknownCommand`") and `display-abi.md:108-109` ("An unknown command MUST answer
  `-3` rather than trap" — unconditional).

One nuance from ABI v4: commands 15–17 are now *known*, so the divergent input is now any
command number ≥ 18 with `words != 0` (e.g. `(18, 2)` answers `-1`, not `-3`). The defect is
identical.

### DISP-02 — Win32 ignores `WindowConfig::fit`: STILL VALID (no drift)

`krcm/src/presenter/` has a zero-line diff since the review. `window_win32.cpp:94`
(`bool fit_ = true;`), `:110` (`fit_ = config.fit;`) and `:313` (unconditional
`fit_rect(image_width_, image_height_, client_width, client_height)`) are exactly as cited;
`fit_` remains dead state. The SDL2 contrast (`window_sdl2.cpp:379-384`) is unchanged. The
ABI v4 viewport work did not touch the presenter, so it does not alter this behavior.

### DISP-03 — silent oversized-text drop / sticky blank: STILL VALID (no drift)

Presenter unchanged (zero-line diff), so both drop paths are exactly as cited:
`presenter.cpp:324` (`mode_valid` early return), `:330` (`last_text_ = std::move(next);
has_text_ = true;` before presentation), `:353` (`flip()`), `:375-380` (FrameView cap check
returns after state has advanced). Caps at `surface.h:35-36` and `frame.h:39-40` unchanged.
The ABI v4 viewport work altered no presenter code path. One citation refresh: the SET_GRID
validation the finding cross-references (`display_service.cpp:198` at review time) is now at
`display_service.cpp:209-211` and still validates against `0xFFFF`/`valid_geometry`, so the
reachability argument holds.

### DISP-04 — prefill scan guard off-by-one: STILL VALID (line drift)

`display_service.cpp:160-161` — the guard is verbatim unchanged
(`if (offset > memory.size() || prefill_address > memory.size() - offset)`), the read that
backstops it is now `:165`. The `DisplayMemory` contract it leans on is unchanged at
`display_service.h:15-16`. (The surrounding prefill block did gain viewport-relative width
checks at `:173-178`, but the guard itself was not tightened.)

### DISP-05 — `GetKey` discards out-of-range codes: STILL VALID (line drift)

`display_service.cpp:191-196` — the handler is verbatim unchanged; the discard is at `:194`
(`if (key < 0 || key > kMaximumKeyCode) return kStatusNotReady;` after popping at `:192`).
`kMaximumKeyCode` is unchanged in value but drifted to `display_abi.h:85` (was `:80`). The
Win32 `WM_CHAR` filter is unchanged at `window_win32.cpp:517`
(`codepoint >= 32 && codepoint < 0xD800`), so the two ends still disagree.

### DISP-06 — duplicate `fit` knobs: STILL VALID (no drift)

Presenter unchanged: `presenter.h:30-32` still carries both `WindowConfig window` and
`bool fit = true;`, and `presenter.cpp:120` still does `window.fit = config_.fit;` (outer
always wins).

### DISP-07 — non-BMP input mishandled: STILL VALID (no drift)

Presenter unchanged: `window_sdl2.cpp:26-41` still returns the raw lead byte at `:40` for
4-byte sequences; `window_win32.cpp:517` still drops everything ≥ 0xD800 with no surrogate
pairing.

### DISP-08 — unconditional `SDL_Quit()`: STILL VALID (no drift)

Presenter unchanged: `window_sdl2.cpp:108` (`SDL_Init(SDL_INIT_VIDEO)`), `:119` (quit on
window-creation failure), `:150` (quit on close) — all exactly as cited; no ownership flag
was added.

### DISP-09 — resize unit not refreshed after font-scale change: STILL VALID (no drift)

Presenter unchanged: `text_window.cpp:42` gate is still
`if (!applied_ || text_ != last_text_ || locked != locked_)` with `set_resize_unit` at
`:47-48`; font scale is still not in the condition.

### DISP-10 — test coverage gaps: STILL VALID (line drift)

`test_display_service.cpp` gained viewport coverage but both original gaps remain:

- The word-count table (`:60-78`) now asserts commands 0–13 **plus** the three new viewport
  commands (`:75-77`), but still **omits command 14, `ReadLinePrefill`** (`required_words ==
  3` at `display_service.cpp:46-47`).
- The unknown-command test (`:80-86`) was updated to `static_cast<Command>(18)` (since 15–17
  are now known) but still covers only the benign `words == 0` shape at `:82`; there is no
  `(unknown, words != 0)` case — the DISP-01 divergence remains untested.

### DISP-11 — `glyphs.h` comment claims `'?'` substitution: STILL VALID (no drift)

`glyphs.h:16-17` still contains the wrong parenthetical ("the renderer substitutes '?' the
way a terminal does"); the renderer behavior (`content.cpp:62-63`, `:84-89`) and the test at
`test_presenter.cpp:727-728` are unchanged.

### DISP-12 — stale adoption/naming comments: STILL VALID (minor citation fix)

Both files unchanged: `surface.h:28-29` still says "Nothing adopts it yet" (false — the
presenter text pipeline adopts `Surface`), and `CheckDisplayPackage.cmake` still names
`krc-display` at `:2` (the review cited `:3`; the comment text "consumer evidence for
krc-display" is on line 2) and `:139` (failure message). Note `krcm-config.cmake.in` did
change (+21/-…) in the viewport work, but neither cited claim lives there.

## Bottom line

No finding was fixed, partially fixed, or invalidated by the 156 intervening commits. The
ABI v4 viewport work (5f2881e) touched only the display service/ABI layer and left every
presenter-side defect (DISP-02, DISP-03, DISP-06…DISP-09) untouched at identical line
numbers; within the service it shifted line numbers for DISP-01, DISP-04, DISP-05 and DISP-10
without changing any cited behavior. The test suite grew viewport coverage but did not close
either DISP-10 gap. All three Medium findings (DISP-01, DISP-02, DISP-03) remain open and
worth scheduling.