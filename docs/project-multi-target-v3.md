# Multi-target project document v3 (`.krproj`)

**Status:** core implemented 2026-12-23 (G-263(e)); builder, host, save paths and
editor wiring are scheduled separately. Decision record:
[ADR 0086](../krc/docs/decisions/0086-multi-target-project-document-v3.md).
Code: [`debugger/include/krdbg/project.h`](../debugger/include/krdbg/project.h),
[`debugger/src/core/project.cpp`](../debugger/src/core/project.cpp), tests in
[`debugger/tests/test_project.cpp`](../debugger/tests/test_project.cpp).

This page is the schema and integration contract for the version-3 multi-target
project document. The single-target version-2 contract remains the one in
[`project-workflow-implementation.md`](project-workflow-implementation.md) §5;
v3 adds a document that carries several target profiles and reuses the same
per-target model, validation and catalog rules.

## 1. Files and version discrimination

| Extension | Document | Meaning |
|---|---|---|
| `.kr32proj`, `.kr216proj`, `.kr232proj` | `version: 2` | single-target; the extension names the target and must equal `target` |
| `.krproj` | `version: 1` | legacy multi-target document; read-only migration input, converted to one v2 file |
| `.krproj` | `version: 3` | multi-target document: shared fields plus a `targets` profile map |

The `.krproj` extension is shared by v1 and v3: `project_document_version(text)`
reads only the JSON envelope and returns the integer `version` (or nullopt when
it is not a JSON object with a non-negative integer version). A root holds
exactly one active project: one v2 target-extension file **or** one v3
`.krproj`.

Rejected combinations:

- v2 document in `.krproj` — `UnsupportedVersion`: version 2 requires a target
  extension.
- v3 document in `.kr32proj`/`.kr216proj`/`.kr232proj` — `UnsupportedVersion`:
  version 3 requires `.krproj`.
- A legacy v1 document opened as v3, or a v3 document read by the v1 or v2
  parser — `UnsupportedVersion`, with a message naming the actual format.

## 2. Schema

```json
{
  "format": "krproj",
  "version": 3,
  "name": "formtest",
  "description": "",
  "build_root": ".krdbg/build",
  "sources": ["sources/main.cpp", "sources/formtest.cpp"],
  "targets": {
    "kr32": {
      "optimization": "-O2",
      "listings": false,
      "selections": { "runtime": "standard" },
      "output": "",
      "entry": "",
      "base": "",
      "far_calls": false,
      "include_paths": [],
      "defines": [],
      "custom_objects": []
    },
    "kr232": {
      "optimization": "-Os",
      "listings": false,
      "selections": {
        "runtime": "standard",
        "libraries": ["display", "input"],
        "kernel": "minimal"
      },
      "output": "",
      "entry": "",
      "base": "",
      "far_calls": true,
      "include_paths": ["include/kr232"],
      "defines": ["KR232=1"],
      "custom_objects": ["custom/extra.kro"]
    }
  },
  "external": [
    { "path": "../shared", "reason": "shared math library" }
  ],
  "build": null
}
```

All fields are required to be well-shaped when present; unknown fields in the
root or in a target profile are errors. Except `targets` itself and `format` /
`version`, every field may be omitted: a target profile may be written as `{}`
and still validates structurally. The canonical writer emits every field.

### 2.1 Shared top-level fields

| Field | Type | Default / rule |
|---|---|---|
| `format` | string | must be `"krproj"` |
| `version` | integer | must be `3` |
| `name` | string | `""`; `resolve_name` falls back to the root leaf, then `"project"` |
| `description` | string | `""` |
| `build_root` | path string | `".krdbg/build"`; project-relative, inside the root |
| `sources` | string array | ordered shared source list for every target; each path project-relative or covered by `external`; duplicates rejected |
| `targets` | object | required and non-empty; keys are target ids, values are profiles |
| `external` | object array | `{ "path", "reason" }`; an outside path used by any shared or per-profile field must be covered here |
| `build` | object or `null` | the existing external-build escape hatch: `{ "kind": "external", "command": [...], "image": "..." }` |

`target` is **not** a v3 field. `sources` is shared; v3 has no per-target
add/exclude list.

### 2.2 `targets` map

- Keys must be ids from `target_ids()` — currently `kr32`, `kr216`, `kr232` —
  in any JSON order. Unknown ids are `InvalidTarget` at `targets.<id>`.
- The map is non-empty; `NoTargets` otherwise.
- A duplicate spelling of the same target (for example both `"kr32"` and
  `"KR32"`) is `DuplicateTarget`; ids are compared case-insensitively for this
  check while valid ids are the lowercase canonical spellings.
- Canonical writers and `target_profile_ids()` order profiles by
  `target_ids()` (`kr32`, `kr216`, `kr232`); ids outside the known set (only
  possible in a malformed programmatic model) follow in map order so they can
  still be inspected.

### 2.3 Target profile fields

Each `targets.<id>` value is an object with these fields (all optional at parse
time, all emitted by the writer). Defaults match the single-target model.

| Field | Type | Default | Rule |
|---|---|---|---|
| `optimization` | string | `"-O2"` | one of `-O0`, `-O1`, `-O2`, `-Os`; must be offered by the target catalog |
| `listings` | bool | `false` | must be supported by the target catalog |
| `selections` | object | `{}` | catalog group id -> one-of string / `null` for none / many array of item ids; same model as v2 `ProjectSelections` |
| `output` | string | `""` | project-relative image path inside the root (`resolve_output` defaults to `<build_root>/<target>/debug/<name>.<target>`) |
| `entry` | string | `""` | symbol name, no whitespace/control characters |
| `base` | string | `""` | decimal or `0x`-hex address |
| `far_calls` | bool | `false` | passed to the builder |
| `include_paths` | string array | `[]` | project-relative or external-covered; duplicates rejected |
| `defines` | string array | `[]` | `NAME` or `NAME=VALUE`, identifier before `=` |
| `custom_objects` | string array | `[]` | ordered object paths, project-relative or external-covered; duplicates rejected |

`selections` is validated against the catalog for that profile's target:
required groups present, one-of cardinality, many arrays, unknown group/item
ids, `none` only when `allow_none`, `requires`/`conflicts`. Missing selection
groups take the catalog defaults when a catalog is supplied (`apply_catalog_defaults`);
`kernel`/`bios` groups exist only for targets whose catalog declares them.

## 3. Model and resolution API (`krdbg::project`)

```cpp
struct TargetProfile {
    std::string optimization = "-O2";
    bool listings = false;
    ProjectSelections selections;
    std::string output, entry, base;
    bool far_calls = false;
    std::vector<std::string> include_paths, defines, custom_objects;
};

struct MultiTargetProject {
    std::uint32_t version = 3;
    std::string name, description;
    std::string build_root = ".krdbg/build";
    std::vector<std::string> sources;
    std::map<std::string, TargetProfile> targets;
    std::vector<ExternalEntry> external;
    std::optional<ExternalBuild> build;
};

using TargetCatalogMap = std::map<std::string, const TargetCatalog*>;
```

Resolution keeps the builder and editor on the existing single-target `Project`:

```cpp
// Shared fields + targets[target] + version = 2 (kProjectFormatVersion).
TargetResolutionResult resolve_target_project(const MultiTargetProject&, std::string_view target);
// TargetResolutionResult { bool ok; Project project; Diagnostics diagnostics; }
// Fails with InvalidTarget for an unknown target or one with no profile, and
// lists the profiled targets in the message.

TargetProfile target_profile_from_project(const Project&);       // inverse for one target
MultiTargetProject multi_target_from_project(const Project&);    // promote a v2 Project to a one-profile v3 document
bool has_target_profile(const MultiTargetProject&, std::string_view target);
std::vector<std::string> target_profile_ids(const MultiTargetProject&);  // canonical order
```

`resolve_target_project` is pure: it does not apply catalog defaults or validate.
`resolve_project_file(multi, root)` gives `<root>/<resolve_name>.krproj`; the
resolved `Project` has no document identity and must not be passed to
`resolve_project_file(const Project&, root)` as if it were a v2 file.

## 4. JSON, defaults and validation API

```cpp
std::string multi_target_project_to_json(const MultiTargetProject&);
bool multi_target_project_from_json(std::string_view, MultiTargetProject&, Diagnostics&);
bool multi_target_project_from_json(std::string_view, const TargetCatalogMap&,
                                    MultiTargetProject&, Diagnostics&);

Diagnostics apply_catalog_defaults(MultiTargetProject&, const TargetCatalogMap&);
Diagnostics validate_multi_target_project(const MultiTargetProject&, std::string_view root = {});
Diagnostics validate_multi_target_project(const MultiTargetProject&, const TargetCatalogMap&,
                                           std::string_view root = {});
```

- **Canonical writer.** Root field order is `format`, `version`, `name`,
  `description`, `build_root`, `sources`, `targets`, `external`, `build`;
  profiles are `optimization`, `listings`, `selections`, `output`, `entry`,
  `base`, `far_calls`, `include_paths`, `defines`, `custom_objects`, written in
  canonical target order. Indentation is two spaces; `build` is explicit `null`
  when absent; a minimal one-profile document writes as:

  ```json
  {
    "format": "krproj",
    "version": 3,
    "name": "",
    "description": "",
    "build_root": ".krdbg/build",
    "sources": [
      "main.cpp"
    ],
    "targets": {
      "kr232": {
        "optimization": "-O2",
        "listings": false,
        "selections": {},
        "output": "",
        "entry": "",
        "base": "",
        "far_calls": false,
        "include_paths": [],
        "defines": [],
        "custom_objects": []
      }
    },
    "external": [],
    "build": null
  }
  ```

  Round-trip is byte-for-byte: parse (with or without catalogs) then write gives
  the same canonical text. Selection shape (one-of string/null vs many array)
  comes from the catalog metadata recorded by `apply_catalog_defaults`, or from
  the multi-element heuristic when the model never touched a catalog, exactly as
  in v2.
- **Structural validation** (`validate_multi_target_project(project, root)`):
  version, non-empty known targets without duplicate spellings, shared
  `build_root`/`sources`/`external`/`build`, and every profile's
  optimization/entry/base/output/include paths/defines/custom objects. It does
  not apply defaults and does not run catalog rules.
- **Catalog validation** (`validate_multi_target_project(project, catalogs, root)`):
  the structural rules plus, for each profiled target that has a catalog in
  `catalogs`, optimization offer, listings support, source extensions and
  selection rules. A profiled target with no catalog entry is validated
  structurally only. A catalog whose `target` is not the profile id is
  `TargetMismatch` at `targets.<id>`. Defaults are not applied by validation
  itself; call `apply_catalog_defaults` first (the JSON/load/save helpers do).
- **Field paths.** Shared fields keep v2 paths (`sources[2]`, `build.kind`,
  `external[0].reason`). Profile fields are rooted at the profile:
  `targets.kr232.optimization`, `targets.kr232.selections.libraries[1]`,
  `targets.kr232.include_paths[0]`, `targets.kr32.custom_objects[2]`.
- **Defaults.** `apply_catalog_defaults(multi, catalogs)` fills omitted
  selections for every profiled target whose catalog is supplied (one-of default
  item, default-marked many items) and records the many-group shape. A catalog
  for the wrong target is an error at `targets.<id>`.

## 5. Discovery, loading and saving

```cpp
struct DiscoveryResult {
    bool ok, legacy, multi_target;
    ProjectLocation location;
    Diagnostics diagnostics;
};

struct LoadResult {
    bool ok, legacy, multi_target;
    ProjectLocation location;
    Project project;                 // v2, or the resolved profile when target was supplied
    MultiTargetProject multi_project;
    v1::Project legacy_project;
    Diagnostics diagnostics;
};

LoadResult load_project(std::string_view root_or_file,
                        const TargetCatalog* catalog = nullptr,
                        std::string_view target = {});
MultiTargetLoadResult load_multi_target_project(std::string_view root_or_file,
                                                const TargetCatalogMap& catalogs = {});
bool save_multi_target_project_file(const std::string& path, const MultiTargetProject&,
                                    Diagnostics&);
bool save_multi_target_project_file(const std::string& path, const MultiTargetProject&,
                                    const TargetCatalogMap&, Diagnostics&);
```

Discovery classifies a `.krproj` by its `version`:

- v1 -> legacy slot (`legacy = true`); v3 -> active slot
  (`multi_target = true`); unreadable, malformed or wrong-version `.krproj`
  stays in the legacy slot so the loader reports the precise diagnostic.
- Active files are the v2 target-extension files plus the v3 `.krproj` files.
  One active file is chosen; two or more are `MultipleProjectFiles` (listing the
  filenames). Legacy files are ambiguous only when two exist and no active
  project exists.
- A legacy v1 `.krproj` beside an active project is left in place: the active
  project wins (the existing v2-over-legacy rule extended to v3).

`load_project`:

- v1 document -> unchanged legacy read-only result (`legacy = true`,
  `legacy_project` populated); `legacy_project` never counts as a v2/v3
  project.
- v2 document -> unchanged. A non-empty `target` that differs from the
  document's target is `TargetMismatch`.
- v3 document with `target`:
  - structural checks run first;
  - `resolve_target_project` produces the single-target view;
  - with `catalog`, the catalog's target must equal `target` (`TargetMismatch`
    otherwise); catalog defaults are applied to the selected profile (and
    recorded in `multi_project` too), then catalog + structural validation runs
    through `validate_multi_target_project`;
  - `project` is the resolved, defaults-applied `Project`; `multi_project` is
    the whole document with the selected profile normalized; `ok = true`.
- v3 document without `target`: fails with `InvalidTarget` at `target`, but
  `multi_target = true` and `multi_project` still hold the parsed document, so
  callers can show the profiled targets. `project` is empty.
- `load_multi_target_project`: loads a v3 `.krproj` without choosing a target,
  applies catalog defaults for every profiled target with a catalog and
  validates the document; refuses legacy v1 and v2 target-extension files.

`save_multi_target_project_file`:

- path must name a `.krproj` (a target-extension path is `NotAProjectFile`);
- refuses if the folder holds any other project file — v2, v3 or legacy —
  (`MultipleProjectFiles`);
- refuses to overwrite an existing version-1 legacy document at that path
  (`LegacyProjectReadOnly`); the legacy file is read-only;
- with catalogs: normalizes a copy with `apply_catalog_defaults`, validates
  structurally and against the catalogs; without catalogs: validates
  structurally; writes nothing on any error;
- writes the canonical JSON plus a trailing newline. Overwriting the same v3
  document is allowed.

## 6. Coexistence and v1 migration

- **v2 is unchanged.** `.kr32proj`/`.kr216proj`/`.kr232proj` keep their
  single-target schema, writer order and validation. The v2 save still refuses
  a folder containing a v2 file, a legacy file or a v3 `.krproj`; a v2 save
  cannot overwrite a v3 document because the extensions differ. The v2 parser
  and validator reject a v3 document with `UnsupportedVersion`.
- **v1 is unchanged.** `v1::project_from_json`, `legacy_target_choices`,
  `convert_legacy_project`, `save_converted_legacy_project` and the `.bak`
  rename keep the migration contract: one chosen target becomes a v2
  `<name>.<target>.proj`, and the old file is renamed. A v1 file is never
  overwritten or saved as v1; a v3 save over a v1 file is refused with
  `LegacyProjectReadOnly`.
- **v1 -> v3 is explicit.** `multi_target_from_project` promotes a converted
  v2 model to a one-profile v3 document; the editor adds further profiles.
  Silent v1 -> v3 conversion is not offered because v1's per-target source
  add/exclude lists, runtime/library modes and manual object lists have no
  lossless v3 representation (v3 sources are shared; selections are catalog
  ids and custom objects are one ordered list).

## 7. Wiring still to do (not part of the core change)

The core model/API and tests are implemented. The following call sites still
consume only v2 and need a separate change (see ADR 0086):

1. **`debugger/src/core/project_host.cpp`**:
   - `infer_target_for_project_file` and `describe_recent_project` call
     `load_project(file)` without a target. For a v3 file they currently get
     `!ok`; use `discovered.multi_target` / `loaded.multi_target` with
     `target_profile_ids(loaded.multi_project)` and the chosen target.
   - `ProjectHost::open` / `record` / the recents new-project path must carry
     `multi_target` and `multi_project` (or resolve a target when the caller
     supplied one) and record recent entries with the selected target.
2. **`debugger/src/host/project_builder.cpp`**: `load_project(root, working_dir)`
   first loads structurally with no target and reads `loaded.project.target` to
   find the catalog. For a v3 file, choose the target first (explicit parameter
   or locked model), then call `load_project(request, &catalog, target)`; keep
   the existing resolved-project build plan unchanged.
3. **`debugger/src/host/build_chain.*` and `debugger/apps/demo/main.cpp`**:
   - target selection for open/build/save (`target: "kr232"` / active profile),
     v3 document state alongside the resolved `Project`;
   - save paths route v3 documents to `save_multi_target_project_file` and v2
     to `save_project_file`; Save As target switching edits a profile rather
     than rewriting a v2 document;
   - recents identity remains canonical path + target.
4. **`debugger/src/ui/surface.cpp`, `debugger/include/krdbg/surface.h`**: show
   the project's profiled targets instead of a single target badge; the editor
   edits the resolved profile for the selected target and writes it back with
   `target_profile_from_project` into `multi_project.targets[target]`
   (shared fields stay on the document). Add/remove profile actions need a
   product decision before UI work.
5. **`debugger/docs/KRDbgUserGuide.md`, `debugger/docs/projects.md`,
   `docs/project-workflow-implementation.md`, `gaps.md`** (G-263(e) row): update
   once UI/host wiring lands; the core schema lives here and in ADR 0086.

## 8. Verification

The core is covered by 11 new `KRDBG_TEST` cases in
[`debugger/tests/test_project.cpp`](../debugger/tests/test_project.cpp)
(37 cases in the file, all passing in an isolated build of
`project.cpp` + `target_catalog.cpp` + `test_main.cpp` + `test_project.cpp`
with both MSVC 19.52 `/W4 /WX` and GCC 15.2
`-Wall -Wextra -Wpedantic -Werror` on an ext4 copy), covering:
covering:

- file names, `.krproj` version sniffing and profile/default resolution;
- parse/write canonical round-trip, including the exact minimal document and
  explicit-`none` selections;
- unknown fields, bad shape, missing/empty/unknown/duplicate targets and
  version/extension separation;
- structural path/value/external/build rules with `targets.<id>.` fields;
- catalog validation (optimization offer, listings, selection rules,
  requires/conflicts, catalog mismatch) and per-profile defaults;
- version-aware discovery and legacy/v2/v3 coexistence;
- save/load round-trips, target-specific resolution, safe no-target load, save
  refusals (wrong extension, collision, legacy overwrite, bad model);
- v2 -> v3 promotion and the v2 target-argument contract.

No shared CMake configure/build was run for this core change; the full gate is
owed when the host/builder/UI wiring lands. The isolated harness is the MSVC
inner loop for this unit only.
