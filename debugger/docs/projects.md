# Projects in the krdbg startup chooser (Phase 2B)

The debugger's startup screen and New Project wizard described by
[`docs/project-manager-plan.md`](../../docs/project-manager-plan.md) §5.1-5.2.
This page covers the surface half: what the chooser draws, what the wizard does,
and which host hooks the surface calls. The project document schema, path rules
and the build engine are in [`project.cpp`](../src/core/project.cpp),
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
  behaviour: they call `IHostServices::choose_and_load()`.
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

Phase 2B deliberately stops here: the project-manager editor tabs, source
reordering, per-target overrides, Save As and the build/load status UI are Phase 3
work ([`docs/project-manager-plan.md`](../../docs/project-manager-plan.md) §5.3,
§10). Opening a project resolves its model through the host; building and loading
it stays on the Phase 1 project build/CLI path.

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

Golden rows in [`tests/test_golden.cpp`](../tests/test_golden.cpp):
`chooser.hash`, `chooser-projects.hash`, `wizard-project.hash`,
`wizard-sources.hash`, `wizard-targets.hash`, `wizard-validation.hash` (plus the
per-platform `-linux` variants). The wizard goldens use a fixed folder under the
test build tree and the card names a folder by its last two path components, so
no absolute path enters a hash.
