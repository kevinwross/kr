# Projects in krdbg: startup, wizard and manager (Phases 2-4A)

The debugger's startup screen, New Project wizard and project manager editor
described by
[`docs/project-manager-plan.md`](../../docs/project-manager-plan.md) §5.1-5.3.
This page covers the surface half: what the chooser draws, what the wizard does,
what the editor edits, and which host hooks the surface calls. The project
document schema, path rules and the build engine are in
[`project.cpp`](../src/core/project.cpp),
[`project_builder.cpp`](../src/host/project_builder.cpp) and
[`docs/project-manager-plan.md`](../../docs/project-manager-plan.md) §2-3/§6.

## Startup chooser

The chooser is the card drawn while no program is loaded and the host is running
the interactive frame loop (`chooser_visible()` is true only after `tick()`; a
headless render keeps the committed `empty.hash` state).

```text
START A SESSION
  OPEN PROJECT   NEW PROJECT
  OPEN IMAGE     OPEN SOURCE
  QUIT
P opens a project, N starts a new one, O opens a file. Q quits.
PROJECTS
  alpha-project  kr32, kr232
  old-project    unavailable
RECENT FILES
  examples/fake/main.c
```

- **OPEN IMAGE** / **OPEN SOURCE** / `O` / `Enter` keep their pre-project
  behaviour: they call `IHostServices::choose_and_load()`. The LOAD picker's
  `Project files` filter accepts a `.krproj` file: the host opens that project,
  builds its preferred or first buildable enabled target, and loads the
  resulting image with the project root as the source root. A project document
  whose `build` section names an external command is arbitrary code, so
  LOAD/OPEN stops at the same trust boundary as the project editor's Build tab:
  the host resolves the expanded argv without running it and reports the
  waiting load through `pending_project_load()`; the surface draws the TRUST & RUN / CANCEL card
  (project name, enabled target, argv, image) over the chooser or debugger. Only
  `confirm_project_load()` records the trust and completes the build and load;
  CANCEL (or Escape) calls `cancel_project_load()`, runs nothing and leaves the
  current program on screen. A host called directly still refuses an unconfirmed
  external command. A native project keeps the direct build-and-load path.
- **OPEN PROJECT** or `P` calls `open_project_dialog()`. The host owns the folder
  picker, discovery and validation. A cancelled picker is not an error; a failed
  open is reported inside the card (`chooser_message()`), so the user stays on
  the chooser instead of being dropped onto an empty debugger surface.
- **NEW PROJECT** or `N` calls `choose_new_project_folder()`; on success the
  wizard opens with the returned canonical root.
- **PROJECTS** rows come from `recent_project_roots()`. The surface describes each
  root with the shared model (name, enabled targets in canonical order, whether a
  loadable document still exists). A row whose folder was moved or whose document
  was deleted stays listed as `unavailable`; clicking it still asks the host to
  open it, and the host's diagnostic is shown in the card. Clicking a row calls
  `open_project(root)`; `Up`/`Down` move a keyboard selection and `Enter` opens
  it. The card draws the root's name, never a full path, so the row order and
  text are stable.
- **RECENT FILES** is the session's own list of loaded paths (`load_path()`), as
  before; it is distinct from the persistent PROJECTS history.
- `Q` and `Escape` quit.

The card is only as tall as its sections need (between a 420 px minimum and a
560 px maximum), so an empty or short history does not leave a large dead area.

The PROJECTS history is persisted by the host in the user settings document as
the top-level `recent_projects` array (see
[`settings.md`](settings.md)); it is never written into `project.krproj` or the
project `.krdbg/settings.json`.

## New Project wizard

Three pages, with a BACK/CANCEL footer and the primary button labelled by the
page (`NEXT`, `NEXT`, `CREATE`). The wizard is modal over the chooser.

1. **PROJECT** - the folder picked by NEW PROJECT (shown as its last two path
   components), its default name (the folder leaf name, editable), an optional
   description, and the build root. `CHOOSE FOLDER` re-runs the host picker and
   rescans.
2. **SOURCES** - the folder is scanned recursively for `.c`, `.cc`, `.cpp`,
   `.cxx` and `.s` files; hidden entries and hidden folders (for example
   `.krdbg/build`) are skipped. Every unit is selected by default; clicking a row
   (or `Space` on the keyboard cursor) includes or excludes it. The header shows
   `<selected> / <scanned>`.
3. **TARGETS + REVIEW** - kr32, kr216 and kr232 are all enabled by default;
   clicking a checkbox disables a machine. The review block names the project,
   folder, selected source count, enabled targets, the document it will write and
   the artifact path for each enabled target.

Keyboard: `Tab`/`Up`/`Down` move between fields and rows, typed characters edit
the focused name/description field, `Backspace` deletes, `Enter` performs the
primary action, `Escape` cancels the wizard.

`CREATE` builds a `krdbg::project::Project` from the selections,
validates it against the folder with `validate_project()`, and writes
`<root>/project.krproj` through `save_project_file()` (which adds the root-aware
checks and refuses to overwrite another project document). Validation failures
keep the wizard open and print the first diagnostic as `field: message` above the
footer; nothing is written. The wizard's own rules are:

- at least one source file must be selected (`sources: ...`);
- the model must enable at least one target (`targets: ...`, from the model);
- the project name must not contain a path separator (`name: ...`), because it
  names the default artifact (`<build_root>/<target>/debug/<name>.<target>`).

After a successful write the surface calls `remember_project_root(root)`, so the
new project becomes the most recent PROJECTS row. A failure to record the root is
reported in the card, but the written document is kept. The wizard never copies
or rewrites sources.

## Project manager editor (Phase 3)

A loaded project gets a **PROJECT** toolbar action beside BUILD; BUILD itself
opens the same editor on the Build tab when a project is open (a single-source
session keeps BUILD's rebuild-and-reload meaning). OPEN PROJECT and every
PROJECTS row also open the editor once the host reports the opened project, so
the startup chooser is the other entry.

The editor is a modal card showing the project name, `Root: <last two path
components> [read-only]` and the project file name. It edits a *draft* model;
`saved` is the committed document and the difference between the two is the
dirty state. Nothing is written until SAVE or SAVE AS succeeds, and the shared
model validator (`project::validate_project` plus the name-separator rule) runs
before either action, so a field error blocks Save and Build and is printed as
`field: message` above the footer.

```text
PROJECT  editor-project                          UNSAVED CHANGES
Root: krdbg-editor-golden   [read-only]
[General] [Sources] [Targets] [Libraries] [Build]
name: editor-project
description: ...
build root: .krdbg/build
                     [SAVE] [SAVE AS] [CANCEL]
```

- **General** - name, description and build root. Click a row (or focus it and
  press Enter) to edit; typed characters go to an edit buffer, Enter commits and
  Escape reverts.
- **Sources** - the shared ordered list. ADD FILES asks the host file picker
  (the same target-aware default filter as LOAD, so a `.c`/`.cpp`/`.s` source is
  selectable immediately) and stores the file root-relative; ADD FOLDER scans a
  picked folder with the same recursive scan the wizard uses; REMOVE / MOVE UP /
  MOVE DOWN edit the order.
  A file outside the root is refused with a diagnostic (external sources remain
  the document's explicit `external` list, Phase 4). The saved document keeps
  the editor's order.
- **Targets** - the three enable checkboxes (`[x] kr32` etc.). The selected
  target's override rows cover output, optimization, entry, base, far_calls,
  include paths and defines; far_calls toggles on click, the list fields are
  comma-separated, and an empty output/entry/base shows its resolved default.
  Below them, **TARGET SOURCES** edits the same target's per-target source
  overrides (`targets.<id>.sources` in `project.krproj`). It is a three-group
  list in draw order: additions (`+ path`, in document order), exclusions
  (`- path`) and the effective source set the build engine derives (`= path`:
  shared sources in document order minus the exclusions, then the additions).
  An effective row that comes from an addition is marked `(target addition)`.
  ADD FILE asks the host file picker and adds a root-relative unit; ADD FOLDER
  scans a picked folder with the wizard's recursive source scan and adds every
  new in-root unit; REMOVE deletes the selected addition; MOVE UP / MOVE DOWN
  reorder the addition list; EXCLUDE adds the selected effective shared unit to
  the exclusion list; INCLUDE drops the selected exclusion. The section never
  modifies the shared SOURCES list: an addition that equals a shared unit is a
  model conflict, so it is refused with `field: message` instead of being
  written. A draft can still become conflicting through the other tab (add a
  unit globally that is already a target addition); the addition row then shows
  `conflict: also a shared source` in red and removing the addition resolves
  it. An exclusion whose unit is no longer shared is shown dim as
  `not a shared source; ignored by the build` - the model accepts and persists
  it, and INCLUDE removes it. The label shows the three counts and, when the
  list is longer than the window, `showing a-b of n`; Up/Down scrolls the
  selection through the combined list (rows 0-2 are targets, 3-9 the profile
  rows, 10+ the source overrides), and Enter/Space on an effective shared row
  excludes it while on an exclusion row it includes it. Like the Sources tab,
  the file/folder pickers refuse a path outside the project root (the
  document's explicit `external` list is still edited outside the UI), and the
  whole section is validated by the shared model on every change, Save and
  Build. Both lists are part of the editor's draft, so SAVE writes them into the
  existing document and SAVE AS writes them under the new root.
- **Libraries** (Phase 4A) - one enabled target at a time; the `target:` row
  cycles the enabled targets. `runtime:` and `libraries:` toggle between
  automatic (the standard runtime/packages, the default) and manual; the two
  manual lists are comma-separated object paths edited in place, and their order
  is the link order inside the runtime and library input groups (the link still
  composes runtime, then project units, then libraries). Switching a list back to
  automatic discards it, because the model rejects objects listed while the mode
  is automatic. The edited profile is saved with the document and is exactly the
  profile the build host receives.
- **Build live progress** - while a native build runs, the clicked BUILD,
  BUILD ALL or CLEAN button is drawn success-green and the status line names the
  compiler/linker command currently running. The project builder forwards each
  exact argv before it executes and the captured output afterwards through
  `IHostServices::set_project_build_progress`; the windowed host's repaint
  callback presents the updated frame immediately, so the Build tab does not look
  frozen during a synchronous build. The complete progress text is kept in the
  existing BUILD LOG, which opens automatically only for a failure. The green
  state and the callback are cleared when the host returns.
- **Build** (Phase 4A) - BUILD (the selected target), BUILD ALL and CLEAN run
  through the host's project builder. Each target gets a result row (`built
  <path>`, `failed: <diagnostic>` or `clean`) and the last-good image a later
  failure kept is named in the row. Build is blocked while the draft has field
  errors. A successful build auto-loads the image it produced through the
  normal host load path, so BUILD/BUILD ALL reach the state a `--build` CLI run
  does. The selected target's image is preferred; if it failed while another
  requested target succeeded, that successful image is loaded instead of leaving
  the debugger empty. A fallback load fixed a different machine, so it also makes
  the loaded target the active one (`active_target()`/`note_active_target()`) and
  selects it in the Target row: the window title, the settings target section,
  the status (`loaded <target> <path>`) and the editor's Target selection then
  name the image on screen. A successful selected target never switches. BUILD
  ALL still reports every target, a failed build loads nothing, and CLEAN loads
  nothing and keeps its per-target clean rows. The project root is used as the
  source root for a project-built image even when the project was opened
  interactively, so relative debug paths resolve. If the document declares an
  external `build` command,
  an **EXTERNAL BUILD** button appears beside the native actions and the resolved
  argv is displayed on the tab without running it. Pressing it opens a
  confirmation card that lists the expanded argv and the image the command
  writes; **TRUST & RUN** records the session trust, executes the command and
  auto-loads its image, **CANCEL** runs nothing. A command trusted earlier in the
  session runs without a second prompt. The host enforces the trust as well: it
  refuses to execute an unconfirmed command even if a caller asks directly. CLEAN
  only removes the native target build directory, never an external command's
  output.

SAVE writes the root project file through `project::save_project_file()`, i.e.
the Phase-1 writer and root-aware validation. SAVE AS asks the host for a folder,
validates the draft against that new root (a source that escapes it is refused
with its field and nothing is written), writes there, adopts the new root and
reports it to the host. Closing with a dirty draft asks SAVE / DISCARD / CANCEL;
SAVE that fails leaves the editor open with the field error. The prompt is the
one exit path for every way out of the editor: the DEBUG and CANCEL buttons,
Escape, and the window's close button all go through it. A window close raised
the prompt, so DISCARD (or a successful SAVE) closes the editor and the window;
CANCEL clears the pending close and returns to the draft. A clean editor closes
and lets the window quit directly.

The editor session keeps its last-build outcome for the same project. Reopening
the editor restores the Build tab's per-target result rows, the last status, and
the complete build log (one LOG click away), so a failed build stays inspectable
after DEBUG/CANCEL/close and after leaving and returning to the Build tab. The
record is keyed by the project root and file: opening a different project starts
clean rather than showing another document's log. The selected target is kept
too: reopening without a loaded image restores the session's last selection, and
a program on screen always wins so the reopened editor names the machine being
debugged (a Build All fallback that loaded kr232 reopens on kr232). The startup
chooser, OPEN PROJECT and NEW PROJECT are not reachable while the editor is
modal, so there is no project-switch exit path to confirm; the window close and
the editor's own buttons are the complete set.

Phase 4B (the incremental project-build cache and its clean-hygiene tests) is
owned by the build engine; the UI above calls it through the same host hooks and
needs no further surface work for it.

## Host hooks

`IHostServices` declares the project actions the surface calls. Every method has
a default that reports "not available"; the demo host's Phase 2A methods have the
same signatures, which makes them the overrides (C++ overriding does not require
the `override` keyword, though adding it there is welcome):

| Surface caller | `IHostServices` method |
|---|---|
| OPEN PROJECT, `P` | `open_project_dialog(std::string& error)` |
| PROJECTS row | `open_project(const std::string& root, std::string& error)` |
| NEW PROJECT, `N`, CHOOSE FOLDER | `choose_new_project_folder(std::string& root, std::string& error)` |
| after CREATE | `remember_project_root(const std::string& root, std::string& error)` |
| PROJECTS list | `recent_project_roots()` |
| PROJECT toolbar, BUILD toolbar | `open_project()`, `open_project_location()` |
| SAVE | `save_project(project, location, diagnostics, error)` |
| SAVE AS / ADD FOLDER | `choose_folder_dialog(folder, error)`, then `save_project_as(...)` |
| ADD FILES | `choose_source_file_dialog(file, error)` |
| BUILD, BUILD ALL, CLEAN | `build_project(project, location, targets, clean, results, error)` |
| BUILD-tab external command display | `project_external_build(project, location, command, error)` |
| EXTERNAL BUILD confirmation TRUST & RUN | `confirm_project_external_build(project, location, error)`, then `build_project_external(project, location, target, results, error)` |
| after a successful native/external build | `load_project_image(image, error)` |
| LOAD/OPEN external-project trust | `pending_project_load()` (the resolved argv to display), then `confirm_project_load(error)` or `cancel_project_load()` |
| loaded-image target coherence | `active_target()` (the machine on screen), `note_active_target(target)` after a fallback build load |

The host keeps the native folder pickers (`platform::open_folder_dialog`), the
recent-root store and its persistence; the surface keeps layout, drawing, the
wizard state machine, the source scan and the project-model call that writes the
document.

## Tests and goldens

Interaction rows in [`tests/test_surface.cpp`](../tests/test_surface.cpp):

- `surface_chooser_projects_and_actions_reach_the_host`
- `surface_new_project_wizard_scans_and_selects_sources`
- `surface_new_project_wizard_creates_a_valid_project`
- `surface_new_project_wizard_reports_field_errors`
- `surface_new_project_wizard_keyboard_navigation`
- `surface_new_project_wizard_can_change_the_folder`
- `surface_project_editor_opens_from_toolbar_and_switches_tabs`
- `surface_project_editor_opens_from_chooser_open_project`
- `surface_project_editor_edits_sources_and_saves_ordered_list`
- `surface_project_editor_target_overrides_persist`
- `surface_project_editor_target_sources_add_exclude_and_persist`
- `surface_project_editor_target_sources_refuse_conflicting_additions`
- `surface_project_editor_target_source_conflict_is_shown_and_resolved`
- `surface_project_editor_target_source_stale_exclusion_is_marked`
- `surface_project_editor_target_sources_keyboard_operates_the_section`
- `surface_project_editor_selects_a_target_for_overrides`
- `surface_project_editor_validation_blocks_save_and_build`
- `surface_project_editor_dirty_close_prompts`
- `surface_project_editor_dirty_close_can_save`
- `surface_project_editor_save_as_updates_the_root`
- `surface_project_editor_save_as_refuses_an_escaping_source`
- `surface_project_editor_libraries_edit_manual_lists_and_link_order`
- `surface_project_editor_build_status_and_last_good_image`
- `surface_project_editor_build_all_loads_a_successful_fallback_target`
- `surface_project_editor_build_all_does_not_switch_a_successful_target`
- `surface_project_editor_external_build_confirms_then_runs_and_loads`
- `surface_project_editor_external_build_failure_and_refused_trust`
- `surface_project_editor_window_close_prompts_for_a_dirty_draft`
- `surface_project_editor_window_close_can_save_and_quit`
- `surface_project_editor_window_close_exits_a_clean_editor`
- `surface_project_editor_retains_the_last_build_error_across_reopen`
- `surface_project_editor_preserves_the_selected_target_across_reopen`
- `surface_project_editor_reopen_after_debug_reflects_the_loaded_target`
- `surface_settings_apply_reload_failure_opens_the_complete_error_popup`
- `surface_settings_validation_failure_opens_the_complete_error_popup`
- `surface_settings_project_apply_reload_failure_opens_the_popup`
- `surface_load_external_project_confirms_then_builds_and_loads`
- `surface_load_external_project_cancel_runs_nothing`
- `surface_load_external_project_refused_trust_runs_nothing`
- `surface_load_external_project_direct_refusal_shows_no_card`
- `surface_chooser_open_external_project_confirms_before_loading`

Golden rows in [`tests/test_golden.cpp`](../tests/test_golden.cpp):
`chooser.hash`, `chooser-projects.hash`, `wizard-project.hash`,
`wizard-sources.hash`, `wizard-targets.hash`, `wizard-validation.hash`,
`project-editor-general.hash`, `project-editor-sources.hash`,
`project-editor-targets.hash`, `project-editor-target-sources.hash`,
`project-editor-libraries.hash`, `project-editor-build.hash`,
`project-editor-confirm.hash`, `project-editor-external.hash`,
`project-editor-retained.hash`, `load-external-confirm.hash` (plus the
per-platform `-linux` variants). The
`project-editor-target-sources.hash` frame is the Targets tab with one addition,
one exclusion and the derived effective set. `project-editor-retained.hash` is
the reopened editor's Build tab still showing a failed build's rows and LOG
button, and `settings-error.hash` is the Settings Apply & Reload failure popup
over the dialog. The wizard and editor goldens use a
fixed folder under the test build tree and show a folder by its last two path
components, so no absolute checkout path enters a hash.
