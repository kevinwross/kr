# Debugger performance baseline and hot-path notes

Measurement tooling and recorded numbers for the debugger's startup and paint
paths. The numbers are evidence, not a gate: no test asserts on wall time. The
repeatable entry point is `scripts/bench-debugger.ps1` (Windows Developer
PowerShell); `scripts/bench/debugger_bench.cpp` is the render-loop harness it
compiles against the configured build tree.

## What is measured

The script has two layers because the debugger has two costs a user feels:

- **Process rows** — one `krdbg_demo --headless` launch per sample. This is
  process start, settings/toolchain discovery, image load, debug-info parse,
  the first frame paint and process exit. Reported as the median of several
  launches; the first (cold) launch is discarded.
- **Microbench rows** — a render loop on `DebuggerSurface` through the real
  `krdbg_ui`/`krdbg_core` libraries and the header-only `TestScene` harness.
  This isolates per-frame paint cost from process startup:
  - `render_idle`: loaded scene, static PC (the common paused state)
  - `render_large_source`: loaded scene whose SOURCE pane holds 20,000 lines
  - `render_com_scrollback`: loaded scene with 5,000 lines of COM output
  - `render_display_dirty`: DISPLAY tab open, one cell changes per frame
  - `tick_and_render`: running scene, `tick()` + `render()` per frame

```powershell
# In a Developer PowerShell, from the repo root:
pwsh scripts/bench-debugger.ps1 -BuildDir build/windows-msvc-debug -Runs 9
pwsh scripts/bench-debugger.ps1 -SkipProjectBuild -SkipMicrobench   # process rows only
pwsh scripts/bench-debugger.ps1 -Out perf-after.tsv                 # diffable TSV
```

The project rows need a `krc` install (`bin/debug`); cold and cached rebuild
times are separate rows so the build-cache hit rate is visible as a ratio. The
microbench needs `cl.exe` on `PATH`; without it the script prints `SKIP`.

## Baseline vs after (Windows x64, MSVC Debug, 2026-12-05)

Interleaved A/B, median of 6 runs x 100 frames per scenario, same machine and
build tree; `before` is `3e46469`'s `surface.cpp`, `after` is this change, and
both binaries were run alternately in the same session so machine load cancels
out.

| microbench row            | before ms/frame | after ms/frame | delta  |
| ------------------------- | --------------: | -------------: | -----: |
| `render_idle`             |           12.29 |          11.72 |  -4.6% |
| `render_large_source`     |           39.70 |          15.04 | -62.1% |
| `render_com_scrollback`   |           30.35 |          19.90 | -34.4% |
| `render_display_dirty`    |           19.59 |          18.81 |  -4.0% |
| `tick_and_render`         |           19.26 |          18.49 |  -4.0% |

These are unoptimised MSVC **Debug** builds: the absolute milliseconds matter
less than the row-to-row ratio and the before/after direction. A Release build
is several times faster; the code paths removed below stay removed regardless
of optimisation level.

Process rows of the same tree (median of 3 launches, Debug; process start is
most of each number and the first-frame paint gain is a few milliseconds):

| process row        | ms    |
| ------------------ | ----: |
| `startup_empty`    | 34.73 |
| `startup_display`  | 42.06 |
| `load_kr32`        | 85.74 |
| `load_kr216`       | 53.95 |
| `load_kr232`       | 101.56 |

Native project rows (9 translation units, `kr32`, `-O2`, toolchain `bin/debug`):

| project row              | value  |
| ------------------------ | -----: |
| `project_build_all`      | 737.7 ms |
| `project_rebuild_cached` | 455.5 ms |
| `project_cache_hit_rate` | 100 %  |

The cached rebuild recompiles no object (`*.kro` stamps unchanged) and the
object-cache manifest verifies; the remaining time is project parse, cache-key
identity walks and the link step, not compiler work. That link/identity share is
the next thing to measure, and it lives in `debugger/src/host/project_builder.cpp`
(outside this batch's write scope).

## Bottlenecks found and fixed

All fixes are in `debugger/src/ui/surface.cpp` and only remove recomputation;
they produce the same rows, order and pixels (the existing `krdbg_unit` golden
rows still match).

1. **The SOURCE pane copied the whole file every frame.** `panel_rows()` asked
   `lines_for(Source)`, which returns `source_state.text` *by value*, just to
   read `.size()`. The scroll update did that twice per frame (once from the
   panel, once from `draw_scrollbar`). For a 20,000-line file that is a full
   deep copy of ~20k `std::string`s per frame; it is now `text.size()`.
   `panel_rows(Com)` had the same shape and now counts the scrollback instead
   of building `com_display_lines()`.

2. **The COM scrollback was copied up to four times per frame.** `poll_com`,
   `draw_com_panel`, `draw_panel` and `draw_scrollbar` each rebuilt the body
   rows to learn the row count. `draw_com_panel` now builds the rows once,
   hands them to `draw_panel`, and `draw_panel` derives the scroll content from
   that list; `draw_scrollbar` uses the geometry the caller already set.

3. **VARIABLES, STATE and MEMORY built their rows twice per frame** (once for
   the row count, once to draw). Each panel now builds its rows once and passes
   the count to `update_scroll(panel, count)`.

4. **The DISASSEMBLY window was decoded on every frame.** Every render
   re-decoded the 512-byte window (up to 128 instructions, each with its
   comment string rebuilt) even when the PC had not moved. The window is now
   cached under `(program, pc, anchor, end, alignment, variable-length)` plus a
   64-bit digest of the code bytes; the digest extends a few bytes past the
   window so the bytes an edge instruction reads are part of the key. A
   self-modified instruction, a memory edit through the debugger or a reload
   therefore still re-decodes, while an idle frame does no decode work. This is
   the `render_idle` gain.

## Remaining work (not done here)

- The full-frame `Canvas` paint (every glyph is rasterised from the embedded
  font on every frame) is still the largest single cost of an idle frame and is
  outside this batch: it would need a dirty-region pass over the whole surface,
  not just the DISPLAY cell diff.
- A cached project rebuild still measures ~455 ms with a 100% object-cache hit:
  the time is project parse, per-unit cache-key identity walks
  (`include_identity`/`runtime_identity`/`toolchain_identity` in
  `debugger/src/host/project_builder.cpp`) and the link step. Memoising the
  identity digests within one build should be the next project-cache fix, but
  the project builder is owned by another batch in this tree.
- Process startup is dominated by settings discovery/scene setup in
  `debugger/apps/demo/main.cpp`, not by the surface.
