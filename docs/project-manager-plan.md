# Project manager and multi-file build plan

Status: implemented, 2026-12-04 (Phases 1-4 complete)
Owner: debugger workstream; implementation splits between `debugger` and `krc`
related: `docs/dbg-command.md`, `debugger/docs/settings.md`, `debugger/src/host/build_chain.*`

**Superseded:** the project workflow (recents-first Home, single-target v2 project
files, toolchain target catalogs, the card editor, Build vs Build & Debug and the
kernel-aware builder) is specified by
[`project-workflow-implementation.md`](project-workflow-implementation.md) and its
current-state guide [`debugger/docs/projects.md`](../debugger/docs/projects.md).
This page remains the historical record of the multi-target manager; where it
conflicts with the new workflow, the new workflow is authoritative.

## 0. Decided choices

The owner confirmed these on 2026-12-04:

| Choice | Decision |
|---|---|
| Canonical project file | `project.krproj` at the folder root |
| Projects per root | exactly one |
| Paths outside the root | explicit `external` list plus advanced confirmation |
| startrekng first path | external `build.cmake` command first, native build second |
| Artifact root | `.krdbg/build`, configurable per project |
| New-project target defaults | all three enabled: kr32, kr216, kr232 |

## 1. Goal

Give krdbg a first-class multi-file project workflow:

- a folder is the project;
- a checked-in project file describes how that folder builds;
- one source tree can build for kr32, kr216 and kr232;
- the project manager can create, open, edit, save and save as a project;
- a simple path needs only “here are my sources and targets”;
- an advanced path controls libraries, flags, link inputs and external build commands;
- build artefacts are target/config isolated and never pollute the source tree;
- the existing single-image and single-source LOAD paths continue to work.

Non-goals for the first implementation:

- multi-root workspaces;
- a general package manager;
- remote builds;
- replacing CMake or Make for arbitrary external projects;
- editing source code in krdbg;
- sharing object files between VM targets.

## 2. Project root

A project is a **directory**. The directory is the portability unit: copy or move
it and its relative project file still describes it.

Rules:

1. The project file lives at the project root: `project.krproj`.
2. One project file per root. Opening a folder finds it; opening the file selects
   its parent as the root.
3. Source, include, asset and build-output paths are relative to the root.
4. A path that escapes the root is rejected by default. External sources and
   libraries must be listed under an explicit `external` section and are shown
   with a warning.
5. The root is read-only in the editor after creation. `Save As` writes a new
   file and selects a new root; moving a project means copying/moving the root.
6. Toolchain/runtime objects are not part of the root. They are resolved from the
   installed krc prefix or the staged sysroot.

The visible layout:

```text
PROJECT/
  project.krproj
  src/
  include/
  assets/
  .krdbg/
    settings.json          # project debugger settings, optional
    build/
      kr32/
        debug/
          obj/
          <name>.kr32
          <name>.kr32.map
          <name>.kr32.lst
      kr216/debug/...
      kr232/debug/...
```

`.krdbg/build/` is generated and git-ignored. The project file and sources are
tracked. The build root may be overridden by a relative `build_root` field, but
it remains inside the project.

## 3. Project file

Format: versioned JSON, UTF-8. Suggested name `project.krproj`; a named
`<name>.krproj` is accepted only when it is the single project file at the root.

```json
{
  "format": "krproj",
  "version": 1,
  "name": "startrekng",
  "description": "KR232 StartrekNG sample",
  "sources": [
    "device.cpp",
    "galaxy.cpp",
    "game.cpp",
    "klingon.cpp",
    "kr232_display.cpp",
    "kr232_input.cpp",
    "library_computer.cpp",
    "main.cpp",
    "quadrant.cpp",
    "random.cpp",
    "ship.cpp"
  ],
  "targets": {
    "kr232": {
      "output": ".krdbg/build/kr232/debug/stng.kr232",
      "optimization": "-O2",
      "far_calls": true,
      "entry": "_start",
      "base": "0x200",
      "libraries": "auto"
    }
  },
  "external": []
}
```

### Fields

| Field | Meaning |
|---|---|
| `format` | Fixed `krproj`; reject other formats. |
| `version` | Schema version; migrate known older versions, reject newer unknown ones. |
| `name` | Display name; defaults to folder name. |
| `description` | Optional user text. |
| `sources` | Shared program translation units, relative to the root. |
| `targets` | Map of enabled VM targets. |
| `targets.<id>.sources` | Optional target-only additions/exclusions. |
| `targets.<id>.output` | Optional relative image path; default under the build root. |
| `targets.<id>.optimization` | `-O0`, `-O1`, `-O2`; project overrides user settings. |
| `targets.<id>.entry`, `base` | Linker inputs where the target uses them. |
| `targets.<id>.far_calls` | Target-specific compiler/link option where needed. |
| `targets.<id>.include_paths` | Project-relative include roots. |
| `targets.<id>.defines` | Preprocessor definitions. |
| `targets.<id>.libraries` | `auto` or an object list. |
| `targets.<id>.runtime` | `auto` or an explicit runtime list. |
| `build_root` | Optional relative directory; default `.krdbg/build`. |
| `external` | Explicit external source/library paths with a reason. |
| `build` | Optional external build command for existing build systems. |

Source extensions in the simple path: `.c`, `.cc`, `.cpp`, `.cxx`, `.s`.

### External build command

For projects with an existing build recipe:

```json
"build": {
  "kind": "external",
  "command": ["cmake", "-DKRC=<krc>", "-DKRLD=<krld>", "-P", "build.cmake"],
  "image": "build/stng.kr232"
}
```

Rules:

- `command` is an argv array; krdbg never concatenates a shell string.
- `<krc>`/`<krld>`/`<sysroot>` placeholders expand from the resolved toolchain.
- The project manager asks for explicit confirmation before the first run.
- `image` is project-relative and is loaded through the normal adapter path.
- External command builds do not get incremental caching in phase 1.

## 4. Multi-target semantics

- `sources` are shared by every enabled target by default.
- The same source tree builds for kr32, kr216 and kr232 with separate objects,
  images and maps.
- Per-target overrides add or exclude files, flags, libraries and link options.
- Objects are never reused across targets; the cache key includes target,
  optimization, flags, include paths and defines.
- The active target controls which image is loaded and which artifact directory is
  shown.
- “Build All” builds each enabled target independently and reports failure per
  target; a failure in one target does not erase another target’s last good image.

## 5. UI

### 5.1 Startup screen

Extend the empty-state surface:

```text
START A SESSION
  OPEN PROJECT    NEW PROJECT
  OPEN IMAGE      OPEN SOURCE
  QUIT

PROJECTS
  startrekng      kr232
  tetris          kr32

RECENT FILES
  ...
```

- `OPEN PROJECT` selects a folder, then resolves `project.krproj`.
- `NEW PROJECT` selects/creates a folder and starts the wizard.
- Recent entries are recent project roots, stored in user settings.
- Keyboard shortcuts: `P` open project, `N` new project, existing `O` open
  source/image, `Q` quit.

### 5.2 New Project wizard

Three pages:

1. **Project** — folder, project name, optional description, build root preview.
2. **Sources** — scan the folder recursively for supported extensions; select,
   add files outside the scan, remove, reorder.
3. **Targets** — all three are enabled by default (kr32/kr216/kr232); the user
   may disable any; choose the default build target; show resolved artifact paths
   and automatic libraries.

Then **Create**. The wizard writes `project.krproj` and its default directories.
It never copies or rewrites source files. If the folder already contains a
project file, offer to open it instead.

### 5.3 Project manager editor

A modal or dedicated editor, with the root shown read-only:

```text
PROJECT  startrekng
Root: /repo/stng                    [read-only]

[General] [Sources] [Targets] [Libraries] [Build]

SOURCES
  device.cpp
  galaxy.cpp
  game.cpp
  ...
  [Add Files] [Add Folder] [Remove] [Move Up] [Move Down]
  (libs: automatic)

TARGETS
  [x] kr32   [x] kr216   [x] kr232

                    [Save] [Save As] [Cancel]
```

- `General`: name, description, build root, read-only root.
- `Sources`: ordered shared list; target overrides in an advanced section.
- `Targets`: checkboxes and per-target tabs (output, optimization, entry/base,
  includes, defines, far-calls).
- `Libraries`: automatic runtime by default; manual list for extra objects or
  libraries; external paths are marked.
- `Build`: build root, output preview, clean/rebuild, external command option.
- Dirty state blocks closing without Save/Discard/Cancel.
- Validation errors are attached to the offending field and block Save/Build.

`Save` writes the root project file. `Save As` selects a new folder/file and
updates the root; it validates that every source is either inside the new root or
explicitly external.

### 5.4 Main-surface project state

- Title/status: project name and active target.
- A `PROJECT` or `BUILD` toolbar action opens the manager/build view.
- A target selector switches the active target; source list remains the same.
- Build/clean output is reported with per-target status.
- On successful build, load the target image and refresh the source list.

## 6. Build engine

### 6.1 Native builds

`host::BuildChain` grows from single-source to project orchestration:

1. Validate the project and resolve paths.
2. For every source unit: compile to `obj/<target>/<unit>.kro` with target,
   optimization, defines, includes and source-root.
3. Resolve runtime objects:
   - kr32: sysroot runtime objects;
   - kr216: staged runtime sources compiled per build (current path);
   - kr232: sysroot runtime packages and startup.
   Automatic mode selects the standard runtime. Explicit mode uses the project’s
   list.
4. Link with krld in manifest order: runtime/startup first, then ordered user
   objects.
5. Write the image, map and listing atomically under the target/config directory.
6. Return the image path, commands, diagnostics and artifact list for the UI.

The existing single-source build becomes a one-unit project internally, so there
is one build path rather than two.

### 6.2 Incremental builds

Phase 2 adds a conservative cache:

- key: target, optimization, compiler flags, defines, include paths, source
  content hash and runtime version;
- snapshot restore only when every dependency is unchanged;
- delete-on-corruption and full rebuild fallback;
- clean removes only `.krdbg/build/<target>/<config>/`, never sources.

### 6.3 External builds

Phase 1 supports the manifest’s external command as the escape hatch for
`stng/build.cmake`. The command runs with the resolved toolchain environment and
the project root as working directory; output must name the image path. No shell,
no string interpolation of user paths beyond the documented placeholders.

## 7. startrekng pilot

`vm/kr232/examples/stng/build.cmake` is the reference multi-file recipe:

- 11 program units in link order;
- 6 runtime units: `crt0`, `fileio_full`, `libc_full`, `cons`, `display`,
  `display_call`;
- `--far-calls` on every compile;
- `--entry=_start --base=0x200`.

The native project build's full-runtime fallback requires the far-call package
copies staged under `kr232/lib/debug-runtime/far` and fails with an error naming
that directory when they are missing; the narrow package objects are kept for
the package-only and fileio-first attempts. The native stng row opts out of GC to
match the external `build.cmake` recipe, which links without `--gc-sections`.

Acceptance for the pilot:

1. Create `project.krproj` at `vm/kr232/examples/stng/`.
2. The external-build field runs `build.cmake` with the resolved toolchain and
   loads its image first; this is the phase-1 acceptance path.
3. A native project build then produces `.krdbg/build/kr232/<config>/stng.kr232`
   with the same behaviour as `build.cmake`.
4. Breakpoints and source resolution work across every program unit.
5. The same source tree can be enabled for kr32 and kr216 where it builds, with
   separate artifacts; refused target-specific source overrides are diagnosed.

## 8. Files and interfaces

Proposed modules:

```text
debugger/include/krdbg/project.h       model, target profile, validation errors
debugger/src/core/project.cpp          parser, writer, path resolution
debugger/src/host/project_builder.*    native multi-unit build and artifact plan
debugger/src/ui/project_manager.*      dialog/wizard/editor
```

Extend:

- `window.h`/platform pickers: folder selection for OPEN PROJECT;
- `host::BuildChain`: project build entry point;
- `apps/demo/main.cpp`: `--project`, project startup, recent roots;
- `settings`: recent projects and toolchain configuration, not project build
  settings;
- `window.h`/file dialogs: folder picker and project-extension filter.

New CLI shape:

```text
krdbg --project <folder-or-project.krproj> [--target kr232] [--build]
krdbg_demo --project <folder> --target kr232 --build
```

## 9. Tests

### Unit

- project parser: required fields, version, unknown fields, target map, relative
  paths, external entries;
- path resolution: inside root, `..` refusal, Windows/Linux separators, spaces and
  non-ASCII names;
- target profile defaults and overrides;
- artifact path selection per target/config;
- validation error messages;
- external command argv construction (no shell).

### Integration

- create a project from a temporary folder via the wizard/model;
- build one source tree for kr32, kr216 and kr232; verify three independent images;
- verify `.krdbg/build/<target>/<config>/` contents and no source-tree writes;
- build `stng` natively and/or via `build.cmake`, load it, break in multiple units;
- move the project folder and rebuild; relative paths still resolve;
- stale project version and invalid target are rejected;
- project save/save-as round-trips without changing source files;
- recent-project persistence uses user settings.

### UI

- startup project list, empty state, keyboard actions;
- new-project wizard pages and validation;
- source add/remove/reorder;
- target checkbox/override tabs;
- dirty-close prompt;
- build status and per-target errors;
- settings dialog and project manager do not overlap or disagree about target.

## 10. Implementation phases

### Phase 1 — model and CLI

- `project.h`/`project.cpp` + parser/writer/validation.
- Root/path rules and external entries.
- `--project` and project discovery.
- Native multi-unit build in `BuildChain`.
- Artifact layout and startrekng pilot (external command first, native second).
- Tests: parser, paths, multi-target build, artifact isolation.

### Phase 2 — startup and wizard

- Startup project section and recent roots.
- New Project wizard with folder/source/target pages.
- Save + create project file.
- Tests: wizard model, empty state, recent persistence.

### Phase 3 — editor and build UI

- Project manager editor tabs.
- Source add/remove/reorder and target overrides.
- Save As, dirty state, validation and build status.
- Goldens and interaction tests.

### Phase 4 — advanced build

- Manual libraries, runtime list, link order.
- External command confirmation and execution.
- Incremental cache and clean.
- Cross-target build-all.
- startrekng native parity and regression rows.

## 11. Risks and decisions

The decisions in section 0 are settled for phase 1. Risks that remain:

- **Scope creep:** do not implement a package manager or CMake parser. External
  command is the explicit escape hatch.
- **Portability:** `external` paths are the only exception; project moves must not
  rewrite sources.
- **Target divergence:** because objects differ by target, never share build
  artefacts across targets; share only source lists and target-independent
  preferences.
- **Security:** external commands are arbitrary code. Require explicit trust and
  use argv execution only.
- **Toolchain:** project files must not hard-code an absolute krc prefix; use the
  configured toolchain and placeholders.
- **Path case:** canonicalize and compare paths case-appropriately on Windows;
  preserve source path spelling for KDBG resolution.
- **Future multi-root:** not part of phase 1; the one-project-per-root decision can
  be revisited only as a deliberate later feature.

## 12. Definition of done

- The folder-root rules and project schema are implemented and documented.
- A user can create, open, edit, save and save-as a project.
- One source tree builds for kr32, kr216 and kr232 into isolated artifacts.
- `stng` builds and debugs through the project flow.
- The simple path requires only folder + sources + targets.
- The advanced path controls libraries/flags/link inputs/external commands.
- Single source and single image LOAD still work.
- Full Windows and Linux Debug gates pass; goldens, row counts and docs are
  updated in the integration commit.
