# Target catalog overlays

Status: **implemented end to end** — core loader, demo host, project builder,
single-source BuildChain and the surface catalog cache. The overlay model and
loader live in `debugger/include/krdbg/target_catalog.h` and
`debugger/src/core/target_catalog.cpp`; the ADR is
[`krc/docs/decisions/0087-target-catalog-overlays.md`](../../krc/docs/decisions/0087-target-catalog-overlays.md).
The consumers resolve the same layers and reload when an overlay or base
document changes; see *Wiring* below.

## Layers and precedence

| Layer | Location | Allowed asset root |
|---|---|---|
| Toolchain | `<prefix>/share/krc/targets/<id>/catalog.json` (existing) | the catalog directory |
| User | `<user config directory>/targets/<id>/overlay.json` | `<user config directory>/targets/<id>` (the overlay file's directory) |
| Project | `<project root>/.krdbg/targets/<id>/overlay.json` | the project root |

Precedence is **project > user > toolchain**. `<user config directory>` is the
directory holding the active user settings document (for example
`%APPDATA%/krdbg` on Windows, `$XDG_CONFIG_HOME/krdbg` on Linux, or
`<workspace>/.krdbg` when the workspace user-settings file is active).

A layer with an empty path is absent. An overlay path with no file is also
treated as absent; the base catalog still loads. An overlay that exists but is
unreadable, malformed or invalid fails the whole layered load. There is no
partial merged catalog on failure.

When the active user settings document is a workspace file
(`<project root>/.krdbg/user-settings.json`), the user and project overlay
paths are the same document. The host and shared builder resolver load it once
as the project layer, so its asset paths resolve against the project root;
it is not applied twice under two asset roots.

The core exposes:

- `target_catalog_user_overlay_path(user_config_directory, target_id)` and
  `target_catalog_project_overlay_path(project_root, target_id)`;
- `target_catalog_user_overlay_layer(...)` and
  `target_catalog_project_overlay_layer(...)` — ready-made layer descriptors;
  the project descriptor sets the allowed asset root to the project root.

## Overlay document

An overlay is a **separate** document, not a partial catalog. Version 1:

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
    },
    {
      "id": "printf", "label": "Printf", "section": "libraries",
      "selection": "one", "required": true,
      "items": [
        { "id": "standard", "label": "Standard printf", "default": true,
          "units": [ { "path": "runtime/printf.c", "kind": "source" } ] },
        { "id": "minimal", "label": "Minimal printf",
          "units": [ { "path": "runtime/printf_min.c", "kind": "source" } ] }
      ]
    }
  ],
  "memory": {
    "regions": [
      { "id": "scratch", "label": "Scratch", "start": "0x10000000",
        "size": "0x00100000", "kind": "ram" }
    ]
  },
  "examples": [
    { "label": "Local example", "path": "examples/local.c", "description": "..." }
  ]
}
```

- Required: `format` = `"krdbg-target-catalog-overlay"`, `version` = `1`,
  `target` (must equal the base catalog target).
- Optional: `groups`, `memory` (with `regions`), `examples`. An overlay with
  none of them is a valid no-op.
- Unknown fields at every level are errors, matching the base catalog's strict
  parsing.
- `display_name`, `project_extension`, `optimization_levels`,
  `default_optimization`, `supports_listings` and `source_extensions` belong to
  the toolchain catalog and are **not** overlay fields. Remove/replace an
  installed toolchain catalog for those.
- Version 1 is additive and patch-by-id only. There is no removal, hiding or
  renaming of base entries.

Group and item fields are the base catalog's fields (`groups[].label`,
`section`, `selection`, `required`, `allow_none`, `items[]`; item `label`,
`description`, `default`, `fallback`, `units`, `user_units`, `far_calls`, `entry`,
`base`, `requires`, `conflicts`; unit `path`, `kind`, `far_calls`, `entry`, `base`,
`compile_flags`).

`user_units` is optional: when a project selects the separate kr232 User runtime
option and also selects a boot kernel, these units replace the item's normal
`units` (the Standard/Full runtime and the display library use this for their
user-mode variants). An item without `user_units` keeps its normal units.

## Merge rules

### Groups

- Existing group id: position preserved. Present `label`, `required`,
  `allow_none` replace the base values; omitted fields keep the base value.
  `section` and `selection`, if present, must equal the base values (a change is
  a `conflict` error). `items` may be omitted; if present, its entries patch or
  add items.
- New group id: appended in overlay document order. Must provide `id`, `label`,
  `section` (`"libraries"` or `"boot"`), `selection` (`"one"` or `"many"`) and a
  non-empty `items` array.

### Items

- Existing item id in the same group: position preserved. Present scalar/boolean
  fields replace the base field; omitted fields keep the base value. Present
  `units`, `requires` or `conflicts` replaces the whole array. A new unit list
  must be non-empty.
- New item id: appended to the group in overlay document order. Must provide
  `id`, `label` and a non-empty `units` array.
- Item ids stay unique across the whole catalog; an id owned by another group
  is a `duplicate_item` error. Items cannot move between groups and an overlay
  cannot change an item's id.

### Memory regions and examples

- `memory.regions` entries are complete region objects keyed by `id`: an
  existing id replaces the region in place (all region fields required); a new
  id is appended. Range, kind and overlap rules apply to the final merged set.
- `examples` entries are keyed by normalized path: an existing path replaces
  the example in place; a new path is appended. A missing example file remains
  a warning that omits the example, as in the base catalog; unit assets must
  exist.

## Validation

The merged catalog is validated **once after all layers are applied**, so a
higher-precedence overlay can satisfy a reference introduced by a
lower-precedence overlay (for example a user item that `requires` a project
item). Validation covers duplicate group/item ids, one-of defaults and
`required`/`allow_none` contradictions, item labels/units/duplicate unit paths,
entry/base syntax, memory-region ids/ranges/same-kind overlaps, example labels
and duplicate paths, and `fallback`/`requires`/`conflicts` targets, cycles and
contradictions.

Diagnostics carry the layer file that produced them
(`TargetCatalogDiagnostic::file`) and `format_catalog_diagnostic(diagnostic)`
uses it when no explicit path is passed. Structural/asset errors from an
overlay are attributed to that overlay; errors found by the final merged
validation are attributed to the last applied layer.

## Asset roots

A unit or example path in an overlay is **relative to that layer's allowed
asset root** and follows the existing catalog path rules: no absolute path, no
`..` escape past the root, no control characters; unit assets must exist when
parsed. An overlay cannot reach a base catalog asset by relative path because
the base directory is not its allowed root; it adds its own files under its
root. Project overlays therefore use paths relative to the project root (for
example `sources/extra.c`); user overlays use paths under their overlay
directory.

Each loaded unit and example records its layer root in `asset_root`. Consumers
must resolve it with the typed overloads:

```cpp
const std::string object = catalog.asset_path(unit);      // TargetCatalogUnit
const std::string example = catalog.asset_path(example);  // TargetCatalogExample
```

`asset_path(std::string_view relative)` remains the toolchain-root lookup for
older callers. A hand-built model whose units/examples have an empty
`asset_root` falls back to `TargetCatalog::directory`.

## Core API

```cpp
krdbg::TargetCatalogLayerPaths layers;
layers.toolchain = krdbg::target_catalog_path_from_sysroot(sysroot, target);
layers.user = krdbg::target_catalog_user_overlay_layer(user_config_directory, target);
layers.project = krdbg::target_catalog_project_overlay_layer(project_root, target);

krdbg::TargetCatalogLayeredLoadResult loaded =
    krdbg::load_target_catalog_layers(layers);
if (!loaded.ok) {
    // loaded.diagnostics.items: each diagnostic.file names its layer.
}
```

- `load_target_catalog_layers` — toolchain + optional user + optional project;
  returns `catalog`, `diagnostics`, and ordered `layers` (`kind`, `file`,
  `asset_root`) for the layers actually read. On failure `catalog` and `layers`
  are empty.
- `apply_target_catalog_overlay(base, overlay_json, overlay_file, asset_root,
  catalog, diagnostics)` — applies one overlay document to an already-parsed
  base and validates immediately; leaves `catalog` untouched on failure.
- `TargetCatalogLayerKind` — `Toolchain`, `User`, `Project`.

## Wiring

All catalog consumers use the layered loader (ADR 0087):

1. **Demo host (`apps/demo/main.cpp`).** `DemoHost::user_config_directory()` is
   the parent directory of the active user settings document; `DemoHost::
   target_catalog()` adds the user overlay and the project overlay from the
   open project's root. Project validation before adoption (open, legacy
   migration, Save As, CLI `--project`) uses a temporary project-root scope so
   the overlay of the project being opened applies. The host caches the merged
   catalog per target together with a content signature of the toolchain
   candidate files and both overlay documents (path + size + FNV-1a digest);
   any edit/add/remove reloads it and bumps `catalog_generation()`. Project
   root, settings location and toolchain-prefix changes clear the cache and
   bump the generation.
2. **ProjectBuilder (`src/host/project_builder.cpp`).**
   `ToolchainPaths::user_config_directory` supplies the user layer and the
   project root supplies the project layer in `resolve_catalog` and
   `load_project`; every unit asset resolves through `catalog.asset_path(unit)`.
   Diagnostic details use the layer file stamped on each diagnostic. The
   conservative object cache already keys on compile argv/source/runtime
   content, so changed overlay inputs invalidate the affected objects.
3. **BuildChain (`src/host/build_chain.cpp`).** Single-source builds use the
   same `catalog_build::catalog_layer_paths` helper: the toolchain catalog,
   `ToolchainPaths::user_config_directory`, and
   `BuildOptions::project_overlay_root` (the demo passes the source/workspace
   root, where a project overlay may live). Assets resolve through
   `catalog.asset_path(unit)`.
4. **Surface (`src/ui/surface.cpp`).** The per-target catalog cache is cleared
   when `IHostServices::catalog_generation()` changes, then the next lookup
   probes the host again; a probe that itself reloads a changed document is
   retried so the cached entry matches the new catalog. Home example clicks
   load `catalog.asset_path(example)`, honouring the example's layer root.
5. **Diagnostics and documentation.** Overlay and base diagnostics carry their
   layer `file`; callers format them with `format_catalog_diagnostic(d)` (or
   with an explicit path for the toolchain layer). A project selecting overlay
   ids is portable only where the same overlays (or a base catalog carrying
   the ids) exist; the existing validation reports unknown selections when an
   overlay is absent. The "no user or project catalog overlays" statements in
   `docs/project-workflow-implementation.md` §4.1, `debugger/docs/projects.md`
   and `krc/targets/README.md` are updated.

Out of scope for version 1: removing/hiding base entries, changing group
`section`/`selection` or toolchain identity fields, overlay-defined commands,
and overlay asset paths outside the layer's allowed root.
