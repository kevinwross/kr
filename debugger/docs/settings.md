# Settings

krdbg renders one schema-driven settings dialog over every component: the VM
capability provider, the compiler, linker and assembler providers, the
debugger's source settings, and the debugger's presentation preferences. This
page describes the files, format, layers, per-target defaults and the dialog's
own conventions. `PLAN.md` §4.10 is the design of record.

## Files

| File | Owner | Purpose |
|---|---|---|
| `--settings FILE` | the user | An explicit user document, used exactly as given. |
| `$KRDBG_SETTINGS` | the user | The environment equivalent of `--settings`. |
| `%APPDATA%\krdbg\settings.json` (Windows) | krdbg | The primary user document: the only settings file krdbg writes by default. |
| `$XDG_CONFIG_HOME/krdbg/settings.json` or `~/.config/krdbg/settings.json` (Linux/macOS) | krdbg | The same primary user document. |
| `%LOCALAPPDATA%\krdbg\settings.json` (Windows) | krdbg | The local-state fallback used when the primary user path cannot be written. |
| `$XDG_STATE_HOME/krdbg/settings.json` or `~/.local/state/krdbg/settings.json` (Linux/macOS) | krdbg | The same local-state fallback. |
| `<workspace>/.krdbg/user-settings.json` | krdbg | The workspace fallback, used when the workspace was configured explicitly (`--source-root` or `--project`), or as the last-resort fallback for interactive no-project startup (`kr232 dbg`) when the user paths cannot be written. |
| `<project>/.krdbg/settings.json` | the checkout | A project document: overrides that apply to this checkout. Read-only to the debugger; never written, and never used as a settings fallback. |

The user document's location is resolved deterministically, highest precedence
first:

1. `--settings FILE` (explicit);
2. `KRDBG_SETTINGS` (explicit);
3. the primary user config path (`%APPDATA%` / `$XDG_CONFIG_HOME` /
   `~/.config`);
4. the local-state fallback (`%LOCALAPPDATA%` / `$XDG_STATE_HOME` /
   `~/.local/state`);
5. `<workspace>/.krdbg/user-settings.json`, for an explicitly configured
   workspace; interactive no-project startup uses the current directory as its
   last-resort workspace when the profile paths are not writable.

An explicit path is used exactly as given: a failure to write it is reported and
is never silently redirected to another file. For the user paths, the highest
precedence candidate that exists is read; when no document exists yet the
primary path is the one the first save creates. A save tries the active path
first, then the local-state path, then the configured workspace path. The first
file that accepts the write becomes the active document for the rest of the
session, and the warning names the failed path, the reason and the file now in
use. If no candidate accepts the write the save is refused with a blocking
warning naming every path tried; `--set` then exits non-zero. The debugger never
writes a project document.

`--settings FILE` here is the debugger's own user-document override
(`krdbg_demo --settings ...`). The separate `krdbg_settings --settings
<file.json>` script contract below reads a JSON values file and does not change
the user document.

The user file is created lazily on the first successful `APPLY` or `--set`; its
parent directories are created with it. Starting krdbg never creates a file. A
missing file means "no user overrides", not an error; a malformed one is
reported by name and startup continues without that layer (the project document
and recent-project history still load).

The project file is discovered from the path being debugged: the first
`.krdbg/settings.json` found by walking up from the loaded source or image (or
the configured workspace/source root) to the filesystem root. The loaded path's
directory is the start when the path is a directory. Saving never touches the
project file. The dialog's `SAVE: PROJ` layer applies the change to the running
session, reports that the project file is read-only, and leaves the file's bytes
unchanged.

## Diagnostics

Settings-file activity is reported on stderr with a `krdbg: settings:` prefix:

- `using <path> (<origin>)` at startup names the active document and why it was
  chosen: `override` (`--settings`), `environment` (`KRDBG_SETTINGS`), `user`,
  `local` or `workspace`.
- `loaded <path>` after a document is read and `wrote <path>` after a save.
- `cannot write <path>: <reason>` when an explicit document cannot be written,
  or when no user-path candidate accepts the write. `--set` fails in that case.
- `cannot write <path> (<reason>); now using <fallback>` when a save falls
  through the user-path chain; the session then writes the fallback.
- `<path>: <error>` when a document is malformed; startup continues from the
  defaults and the file keeps its bytes until the next successful save.
- `no user settings location; changes are session-only` when the environment
  names no writable location at all.

## Format

One JSON document with a `shared` section and one section per stable target id
(`kr32`, `kr216`, `kr232`; a source load uses its build target):

```json
{
  "version": 2,
  "shared": {
    "values": {"cc.target": "kr232"},
    "origins": {"cc.target": "user"}
  },
  "targets": {
    "kr232": {
      "values": {"cc.optimization": "-O2", "dbg.source_roots": ["../krc"]},
      "origins": {"cc.optimization": "user", "dbg.source_roots": "user"}
    }
  }
}
```

- A descriptor carries a `scope`: `shared` for app-level settings (the one target
  selector, presentation preferences), `target` for everything that depends on
  the VM. An unset or unknown scope is `target`, so a new VM setting cannot
  become global by accident.
- Values are written to the section their descriptor's scope names. The user
  document's sections are sparse: a value still at its default is not written,
  so a later default change reaches an existing profile.
- `origins` are informational and written for diagnostics; the layer a document
  is loaded as (user or project) decides the dialog badge.
- A version-1 flat file (`{"version": 1, "values": ...}`) loads as the `shared`
  section and is rewritten in document form on the next save.
- A value id the current schema does not own is ignored on load. An unknown
  target section is retained as loaded and written back, so a newer host's
  targets are not destroyed by an older save.
- The user document also carries the debugger's recents as a top-level
  `"recent_entries"` array of `{ "kind": "project"|"source"|"image", "path":
  ..., "target": ... }`, newest first, at most five unique `(path, target)`
  identities. A project entry stores the project document, not just its root;
  unresolved roots may keep an empty target until located. Recents are host
  history, not an editable setting: they never appear in the settings dialog
  and the project settings document (`.krdbg/settings.json`) never carries
  them. Only interactive actions record them: project open/edit, migration, a
  successful interactive source/image load and Build & Debug; headless, DAP,
  tests and startup CLI loads do not. A file without `recent_entries` migrates
  its old `"recent_projects"` project-root list on read; the derived
  `recent_projects` field is still written for compatibility when entries
  exist. A missing field is an empty history; a file with no history writes no
  field. See [`projects.md`](projects.md).
- Files are UTF-8 JSON. Section and value order in the file is not significant.

## The one build target

`cc.target` is the only target selector. Its choices are the tree's runnable
targets — `kr32`, `kr216` and `kr232` — and it is `shared`, so the dialog shows
one row instead of a per-tool duplicate. kr16 is out of scope for this tree and
kr64 has no code generator, so neither is a choice.

The program on screen is authoritative. Once an image is loaded (or a source is
built), the host drops a persisted selection that contradicts the loaded
program's machine and says so on its error channel; the dialog then reports the
target with the role that fixed it:

- `target: kr232 (loaded image)` in the header, and `kr232 (loaded image)` beside
  the target row, while a loaded image fixed the machine;
- `(source build)` when the loaded program came from a source build;
- `(next build)` before the first load, when the row really is the choice for
  the next source build.

The target row is editable only in that last state. While a program is loaded it
is a report: clicking it, typing over it, or Delete does not change it, because
the host would discard a contradicting persisted value anyway.

A user or project document written by an older host still carries the retired
duplicate `vm.target`, or a `cc.target` in a target section (including a dead
`kr16` section). Loading normalises those: a valid value is promoted to the one
shared `cc.target` with a diagnostic, and an unsupported value (kr16, kr64, a
typo) is dropped with a diagnostic. The document is only rewritten when the host
next saves; until then the file keeps its bytes.

## Layers and precedence

Lowest precedence first:

1. **Code defaults** — each descriptor's canonical `default_json`, overlaid by
   the active target's defaults from the per-target table.
2. **User shared** — the user document's `shared` section.
3. **User target** — the active target's section of the user document.
4. **Project shared** — the project document's `shared` section.
5. **Project target** — the active target's section of the project document.
6. **Command line and environment** — a flag or variable where one exists
   (`--target`, `--source-root`, `--settings`, `KRDBG_SETTINGS`,
   `KRDBG_KRC_PREFIX`, ...).

The location of the user document itself is chosen before the layers resolve:
`--settings`, then `KRDBG_SETTINGS`, then the platform user path and its
fallbacks (see Files). Those flags select the document; they do not change a
setting's value.

A value missing from every layer is synthesised from its canonical default, so
the dialog shows the real value with a `D` badge instead of an empty
placeholder. Switching targets re-resolves the layers: the new target's sections
replace the previous target's and its defaults replace the global ones.

`--set ID=VALUE` writes a `target` setting to the active target's section (or to
`shared` when no target is known yet) and a `shared` setting to `shared`. It
saves the user document immediately. `--target NAME` chooses the next build
target before the first load, so `--target kr216 --set dbg.source_roots=...`
writes the kr216 section; a source loaded with `--load` switches to the target
it was built for and re-applies that section. An explicit `--set cc.target=...`
also becomes the build target from then on.

The external contract for scripts is `krdbg_settings --describe-settings` and
`krdbg_settings --settings <file.json>` (schema and typed values without the UI).

## The dialog

- The **group list** only names groups the current filter can put a row in. A
  group left empty by a retired setting (the old guest `Environment` group) is
  not offered, and a group whose settings are all advanced is hidden while
  `ADV` is off.
- **ADV: OFF/ON** hides and shows descriptors marked `advanced` (today
  `ld.base`, whose value is inert for kr232 and kr216, and `ui.com_input_cap`).
- The **search** box filters by id, label and description across every group.
- A row's badge is its origin: `D` is the code/target default, `U` the user
  document, `P` the project document. The legend under the group list names the
  three letters in the same colours the rows use.
- A red `*` means the value needs a **restart/reload** to take effect; it is not
  a "modified" marker. The legend spells that out.
- A `read-only` target capability shows `(read-only)` after its value and cannot
  be edited or cleared. A capability the active machine does not report (the
  schema's 0/empty sentinel for its type) is not listed at all, so the dialog
  never presents an unreported fact as a working value. A boolean capability is
  always listed: `false` is a reported "no such device", not "not reported".
- `SAVE: USER` / `SAVE: PROJ` picks the layer the next APPLY writes; the project
  layer is session-only (see Files).
- **APPLY** is transactional: a rejected value list is reported in full in the
  read-only BUILD/SETTINGS ERROR popup (heading `SETTINGS ERROR`) over the still
  open dialog, so the changed fields stay editable and the complete text is
  copyable. **APPLY & RELOAD** rebuilds through the host's reload path; a failed
  rebuild keeps the dialog too and opens the complete compiler/linker text in the
  same popup under `BUILD ERROR`. Escape or CLOSE closes only the popup and
  returns to the dialog.

## Settings that reach the tools

The dialog publishes only settings a consumer reads:

| Id | Reaches |
|---|---|
| `cc.target` | `krc --target=...` for the next source build; the loaded image's machine is authoritative. |
| `cc.optimization` | `krc -O0/-O1/-O2`; `-O2` is the compiler default and is left off the command line. |
| `cc.defines` | `krc -DNAME` or `-DNAME=VALUE`, in list order. The host composes the flags; the focused tests assert the composed command line (the compiler-side `-D` option is the parallel krc change). |
| `cc.include_paths` | `krc -I<dir>`, in list order; the end-to-end host-build test compiles a header only the configured path can find. |
| `ld.base` | `krld --base=...` for a kr32 image only; a kr232 container records its own base and a kr216 image is self-addressed, so the value is inert there. |
| `ld.entry` | `krld --entry=...`. |
| `ld.map` | `krld --map=<image>.map`. |
| `ld.gc_sections` | `krld --gc-sections`. Defaults on for `kr216` and `kr232`, whose runtimes are split into sections/packages; set it false to opt out and keep the full runtime. Off by default for `kr32`. The KR232 fileio-first and full-runtime retry links inherit the same value. |
| `as.listing` | `krc -l` on every compile, writing a listing beside each object. |
| `dbg.source_roots` | The extra directories used to resolve recorded source paths. |
| `dbg.stop_at_main`, `dbg.instruction_limit` | The run-into-main and instruction-budget behaviour of the loaded program. |
| `vm.time_slice` | Instructions between screen updates while running (an instruction budget, not a wall-clock interval). |
| `ui.*` | The live presentation preferences below. |

Settings no consumer reads are not published: the old Warnings, Debug-info,
Strip, assembler-syntax, assembler-base and guest-environment controls are gone,
because krc/krld have no switch for them and the machines have no guest
environment. A control nobody reads is worse than no control.

## The target-defaults table

A default whose correct value depends on the VM comes from a table in
`src/core/tool_settings.cpp`, keyed by the stable target id. The table is the
host-side placeholder for the design's D layer: a VM owns its own values
eventually. Each row names its class and carries a provenance string.

| Class | Meaning |
|---|---|
| `Capability` | A guest-visible fact the target fixes. Its descriptor is read-only: shown in the dialog when reported, never written to a settings document and never overridable. |
| `Device` | An emulated-device setting the VM API lets the host change. Editable and stored per target when such a setting exists; no VM exposes one today. |
| `Setting` | A default the host owns for the target (compiler level, linker base, instruction slice). |

Only values that are known are listed. A developer's source-tree path or a
machine-specific memory size belongs in user or project settings, never in the
table. A target with no row for a setting uses the descriptor's default, and the
dialog hides an unreported capability rather than showing its sentinel.

Current rows (from `target_defaults()`):

- `kr32`: `cc.target` kr32, `cc.optimization` `-O2`, `ld.base` `0x10000`,
  `vm.time_slice` 100000; capabilities: 32-bit pointers, 128 MiB guest RAM,
  keyboard FIFO 64, serial-terminal console with a 4096-byte RX buffer,
  framebuffer aperture 32 MiB, default reset mode 1920x1080, terminal scrollback
  256 lines, video device.
- `kr216`: `cc.target` kr216, `cc.optimization` `-O2`, `ld.base` `0x200` (inert;
  a kr216 image is self-addressed); capabilities: 16-bit pointers, 64 KiB
  address space, console at `0xFF00`/`0xFF02`/`0xFF04` with input, no framebuffer
  or video device.
- `kr232`: `cc.target` kr232, `cc.optimization` `-O2`, `vm.time_slice` 100000
  (krdbg's own choice — kr232 has no equivalent project setting); capabilities:
  console input queue 16, keyboard FIFO 64, framebuffer aperture 32 MiB, default
  Frame 800x600 with a 3200-byte stride in XRGB8888, maximum mode 1920x1080,
  terminal 80x30, committed-frame video only, one cycle per retired instruction,
  all devices mandatory, RAM 256 MiB.

### Optimization

`cc.optimization` accepts `-O0`, `-O1` and `-O2`, and the demo host passes the
resolved level into the source build (`BuildOptions::optimization` → `krc`), so
the setting is not inert. `src/host/build_chain.cpp` rejects any other level
before starting the compiler.

The default is `-O2` for every target — it is also the compiler's default, so the
host leaves the flag off the `krc` command line unless a lower level is selected.
`-O0` and `-O1` remain available per target, user or project as deliberate
debugging choices:

- `kr232` and `kr216` keep recorded allocas in their frame slots at `-O2`, so a
  named local remains inspectable; `-O2` may still inline small internal
  functions, which removes their frames and coarsens the line table.
- `kr32` promotes locals at `-O2`; selecting `-O1` (or `-O0`) keeps the recorded
  frame-slot guarantee for promotion-sensitive debugging.

## Presentation preferences

These are `shared` UI settings and are live: the debugger surface reads them at
startup and after `APPLY`, and a change re-renders the current session (layout
metrics follow the font scale). Defaults: COM scrollback 5000 lines, COM input
cap 4096 bytes (candidate, low confidence, owner to confirm), video pop-out
window 640x480, video fit `fit`, debugger font scale 100% and DISPLAY font scale
130% (the base pixel set is the canvas's built-in 14/14/15/13 px; both scales
accept 50-200% in 5% steps and the canvas clamps to the same range).

`ui.auto_continue` (boolean, default **true**) performs the Home **Continue**
action once at interactive startup when Home is visible with no program loaded
and a newest compatible recent exists. It reuses the normal Continue semantics
(target-locked/demo compatibility, build & debug/load, migration and external
project trust prompts); a missing newest entry offers LOCATE and never falls
back to an older row, and a failed load stays on Home with its diagnostic. The
action is one-shot: later ticks, a failed attempt, or returning to Home never
retrigger it, and headless rendering, DAP and direct CLI loads never
auto-continue. Set it false in user/project settings to leave Home visible.

The two font scales are independent presentation settings:

- `ui.font_scale` is the debugger's own text: toolbar, panel rows, status bar,
  settings dialog, source and disassembly code. It drives the layout metrics, so
  changing it reflows the debugger window.
- `ui.display_font_scale` is the guest DISPLAY terminal only: the panel grid, the
  offscreen display canvas, the natural DISPLAY pop-out size, the image mapping
  and the display hit-testing all use this scale's cell metrics. Changing it
  never moves a debugger panel, row, status bar or the settings dialog.

The DISPLAY pop-out opens at its natural grid size (cols × display cell width,
rows × display cell height) as its client area, then tracks later guest grid
changes by resizing to the new natural size. An unlocked display pop-out is not
aspect-locked: dragging the right edge changes columns and dragging the bottom
edge changes rows in whole cells, and the host grid follows, so a guest polling
`display_get_grid()` sees the new geometry. When the guest locks the grid, the
window is not user-resizable and a drag is snapped back to the locked natural
size. The VIDEO pop-out remains aspect-locked and keeps whole-frame snapping.
Raising the display font scale also enlarges the terminal window instead of
fitting it back into a fixed 640x480 frame.

## Current limits and owner-to-confirm items

- The two font scales are presentation preferences, not per-machine settings:
  both are `shared`. `ui.font_scale` changes the four debugger canvas faces
  together; `ui.display_font_scale` changes only the DISPLAY terminal faces.
- `ui.auto_continue` is a startup-only preference: changing it takes effect on
  the next interactive launch (the one-shot startup latch is already spent in a
  running session), and it is not a per-machine setting.
- The standalone VM presenters (`<vm> --display`) have no font-scale control of
  their own; the scales in this document are debugger presentation preferences.
- `vm.time_slice` is an instruction budget per screen update, not a wall-clock
  interval. krdbg has no wall-clock guard, so a target's slice is an
  approximation, not a time conversion — with one exception: a guest `sleep`
  (SYS 64) is reported to the debugger as a recoverable "sleep" budget stop and
  waited out in 20 ms frames, so a program that prints, sleeps and prints again
  repaints the line before each pause and leaves the window responsive.
- `ld.base` is inert for kr232 and kr216 and advanced so it is hidden by
  default; the dialog still shows it (with its unit) when ADV is on.
- No VM API exposes a configurable device setting in this host, so the table has
  no `Device` rows. Capability rows are the guest-visible contract, not controls.
- An unreported capability is hidden, not shown as 0/false/empty; a capability
  row that is present is a fact the target reports. The `Capability` rows above
  list the evidence that exists today.
- The target row cannot be changed while a program is loaded: the loaded
  program's machine is authoritative, and a contradicting persisted selection is
  dropped with a diagnostic on load.
