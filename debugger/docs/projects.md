# Projects, Home and the project editor

This is the current-state guide for the debugger's project workflow. The
implementation contract and decisions are in
[`docs/project-workflow-implementation.md`](../../docs/project-workflow-implementation.md);
the approved visual layouts are in
[`docs/mockups/project-workflow/`](../../docs/mockups/project-workflow/).
The old multi-target editor (`project-manager-plan.md`) is superseded.

## Home

Home is the screen shown while no program is loaded (a loaded program always
keeps the debugger; `RETURN TO DEBUGGER` comes back to the editor, and
`BACK TO HOME` comes back to Home only when the session has no loaded program).

- **Recent rows** are the last five unique `(path, target)` identities, newest
  first. A row carries its kind badge (`PROJECT`, `SOURCE`, `IMAGE`) and target.
  The newest compatible row is `CONTINUE`; `Enter` or CONTINUE opens it. A
  missing newest row is listed under `MISSING` with `CONTINUE UNAVAILABLE`:
  there is no silent fallback to an older row. `LOCATE...` picks a replacement
  and moves the identity, `REMOVE`/Delete forgets it.
- **Model filtering.** A target-locked VM host (`kr32 dbg`, `kr216 dbg`,
  `kr232 dbg`) shows only recents for its locked model; other-model and
  unresolved/empty-target rows are hidden. `krdbg_demo` keeps all models and has
  a target selector in the Home header. `RECENT n` and `MISSING n` count the
  visible rows; the stored five-entry history is unchanged. Continue always
  picks the newest visible row compatible with the active target.
- **Automatic Continue.** `ui.auto_continue` (default on; shared setting, see
  [settings.md](settings.md)) runs the Continue action once on the first
  interactive startup tick when Home is visible, no program is loaded, and a
  newest compatible recent exists. It reuses `home_continue_recent`, including
  target-lock/demo selection, build & debug/load, migration and external-project
  trust prompts. A missing newest entry opens LOCATE and never falls back to an
  older row; a failure stays on Home with its message. The attempt is one-shot
  and is not retried, returning to Home later never retriggers it, and headless,
  DAP and direct CLI loads start with it disabled by construction (no
  interactive Home tick). Set `ui.auto_continue` false to leave Home visible.
- **Open File...** is one unified picker. A `.kr32proj`/`.kr216proj`/`.kr232proj`
  document opens the editor (v1 `.krproj` opens the migration prompt); a source
  builds for the active target and loads; an image loads. **Open Project...**
  is a single-select project-file dialog: `<target> projects
  (*.<target>proj)` is the default filter and `Legacy projects (*.krproj)` is a
  separate row for migration; it never opens a folder picker. **New Project...**
  opens the wizard card immediately, and **Quit** exits.
- **Examples** come from the active target's catalog (three shown, `All
  examples` expands/collapses the rest). Picking one loads it with the current
  target.
- Home is not shown for direct CLI `--project`/`--load` startup or in headless
  rendering. Recents are recorded only by interactive actions: project
  open/edit, migration, a successful interactive source/image load, and
  Build & Debug. Headless, DAP, test/golden runs and startup CLI loads do not
  write recents; `ProjectHost` keeps recent writes off unless the interactive
  host enables them after the startup load phase.

The user-settings document stores the entries as top-level `recent_entries`
(`{kind, path, target}`), at most five; legacy `recent_projects` is read for
migration and written as a derived compatibility field. See
[`settings.md`](settings.md).

## Project files and catalogs

New projects are single-target documents named `<name>.<target>.proj`, i.e.
`<name>.kr32proj`, `<name>.kr216proj` or `<name>.kr232proj`. The extension and
the document's `target` must agree and a root holds one active v2 project.
Version 2 stores `format`, `version: 2`, `target`, `name`, `description`,
`build_root`, `sources`, `optimization` (`-O0`, `-O1`, `-O2`, `-Os`),
`listings`, `selections`, `custom_objects`, `output`, `entry`, `base`,
`far_calls`, `include_paths`, `defines`, `external` and the optional trusted
`build` command. `selections` stores catalog item ids only (a one-of string or
`null` for an explicit none, a many-group array); the selected item order in a
many group is the link order. `Project::build_root` defaults to
`.krdbg/build`; new projects default to `-O2` and listings off.

Each toolchain target ships a JSON option catalog at
`share/krc/targets/<id>/catalog.json` beside its catalog-relative assets. It
defines the target's runtime choices, exclusive and multi-select library
groups, optional boot/kernel entries, memory regions and examples. The
compiler's target profile remains the authority for code generation.

Optional overlay documents layer over the installed catalog: a user overlay at
`<user config dir>/targets/<id>/overlay.json` (beside the active user settings
document) and a project overlay at `<project root>/.krdbg/targets/<id>/overlay.json`,
with precedence project > user > toolchain. An overlay adds or patches groups,
items, memory regions and examples by id; it cannot remove base entries or
change toolchain identity fields. Each layer's assets resolve only inside its
allowed root (toolchain catalog directory, user overlay directory, or project
root), and the merged catalog is validated once after all layers are applied.
The host, project builder, single-source builder and surface cache all read the
same layered catalog; an edit to an overlay reloads it. See
[`target-catalog-overlays.md`](target-catalog-overlays.md) for the format,
locations and validation rules (ADR 0087).

kr32 and kr216 have their runtime groups;
kr232 has the exclusive runtime tiers `standard` (small package runtime,
fallback to the full runtime on a failed link) and `full` (full C/C++ runtime),
the separate **User runtime** option (a many-of group with the `user` item,
**default on**), the `cons`/`display`/`fb`/`gfx`/`input`/`syscall6` libraries,
and the optional minimal kernel. User runtime is not exclusive with
`standard`/`full`: with a selected boot kernel it switches the runtime to
user mode and selects user-mode `user_units`. `standard` + User uses
`crt0_user.s`, `libc_user.c` and `syscall.s`; `full` + User uses
`crt0_user.s`, `libc_full.c`, `fileio_user.s`, `eh_user.s` and `syscall.s` so
stdio, malloc, files and exceptions run through kernel `SYSCALL` forwarding.
`display` also has `user_units` (`display.c` + `display_call_user.s` using
`SYSCALL 5`); the minimal kernel forwards display and time calls. Without a
boot kernel the User runtime checkbox is ignored for linking and the selected
`standard`/`full` runtime keeps its kernel-mode units. Older projects with
`"runtime": "user"` migrate in memory to `standard` + User runtime. A
project with a selected boot kernel builds the
kernel separately; when `base` is empty the user image defaults to the
catalog's user region start (`0x08000000` for kr232). kr32 and kr216 deliberately
have no boot group: KR32 OS/BIOS loading is retired by owner decision (G-263(b);
its `vm/kr32/kr32os/` sources remain unbuilt), and KR216 has no kernel/privilege
split (G-263(c)). This is a documented target limitation, not missing catalog
data.

A single-source build (`BUILD`/`--load` of a `.c/.cc/.cpp/.cxx/.s` file) uses the
same catalog rules: no project document means the default `runtime` item and
every default item of the other non-boot groups, in catalog order, with no boot
kernel, and the same kr232 `standard` -> `fallback` retry. It compiles and links
the same catalog units with the same flags and link order as a one-source
project build; only the output layout differs
(`<cwd>/build/krdbg-host/`; see [toolchain.md](toolchain.md)). A missing
catalog or catalog asset is a diagnostic naming the catalog path, and there is
no hard-coded runtime/package directory under the sysroot.

Legacy `.krproj` files are read-only. Opening one shows the migration prompt:
choose one target from the document's enabled targets, convert (flatten its
sources, carry its custom objects with warnings, set listings on), write the
new `<name>.<target>.proj`, then rename the old file to `<old>.bak` in place.
A collision or another project in either folder refuses the conversion; the
old file is never overwritten silently. Direct CLI `--project` of a v1 file is
a clear error; there is no automatic conversion without the prompt.
`vm/kr232/examples/stng/stng.kr232proj` is the migrated checked-in StartrekNG
example (its old file is kept as `project.krproj.bak`).

## Editor

`PROJECT` is always immediately after `BUILD` in the toolbar (before `ERROR` /
`KERNEL`). With no project open it shows the project picker (Open Project / New
Project / Cancel); with an open project it opens the editor. The editor is one
scrolling modal with cards in this order: **Project**, **Sources**, **Runtime &
Libraries**, **Boot**, **Build**. A draft is edited in place until SAVE or SAVE
AS succeeds; the dirty-state exit prompt offers SAVE / DISCARD / CANCEL.

- **Project** edits name, description, target, build root, optimization,
  listings and advanced output/entry/base/far-calls/include/define fields.
  Target is a catalog target with one target per project.
- **Sources** is the ordered source list: ADD FILES uses a multi-select picker,
  ADD FOLDER scans the project tree, REMOVE deletes selected rows, MOVE UP/DOWN
  reorder; missing files are flagged. Files inside the project root are added
  directly. A selected file outside the root (from ADD FILES or an outside ADD
  FOLDER) is added as a project-relative `../...` path together with an
  automatically created `{path, reason}` entry in the document's `external`
  list, using the generated reason `Selected from outside the project folder`.
  No reason prompt is shown. A file on another Windows drive, where no relative
  path exists, is stored as a normalized absolute path with an absolute
  external entry. A typed INCLUDES path outside the root and an ADD OBJECT file
  outside the root receive the same automatic entry. Duplicate sources and
  existing covering entries are not added twice. Once entries exist, the
  Sources card shows an **External Sources** block listing each entry's path and
  reason: select a row for EDIT PATH, EDIT REASON and REMOVE ENTRY. Edits are
  validated before SAVE; removing an entry leaves its outside path uncovered,
  so validation blocks SAVE until the path is removed or the entry restored.
  Auto-creation happens only on these UI add/edit actions; a hand-edited
  document with an uncovered outside path remains a validation error. The New
  Project wizard's ADD FILES also accepts outside files and records the
  external entries when the project is created. Project-editor and wizard file
  and folder pickers start in the project folder. Custom `.o`/`.kro` objects are
  added, reordered and removed in the object list.
- **Runtime & Libraries** shows the catalog's one-of runtime, many-of library
  groups (with labels and descriptions), and custom objects. Choices are by
  catalog id, never by compiler path.
- **Boot** is present only for targets with boot groups: kr232 offers None
  (standalone user image) or the minimal kernel pair. kr32 and kr216 declare no
  boot group (KR32's OS/BIOS loader is retired; KR216 has no kernel/privilege
  split) and show no Boot options.
- **Build** shows BUILD & DEBUG, BUILD and CLEAN plus the last result and log.
  BUILD compiles and writes the image and map but does not load or replace the
  current program. BUILD & DEBUG builds, then loads the image through the host,
  stays in the editor, and flips the pinned top-right control to `RETURN TO
  DEBUGGER` (otherwise it reads `BACK TO HOME`). The build is independent of
  whether the host can load it. BUILD after a program is loaded shows the map
  as static/not loaded; a failed build keeps the previous map/current program;
  CLEAN marks the map not current. A failed BUILD & DEBUG load keeps the
  previous program. External commands are shown as argv, require explicit
  TRUST & RUN, and obey the same BUILD vs BUILD & DEBUG split.
- **Memory Map** is in the Build card: a summary (base/entry, load extent,
  allocated/debug bytes, target memory regions), a region/section strip and
  section rows, with Program and Kernel tabs for a kr232 pair. After a BUILD it
  is static; live stack/heap/other debugger spans appear only when the built
  image (not a different image) is actually loaded. OPEN FULL MAP opens the raw
  map modal with COPY MAP and CLOSE. A successful BUILD or BUILD & DEBUG
  auto-scrolls to the Memory Map heading/panel; a failed build stays on its
  error/log and Build controls. The editor has a visible scrollbar and a direct
  `MEMORY MAP` jump chip whenever a map exists; `05 BUILD` still returns to the
  Build controls. Tall maps cap the inline section rows with “... +N more” while
  the full-map modal still shows every row.
- The pinned top-right control reads `RETURN TO DEBUGGER` when a program is
  loaded, else `BACK TO HOME`; returning preserves the editor draft and state.
  Footer actions are SAVE, SAVE AS... and CANCEL. SAVE AS can choose another
  target: the draft is revalidated, the extension changes, invalid
  selections/optimization/listings are retargeted with warnings, stale map
  state is cleared, and the new root/file is adopted only after a successful
  save. A dirty guard covers CANCEL, Escape, return controls and window close.
- The New Project wizard is a two-page modal: **PROJECT** and **SOURCES** (with
  the review block). It opens with an empty folder and never auto-scans sources.
  The Project page has FOLDER + CHOOSE FOLDER + NAME (and description/build
  root), a compact TARGET selector, and previews the resulting file,
  `<folder>/<name>.<target>.proj`. A target-locked VM host shows its one target as
  a fixed read-only chip; `krdbg_demo` can choose among installed targets, and
  the preview extension follows the selection. CHOOSE FOLDER is the only folder
  picker and only sets the root/name/preview; it adds no sources. The Sources page
  starts empty, and ADD FILES... is the only way to add sources during creation:
  it adds exactly the files picked in the multi-select picker (inside the project
  root; existing outside-root, unsupported-extension and duplicate diagnostics
  still apply). Changing to a different folder clears already-added sources;
  re-picking the same folder keeps them. NAME, DESCRIPTION and the project-file
  preview repaint on every keystroke/focus/target change. NEXT is blocked with a folder/target
  diagnostic until the Project page is valid. Layout uses the scaled Canvas text
  metrics (tested at 100% and 120% font scale and the minimum window) and wraps
  all explanatory text to the card width. CREATE writes the v2 project through the
  catalog validation, records it, and opens the editor at the Build card.
  Field, source and target/catalog errors remain in the wizard and nothing is
  written. The PROJECT picker's Open Project/New Project use the same paths,
  including when a source is already loaded.

## Multi-target projects (v3)

A `.krproj` file whose document `version` is 3 is a multi-target project: shared
name/description/build root/sources/external/build at the top level and a
`targets` map of per-target profiles (optimization, listings, catalog
selections, output, entry, base, far-calls, include paths, defines, custom
objects). Version-2 target-extension files stay single-target; version-1
`.krproj` remains read-only migration input. The full schema, validation rules
and API are in [`docs/project-multi-target-v3.md`](../../docs/project-multi-target-v3.md)
and ADR 0086.

- OPEN PROJECT / Home Edit Project / `--project` / project LOAD choose a profile:
  a locked VM host or explicit `--target` requires that profile, otherwise the
  active or recorded target when profiled, else the first canonical profile.
  Recents keep the canonical path + selected target identity; a recent row's
  target opens that profile.
- The editor's Project card shows a profile chip row for a v3 document; clicking
  a chip switches the active profile (the draft is the resolved single-target
  view for that target, synced back with `target_profile_from_project`). SAVE
  writes the whole document as `.krproj`; BUILD / BUILD & DEBUG / CLEAN act on
  the active profile; BUILD ALL builds every profiled target (active first) and
  reports one Build row per target without loading; the memory map follows the
  first successful row.
- SAVE AS... on a v3 document lists its profiles and writes the whole document
  as `<root>/<name>.krproj`. On a v2 draft the SAVE AS panel offers
  `SAVE MULTI (.krproj)`, which creates one profile per installed target by
  retargeting the draft against each catalog. The New Project wizard keeps
  creating v2 single-target `<name>.<target>proj` files.
- A project file root holds one active project: one v2 target-extension file or
  one v3 `.krproj`; a legacy v1 `.krproj` beside an active project is left in
  place.

## Host hooks

`IHostServices` (see [`surface.h`](../include/krdbg/surface.h)) owns all I/O.
The project-facing hooks are `target_catalog(target, catalog, error)`,
`choose_source_files_dialog(files, error, initial_directory)`,
`choose_folder_dialog(folder, error, initial_directory)` and
`choose_source_file_dialog(file, error, initial_directory)` (the picker hooks
receive the project folder as the initial directory),
`open_project_dialog`, `open_project`, `open_project(root, target, error)` (a
recents row's explicit profile), `open_multi_project`,
`save_project`, `save_project_as`, `save_multi_project`,
`save_multi_project_as`,
`choose_new_project_folder`, `build_project`, `build_project_external`,
`project_external_build`, `confirm_project_external_build`,
`load_project_build(status, error)`, `pending_legacy_migration(file, choices)`,
`migrate_legacy_project(file, target, error)`, `cancel_legacy_migration()` and
the Home hooks `recent_entries`, `forget_recent`,
`choose_recent_replacement`, `relocate_recent`, `load_recent`,
`choose_open_file`, `select_target` and `target_locked`. `active_target()` /
`note_active_target()` name the loaded machine. The host records recents,
persists the user settings document, owns the picker and toolchain catalog
resolution, loads images or a kr232 kernel pair, and stores the full
`ProjectBuildResult` behind the build status rows (`image`, `map`, `kernel`,
`kernel_map`). The surface owns layout, drawing, state machines, draft editing,
validation and the tested interactions.

## Tests and goldens

Unit coverage lives in `debugger/tests/`: `test_target_catalog`,
`test_project` (v2 and v3 schema, extensions, validation, retarget, migration,
profile selection), `test_project_host` (recents storage, locking, migration,
persistence, v3 open/profile targets),
`test_image_map`, `test_platform_picker`, `test_host_build` (catalog resolver,
v2 CLI, migration, recents gating, Build vs Build & Debug, kernel pair,
single-source catalog resolution and source/project build parity),
`test_project_builder` (catalog plan/build, cache, fallback, kernel pair,
startrekng, v3 target load selection) and `test_surface` / `test_golden` (Home,
recents, wizard, v3 profile chips/Save As multi/Build All,
cards, map, dirty/external prompts, approved mockup goldens). The
`krdbg_unit` row is the fast unit entry; `krdbg_kr232_stng_external` and
`krdbg_kr232_stng_native` exercise the migrated startrekng project.
Goldens are intentionally refreshed for the approved visual change; Linux
variants are recorded by the Linux verification run. Never update a golden to
hide a behavioral regression.
