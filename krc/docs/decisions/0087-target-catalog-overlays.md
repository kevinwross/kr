# ADR 0087: User and project target-catalog overlays

- Status: accepted
- Date: 2026-12-23
- Scope: debugger target-catalog model and loader (`debugger/include/krdbg/target_catalog.h`, `debugger/src/core/target_catalog.cpp`), its consumers (`apps/demo/main.cpp`, `src/host/project_builder.*`, `src/host/build_chain.*`, `src/ui/surface.cpp`, shared `src/host/catalog_build.h`), catalog documentation. No compiler target-profile, ISA, ABI or object-format change.
- Supersedes: the toolchain-only rule in `docs/project-workflow-implementation.md` §4.1.

## Context

A target catalog is currently a single toolchain-owned document at
`share/krc/targets/<id>/catalog.json`. It is strict and portable: projects store
item ids only, and only catalogs installed with the toolchain are read. That
makes a project portable across machines with the same toolchain, but a user or
project cannot add a runtime/library variant, an extra memory region or an
example without editing the installed toolchain or forking the catalog.

G-263(d) asks for user and project catalog overlays. The owner-approved
direction is: both layers exist, project overrides user overrides toolchain,
merging is additive and patches by id, the merged catalog is strictly
revalidated, and each layer's asset paths resolve inside that layer's own allowed
root. Removal of toolchain entries is not part of the initial contract.

## Decision

### Layers and locations

There are up to three layers, applied in this order (lowest to highest
precedence):

| Layer | Document | Allowed asset root |
|---|---|---|
| Toolchain | `<prefix>/share/krc/targets/<id>/catalog.json` (existing) | the catalog directory |
| User | `<user config directory>/targets/<id>/overlay.json` | the directory containing the overlay document (`<user config directory>/targets/<id>`) |
| Project | `<project root>/.krdbg/targets/<id>/overlay.json` | the project root |

`<user config directory>` is the directory containing the active user settings
document (for example `%APPDATA%/krdbg` on Windows or `$XDG_CONFIG_HOME/krdbg`
on Linux; when the active document is the workspace user settings, its
`.krdbg` directory). The core exports the two conventional path builders and
two ready-made layer descriptors; the resolver chooses the actual directory.

A layer whose `file` is empty is absent. An overlay path with no file is also
treated as absent (overlays are optional); an overlay file that exists but is
unreadable, malformed or fails validation fails the whole layered load. There is
no partial merged catalog on failure.

### Overlay document (version 1)

An overlay is a separate document, not a partial catalog:

```json
{
  "format": "krdbg-target-catalog-overlay",
  "version": 1,
  "target": "kr232",
  "groups": [
    {
      "id": "runtime",
      "items": [
        { "id": "standard", "description": "local note" },
        { "id": "local", "label": "Local runtime",
          "units": [ { "path": "runtime/local.c", "kind": "source" } ] }
      ]
    }
  ],
  "memory": { "regions": [
    { "id": "scratch", "label": "Scratch", "start": "0x10000000",
      "size": "0x00100000", "kind": "ram" }
  ] },
  "examples": [
    { "label": "Local example", "path": "examples/local.c", "description": "..." }
  ]
}
```

- Required top-level fields: `format`, `version` (1), `target`. The target must
  equal the base catalog's target.
- Optional: `groups`, `memory` (with `regions`), `examples`.
- Unknown top-level, group, item, unit, region and example fields are errors,
  exactly as for the base catalog.
- Toolchain identity and compiler-profile fields (`display_name`,
  `project_extension`, `optimization_levels`, `default_optimization`,
  `supports_listings`, `source_extensions`) are not overlay fields; a catalog
  that wants to change them needs a new base catalog or a later overlay
  version. Overlays never add commands or arbitrary compiler flags beyond the
  existing unit `compile_flags` contract.
- Version 1 supports additions and in-place overrides only. There is no
  removal, hiding or renaming of base groups, items, regions or examples.

### Merge rules (additive, patch by id, order-preserving)

Groups are keyed by `id`:

- An existing group keeps its position. Present `label`, `required` and
  `allow_none` fields replace the base values; omitted fields keep the base
  values. `section` and `selection` are immutable: if present they must equal
  the base values (a mismatch is a conflict), because they determine the
  project's selection shape and where the editor places the group.
- A new group is appended in overlay document order and must provide `id`,
  `label`, `section`, `selection` and a non-empty `items` array.
- An existing group may be named only to patch fields or items; its `items`
  array may be omitted.

Items are keyed by `id` within their group:

- An existing item keeps its position. Every present scalar or boolean field
  (`label`, `description`, `default`, `fallback`, `far_calls`, `entry`,
  `base`) replaces the base value; omitted fields keep the base value. A
  present `units`, `requires` or `conflicts` array replaces the whole list.
- A new item is appended to its group in overlay document order and must
  provide `id`, `label` and a non-empty `units` array.
- Item ids remain unique across the whole catalog. An overlay item id that is
  owned by another group is a duplicate-item error; items cannot be moved
  between groups. An overlay cannot change an item's id.

Memory regions are complete entries keyed by `id`: an entry whose id exists
replaces that region in place (all region fields are required); a new id is
appended. Overlay regions are parsed with the base region rules (non-zero size,
hex range inside the target address width, known kind), and overlap is checked
against the final merged set.

Examples are keyed by normalized path: an overlay example whose path equals an
existing example replaces it in place; a new path is appended. A missing
example file is still a warning that omits the example, as in the base catalog.

### Strict revalidation

The merged catalog is validated once after every layer has been applied, so a
higher-precedence overlay may satisfy a reference introduced by a
lower-precedence overlay (for example a user item whose `requires` names a
project item). The final validation checks at least:

- duplicate group ids and duplicate item ids across groups;
- non-empty labels; valid group sections; `required`/`allow_none` shape for
  one-of groups; at most one default in a one-of group;
- item unit lists non-empty with no duplicate unit path; valid `entry` and
  `base` values;
- memory-region ids, sizes, address-width ranges and same-kind overlaps;
- example labels and duplicate normalized paths;
- `fallback` in the same one-of group and acyclic, `requires`/`conflicts`
  targets exist, are not self-referential or duplicated, do not contradict each
  other, and acyclic `requires` chains.

Any error fails the layered load. Structural/asset errors from an overlay are
attributed to that overlay's file; errors found by the final merged validation
are attributed to the last layer that was applied. `TargetCatalogDiagnostic`
carries the layer `file`, and `format_catalog_diagnostic(diagnostic)` uses it
when the caller passes no explicit path.

### Asset roots

Every layer has one allowed asset root (table above). Unit and example paths in
an overlay are relative to that root and follow the existing catalog path
rules: no absolute path, no `..` escape past the root, no control characters;
unit assets must exist when parsed. An overlay cannot refer to a base catalog
asset by relative path (the base root is not its allowed root); it adds its own
files under its root. Project overlays therefore use project-root-relative
paths such as `sources/extra.c`, and user overlays use paths under their own
overlay directory.

The loaded catalog records each unit's and example's layer root in
`asset_root`. Consumers must resolve assets with
`TargetCatalog::asset_path(const TargetCatalogUnit&)` or
`asset_path(const TargetCatalogExample&)`; the `asset_path(std::string_view)`
overload remains the toolchain-root lookup for compatibility.

### Core API

- `load_target_catalog_layers(TargetCatalogLayerPaths)` — loads the toolchain
  catalog and the optional user then project overlays. Returns the merged
  `TargetCatalog`, diagnostics, and the ordered `TargetCatalogLayerInfo` list
  (kind, file, resolved asset root); absent layers are omitted.
- `apply_target_catalog_overlay(base, overlay_json, overlay_file, asset_root,
  catalog, diagnostics)` — single-layer operation, validated immediately; used
  by tests and by callers that already hold a base catalog. On failure the
  output catalog is untouched.
- `target_catalog_user_overlay_path/layer(...)` and
  `target_catalog_project_overlay_path/layer(...)` — conventional locations;
  the project layer descriptor sets the allowed asset root to the project root.
- `TargetCatalogUnit::asset_root`, `TargetCatalogExample::asset_root`,
  `TargetCatalogDiagnostic::file`, and the `asset_path(unit/example)` overloads
  are additions; no base catalog JSON shape or version changes.

The host and build consumers are wired to this core API: the demo host resolves
the user overlay beside the active user settings document and the project
overlay from the open project's root (or a temporary pre-adoption root while
validating a project being opened/migrated/saved); `ProjectBuilder` uses the
same layers via `ToolchainPaths::user_config_directory` and its project root;
`BuildChain` uses them via `ToolchainPaths::user_config_directory` and
`BuildOptions::project_overlay_root` (the demo passes the source/workspace
root); the surface clears its per-target catalog cache when
`IHostServices::catalog_generation()` changes. The demo host caches the merged
catalog with a content signature over every layer document and bumps the
generation when the signature changes or the toolchain prefix, settings
location or project root changes. Units and examples resolve through the typed
`asset_path(unit)`/`asset_path(example)` overloads.

## Consequences

- A user or project can add a runtime/library variant, a boot item, memory
  regions and examples without editing the installed toolchain, while project
  documents continue to store catalog item ids.
- The base catalog contract is unchanged: existing strict parsing, diagnostics,
  callers and tests keep working. `load_target_catalog` still reads exactly one
  toolchain file.
- Merged catalogs are no longer described by a single `directory`; unit and
  example assets resolve through the typed `asset_path` overloads, which honour
  each entry's layer root. The old string overload still resolves against the
  base catalog directory.
- Catalog caching and diagnostics include overlay identity/content: the demo
  host keys its per-target catalog cache on a content signature of the
  toolchain candidate and overlay documents, reloads on an edit/add/remove and
  bumps `catalog_generation()`; the surface drops its per-target cache when the
  generation changes. Diagnostics carry the layer file; callers format them
  with `format_catalog_diagnostic(diagnostic)` (or an explicit path for the
  toolchain layer).
- Portability: a project that selects overlay item ids is portable only where
  the same overlays (or a base catalog carrying the ids) are present. A missing
  overlay is not an error, so the project's selection is reported by the
  existing validation as an unknown selection; the resolver may add a hint
  naming the expected overlay paths. This is a change from the toolchain-only
  guarantee and is documented in the user-facing project docs.
- Overlays are trusted like other project inputs for path rules: an overlay can
  add source/object units and `compile_flags`, but cannot run commands and
  cannot escape its allowed asset root. A project overlay that needs an
  out-of-root source still uses the project's explicit `external` rules; overlay
  asset paths themselves do not bypass them.
- `docs/project-workflow-implementation.md` §4.1, `debugger/docs/projects.md`
  and `krc/targets/README.md` describe the layered contract; the format,
  locations, merge rules and wiring are documented in
  `debugger/docs/target-catalog-overlays.md`.

## Alternatives considered

- **Full-replacement overlays**: a user/project catalog file that replaces the
  toolchain document wholesale. Simpler, but it duplicates the toolchain data,
  loses the toolchain's identity guarantees and breaks on toolchain updates.
  Rejected.
- **Merging JSON text before parsing**: a single parse with one directory cannot
  express per-layer asset roots and would let overlay paths be validated
  against the wrong root. Rejected.
- **Per-project overrides in the project document**: would put toolchain
  item/unit definitions in every project and duplicate the catalog model; the
  overlay keeps definitions in a reusable document outside the project v2
  schema. Rejected.
- **Allowing removal/hiding or top-level identity overrides in v1**: makes
  project selection and extension semantics unstable and needs its own
  validation rules. Deferred to a later overlay version if demand exists.
- **Letting overlays name arbitrary base assets or absolute paths**: breaks
  layer isolation and the allowed-root rule. Rejected; overlays add their own
  files under their layer root.
