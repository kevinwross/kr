# In-VM debugger: the `dbg` command

**Status:** approved direction, owner decisions 2026-12-02; implemented by milestones
D1–D4 below and shipped as `<vm> dbg`. This document owns the design; the Progress
section records the completion, and the developer-facing guide is
[`debugger/docs/KRDbgUserGuide.md`](../debugger/docs/KRDbgUserGuide.md).

## Decisions

- **`dbg` is a command**, not an optional word: `kr32 dbg <image>`,
  `kr216 dbg <image>`, `kr232 dbg <image>`,
  and source debug via `--load <source> --toolchain <prefix>`. This keeps surface 2's
  "verbs are commands" rule (cli-contract.md §2, P8) and avoids a second spelling for
  the same execution.
- **Ship it in every VM.** Each VM executable links the krdbg surface and its own
  adapter, so the release archive's `bin/` executables host the debugger. `krdbg_demo`
  is reduced to the headless/screenshot test harness; it stops being the debugger's
  only host.

## State at approval (2026-12-02, before D1) — historical

These measurements describe the tree before the debugger was embedded. D1–D4
below record its completion; the current state is `<vm> dbg`, the shared krdbg
surface linked into each VM executable.

- `krdbg` is a library set: `krdbg_core`, `krdbg_kdbg`, `krdbg_host`, `krdbg_ui`, the
  win32/SDL2/null platform layer, and three adapters (`krdbg_kr32`, `krdbg_kr216`,
  `krdbg_kr232`) that link the VM cores.
- The VM executables link only `krcm::app_entry` plus their own app/core; no VM links
  any `krdbg_*` target today.
- `krdbg_demo` is the only debugger host: it implements `krdbg::IHostServices` itself
  (`debugger/apps/demo/main.cpp`, ~1,700 lines) with the settings, file picker,
  compile/load, assembler and UI service objects.
- `debugger` is configured **after** the VMs (`KR_COMPONENTS` order) and its adapters
  depend on the VM cores, so a VM executable cannot link an adapter target as the
  tree stands.
- The display and fault-report code live in the VM's engine; the adapters load a
  container image into an `IDebugTarget`. The KR32OS sources are retained, but
  neither the `dbg` command nor the runner loads an OS or BIOS image.

## Current surface 2 shape

```
<vm> dbg [<image>] [debugger options]
<vm> dbg --load <source> [--toolchain <prefix>] [debugger options]
```

Debugger options: `--load <path>`, `--toolchain <prefix>`, `--source-root <dir>`,
`--break-line <n>`, `--run <n>`, `--frames <n>`, `--headless`,
`--no-stop-at-main`, `--print-status`, `--dap`, `--http <port>`, `--no-viewer`,
`--http-allow-writes`. `--load` builds for the VM whose
executable was invoked; there is no `--target` option. The family execution and
presentation options (`--display`, `--serial-input`, `--fs-root`, `--max-steps`,
`--screenshot`, …) stay in the shared option table and are parsed for `dbg`, but
the embedded debugger does not forward them, so they have no effect on a session
(`--screenshot` writes no file); the debugger page shows the controls it honours.
Use `vm` for run-time controls and `krdbg_demo` for the screenshot/headless
harness. `--dap` serves the Debug Adapter Protocol over stdio and owns stdout.
`--http <port>` serves the loopback HTTP debug API on `127.0.0.1` with a bearer
token from `KRDBG_HTTP_TOKEN` or the ready line (see
`debugger/docs/http-debug-api.md`); it is mutually exclusive with `--dap` and
opens only the passive output-only viewer unless `--no-viewer` is given.
A `dbg` command takes at most one image; a second positional argument is rejected
with the one-line 125 diagnostic.

**Default source root.** For `<vm> dbg` the default is the collection/prefix root
that owns the executable: `<repo>/bin`, `<repo>/bin/debug`, or an installed
prefix (`bin/` beside `share/krc/sysroot`). A tree-built `krdbg_demo` defaults to
the checkout root. `--source-root <dir>` overrides it; it selects where recorded
paths resolve and does not rewrite them. Help and `--dump-schema` print
`--source-root` as `default: collection/prefix root`.

Exit policy for the debugger path (add to cli-contract §5): window closed by the user
or `--frames` reached → 0; unreadable image / failed build / failed load → 125; a
debugger-internal failure names itself and returns 125; the guest's own status is
not the process status of a debug session.

## Architecture

1. **Split the debugger component.** New `debugger/surface/` configured *before* the
   VMs in `KR_COMPONENTS`, owning `krdbg_core`, `krdbg_kdbg`, `krdbg_host`,
   `krdbg_ui`, the platform libraries and a new `krdbg_embed` library extracted from
   the demo's host services. No VM dependency; it may depend on `krc` and `krcm`.
2. **Adapters belong to their VM.** Move `debugger/adapters/krX/*` sources and
   headers under `vm/krX/src/adapter/` and define `krX_debug_adapter` in the VM's
   CMakeLists (links `krdbg_core`/`krdbg_kdbg` + `krX_core`). The VM executable then
   links `krdbg_embed`, the platform layer and its own adapter; the debugger
   component later keeps only the demo/settings/tests and links the adapter targets
   that now exist.
3. **Embedded host.** `krdbg_embed` takes an adapter's `LoadedProgram` and runs the
   existing `krdbg::Host`/`IHostServices` loop with: the VM's adapter, the platform
   window, the VM's settings document, and no compiler unless a toolchain prefix is
   supplied (then `krc::toolchain`, already linked by `krdbg_host`, builds sources).
   File-picker/demo states stay in the demo.
4. **KR32OS debug is retired.** The former `dbg os` path is removed with the
   embedded images; `kr32os/` remains source for future OS work and no adapter
   exposes an OS loader.
5. **Release.** The archive's three VM executables carry the debugger. On Windows the
   platform is the win32 window; on Linux VMs need the SDL2 window layer and the
   archive must either bundle the SDL2 runtime or document it (`ldd` measurement and
   `verify-release` unpack check). Archive size and file count are re-measured into
   `migration.md` §7.2 after D4.

## Milestones

| Milestone | Work | Exit |
|---|---|---|
| **D1 — surface split** | `debugger/surface` component before VMs; libraries move; demo still builds; CMake presets and gates unchanged | Full gates green with no behaviour change |
| **D2 — embedded host** | extract the demo's host services into `krdbg_embed`; `krdbg_demo` keeps only its synthetic states/screenshots; debugger tests green | Debugger rows unchanged (24), demo goldens byte-identical |
| **D3 — adapters and `dbg`** | adapters move under the VMs; each VM links surface+adapter; surface 2 `dbg` command (model/parse/help/schema/contract); per-VM `dbg --headless --frames 1` smoke rows; `os` debug row | `kr32 dbg`, `kr216 dbg`, `kr232 dbg` load and run headless; schema golden re-recorded; row counts updated in `scripts/row-counts.tsv` |
| **D4 — release and docs** | VMs shipped with the debugger; release verifier proves `dbg --headless` from the unpacked archive; README/contract/migration §7.2 updated | Windows + Linux release archives rebuilt and verified; six gates green at the new row counts |

## Risks

- **Link cycle / ordering.** Adapters depend on VM cores and VMs depend on adapters;
  the split in (1)/(2) is what avoids a cycle. Verified by a configure on each
  platform before the `dbg` rows are added.
- **Interactive testing.** The rows must drive the debugger headlessly
  (`--headless --frames N`; the `krdbg_demo` harness also writes `--screenshot`), or
  CI cannot test the window; the window itself stays a manual check.
- **Release growth.** The debugger UI plus fonts and the compiler-facing host code
  enter three executables; D4 measures the archive and records it rather than
  assuming it is acceptable.
- **Demo retirement scope.** The demo's synthetic states, settings UI and screenshot
  goldens stay as the debugger's test harness; only its role as the only host
  changes. Its kr16 option is already gone (P7).

## Progress

- **D1 complete (2026-12-02).** `debugger/surface` is a component configured before
  the VMs (`krcm krc debugger/surface vm/kr216 vm/kr232 vm/kr32 debugger`); it owns
  the core/kdbg/host/ui/platform libraries and publishes the window target through a
  cache entry. `debugger` keeps the adapters, demo, settings CLI and tests and adds
  the surface itself for a standalone configure. `KR_WITH_DEBUGGER=OFF` now removes
  both entries (and `KR_WITH_KR32=OFF` removes kr32, which the registry previously
  missed). Windows Debug and WSL Debug gates: **1186/1186 each**, row table
  asserted — no behaviour change.

- **D2 complete (2026-12-02).** The demo's host and render loop are callable in
  process: `krdbg/include/krdbg/embed.h` declares
  `krdbg::embed::run(std::span<const std::string_view> arguments)` with the
  `krdbg_demo` grammar after the program name. `debugger/apps/demo/main.cpp` holds
  the implementation and builds as the `krdbg_embed` static library; the demo
  binary is `apps/demo/entry.cpp`, a thin wrapper that forwards `argv`. Numeric
  options parse through a copied `std::string`, because a span carries no
  terminator. The demo's synthetic states, screenshots and `--headless` paths — its
  harness role — are unchanged.

  Measured: debugger rows **23/23** (`krdbg_*`; the 24th is the platform-boundary
  row) and the demo frame hash `61A0150C361E3C13` still matches its goldens;
  Windows Debug and WSL Debug gates **1186/1186** each with the row table asserted.

- **D3 complete (2026-12-02).** Surface 2 has the `dbg` command and its nine session
  options, with the schema golden re-recorded and the contract updated (command table,
  4.8 option table, debugger exit policy). Each adapter moved to its VM
  (`vm/krN/src/adapter/`), and each VM executable builds a VM-local `krN_embed` from
  the shared entry and links it through its app library, so the `dbg` command runs the
  debugger in process: `kr32 dbg <image>`, `kr216 dbg <image>`, `kr232 dbg <image>`,
  and `--load <source> --toolchain <prefix>` all work, headless or
  windowed. Four smoke rows drive the same host as the window:
  `kr32_dbg_headless_image`, `kr216_dbg_headless`,
  `kr232_dbg_headless`; the row table is now 1190 default / 1188 sanitizer.

  Two issues the switch exposed: the adapters did not inherit their VM's
  path-mapping flags, so the kr232 binary carried `kr232/src` in a dependency-scanner
  command line (fixed by linking the VM warning interface and disabling C++20 module
  scanning on the new targets); and the VM app libraries needed the embedded entry as
  a PUBLIC link so the app tests link it too.

  Measured: Windows Debug **1190/1190**, Linux Debug **1190/1190**, sanitizer
  **1188/1188**, row tables asserted. `krdbg_demo` is a thin wrapper around the same
  entry and remains the screenshot/headless harness; its goldens are unchanged.

- **D4 complete (2026-12-02).** The release archive ships the debugger inside the three
  VM executables (no separate debugger binary). `scripts/verify-release.ps1`/`.sh` now
  prove it from the unpacked archive alone: each of `kr32`, `kr216`, `kr232` runs
  `dbg --headless --frames 1` and renders the debugger, then the packaged toolchain
  compiles, links and runs a guest. Both platforms' verifiers are byte-identical across
  two builds: Windows archive 11.26 MB / 130 files (10.08 MB before the debugger),
  Linux 8.66 MB (6.49 MB before). The Linux VM executables link the SDL2 window layer,
  so the Linux archive requires `libSDL2-2.0.so.0`; the Windows binaries use the Win32
  layer. `krdbg_demo` is a thin wrapper around the same entry and remains the
  screenshot/headless harness; its goldens are unchanged.

  **Final gates, all six configurations at the new row counts:** Windows Debug and
  Release **1190/1190**, Linux gcc Debug and Release and clang **1190/1190**, Linux
  ASan/UBSan **1188/1188**, every gate asserting `scripts/row-counts.tsv`; the frozen
  parity corpus is **216/216 byte-identical**.

  **Goal exit:** every VM executable hosts the krdbg surface (`<vm> dbg <image>`,
  `--load <source> --toolchain <prefix>`), the debugger is linked into
  and shipped with each VM including the release archive, `krdbg_demo` is the test /
  screenshot harness, and the contract, help, schema golden, tests, gates, release
  archive and docs reflect it.

## Defaults

- **Toolchain:** without `--toolchain`, the VM looks beside its executable for a
  collection (`bin/`, `bin/debug/`) or an installed prefix that has `krc`, `krld`
  and `share/krc/sysroot`. The canonical collections stage the sysroot, so loading a
  source from the debugger window works with no flags. The `kr216` runtime sources
  are staged the same way and the build chain links them.
- **Load directory:** the LOAD dialog and the source roots start at the project root —
  the nearest ancestor of the executable holding `CMakePresets.json` or
  `migration.md` — falling back to the executable's directory.
- **Target:** a source loaded in a VM's `dbg` builds for that VM, not for `kr32`
  by default.
