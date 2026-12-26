#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The installed per-target option catalog (docs/project-workflow-implementation.md
// §4). A toolchain ships `share/krc/targets/<id>/catalog.json` beside the target
// assets it names (runtime sources/packages, the minimal kr232 kernel, examples).
// The catalog describes selectable project options and memory regions only; the
// compiler's target profile remains the authority for code generation and ABI.
//
// The loader is strict by design. Unknown fields, malformed values, duplicate
// ids, dangling requires/conflicts/fallback references, missing asset files,
// invalid or overlapping memory regions are errors that name the JSON field and
// the catalog path. There are no user or project catalog overlays: a project
// stores ids and stays portable across machines with the same toolchain target.
//
// Asset paths are catalog-relative and portable ("/" separators). The loader
// resolves them against the catalog's directory, validates that the resolved
// path stays inside that directory and that the file exists, and normalizes the
// stored `path` to the portable relative form. Example entries whose file is
// absent are omitted with a warning (they are advisory; a missing example must
// not disable the catalog), and are never returned as clickable entries.
namespace krdbg {

enum class TargetCatalogSelection { One, Many };

enum class TargetCatalogUnitKind { Source, Object };

// The address-space kinds a catalog memory region may declare. Regions that
// overlap must not share a kind; a stack span, for example, lives inside a
// target's RAM and is reported by the debugger at runtime, not as its own
// catalog region.
enum class TargetMemoryRegionKind {
    Kernel,
    User,
    Ram,
    Device,
    Framebuffer,
    Reserved,
    Unmapped,
};

struct TargetCatalogUnit {
    // Catalog-relative portable path ("runtime/libc.c"). This is the spelling
    // the catalog wrote, with '.' segments removed.
    std::string path;
    // Absolute portable directory the layer's asset paths resolve under: the
    // toolchain catalog's directory, or an overlay layer's allowed asset root.
    // Empty on a hand-built model; asset_path(unit) then falls back to the
    // catalog directory.
    std::string asset_root = {};
    TargetCatalogUnitKind kind = TargetCatalogUnitKind::Source;
    // Per-unit overrides; an empty entry/base inherits the item/project value.
    bool far_calls = false;
    std::string entry;
    std::string base;
    // Extra compiler flags for a source unit (argv elements, never a shell
    // string). Object units ignore these.
    std::vector<std::string> compile_flags;

    bool operator==(const TargetCatalogUnit&) const = default;
};

struct TargetCatalogItem {
    std::string id;
    std::string label;
    std::string description;
    // The default within its group. For a one-of group at most one item is
    // marked default; for a many group every item marked default is selected
    // when the project omits the group.
    bool is_default = false;
    // Another item in the same one-of group to retry with when the default
    // build fails to link. Only the existing kr232 standard->full runtime retry
    // uses this metadata.
    std::string fallback;
    std::vector<TargetCatalogUnit> units;
    // Optional user-mode replacement units, used when the project selects the
    // separate user-runtime option (kr232). Empty means the normal units apply.
    std::vector<TargetCatalogUnit> user_units;
    // Item-level linker settings. A unit's own far_calls/entry/base, when set,
    // overrides these for that unit.
    bool far_calls = false;
    std::string entry;
    std::string base;
    // Cross-group constraints, by item id (item ids are unique across the
    // whole catalog, so a reference is unambiguous).
    std::vector<std::string> requires_items;
    std::vector<std::string> conflicts;

    bool operator==(const TargetCatalogItem&) const = default;
};

struct TargetCatalogGroup {
    std::string id;
    std::string label;
    // "libraries" renders in Runtime & Libraries, "boot" renders in Boot. No
    // other section is accepted.
    std::string section;
    TargetCatalogSelection selection = TargetCatalogSelection::One;
    // Required applies to one-of groups; for a many group it means at least
    // one item must be selected.
    bool required = false;
    // Permits an explicit empty selection ("none") for a one-of group.
    bool allow_none = false;
    std::vector<TargetCatalogItem> items;

    [[nodiscard]] const TargetCatalogItem* find_item(std::string_view item_id) const;
    // The single default of a one-of group, or null when none is marked.
    [[nodiscard]] const TargetCatalogItem* default_item() const;
    // Every item marked default: at most one for one-of, zero or more for many.
    [[nodiscard]] std::vector<const TargetCatalogItem*> default_items() const;

    bool operator==(const TargetCatalogGroup&) const = default;
};

struct TargetMemoryRegion {
    std::string id;
    std::string label;
    std::uint64_t start = 0;
    std::uint64_t size = 0;
    TargetMemoryRegionKind kind = TargetMemoryRegionKind::Ram;

    [[nodiscard]] std::uint64_t end() const { return start + size; }

    bool operator==(const TargetMemoryRegion&) const = default;
};

struct TargetCatalogExample {
    std::string label;
    // Catalog-relative portable path; the loader validates the file exists.
    std::string path;
    std::string description;
    // Absolute portable directory this example's `path` resolves under.
    std::string asset_root = {};

    bool operator==(const TargetCatalogExample&) const = default;
};

struct TargetCatalog {
    std::string target;
    std::string display_name;
    // ".kr32proj", ".kr216proj" or ".kr232proj"; must agree with `target`.
    std::string project_extension;
    std::vector<std::string> optimization_levels;
    std::string default_optimization;
    bool supports_listings = false;
    std::vector<std::string> source_extensions;
    std::vector<TargetMemoryRegion> memory_regions;
    std::vector<TargetCatalogGroup> groups;
    std::vector<TargetCatalogExample> examples;
    // Absolute portable paths filled by the loader for resolved catalogs.
    std::string directory;
    std::string file;

    [[nodiscard]] const TargetCatalogGroup* find_group(
        std::string_view group_id) const;
    // Finds an item by id anywhere in the catalog (item ids are unique).
    [[nodiscard]] const TargetCatalogItem* find_item(
        std::string_view item_id) const;
    [[nodiscard]] const TargetCatalogItem* find_item(
        std::string_view group_id, std::string_view item_id) const;
    [[nodiscard]] bool supports_optimization(std::string_view level) const;
    // True when a source file's extension is one the catalog offers for user
    // sources.
    [[nodiscard]] bool supports_source_extension(std::string_view path) const;
    [[nodiscard]] bool has_group(std::string_view group_id) const;
    [[nodiscard]] bool has_boot_groups() const;
    // Absolute portable path of a catalog-relative asset resolved against the
    // base catalog directory (the toolchain layer).
    [[nodiscard]] std::string asset_path(std::string_view relative) const;
    // The absolute portable path of a layer's asset. Use these overloads for
    // units and examples: a merged catalog can contain assets from several
    // layers, and each unit/example carries the asset root of the layer that
    // supplied it. A hand-built model with no asset_root falls back to the
    // catalog directory.
    [[nodiscard]] std::string asset_path(const TargetCatalogUnit& unit) const;
    [[nodiscard]] std::string asset_path(const TargetCatalogExample& example) const;

    bool operator==(const TargetCatalog&) const = default;
};

// Stable catalog diagnostic codes; the snake_case names are contract for tests
// and for the host's error line.
enum class TargetCatalogCode {
    JsonInvalid,
    RootNotObject,
    MissingField,
    WrongType,
    UnknownField,
    UnsupportedFormat,
    UnsupportedVersion,
    InvalidTarget,
    InvalidValue,
    InvalidPath,
    AbsolutePath,
    PathEscapesCatalog,
    DuplicateGroup,
    DuplicateItem,
    DuplicateUnit,
    DuplicateRegion,
    DuplicateExample,
    UnknownReference,
    Conflict,
    Cycle,
    MissingAsset,
    InvalidRange,
    Overlap,
    UnreadableFile,
    TargetMismatch,
    UnsupportedOptimization,
    ExampleMissing,
};

enum class TargetCatalogSeverity { Error, Warning };

struct TargetCatalogDiagnostic {
    TargetCatalogSeverity severity = TargetCatalogSeverity::Error;
    TargetCatalogCode code = TargetCatalogCode::InvalidValue;
    std::string field;
    std::string message;
    // Absolute portable path of the layer document that produced this
    // diagnostic (the catalog or overlay file), empty when not attributed.
    // format_catalog_diagnostic() uses it when the caller passes no path.
    std::string file = {};

    bool operator==(const TargetCatalogDiagnostic&) const = default;
};

std::string_view target_catalog_code_name(TargetCatalogCode code);

// "catalog.json: field: message", or "field: message" without a path.
// `catalog_path` wins when non-empty; otherwise the diagnostic's own `file` is
// used. Layered loads stamp each diagnostic with its layer's file.
std::string format_catalog_diagnostic(const TargetCatalogDiagnostic& diagnostic,
                                      std::string_view catalog_path = {});

struct TargetCatalogDiagnostics {
    std::vector<TargetCatalogDiagnostic> items;

    void add_error(TargetCatalogCode code, std::string field, std::string message);
    void add_warning(TargetCatalogCode code, std::string field, std::string message);
    [[nodiscard]] bool has_errors() const;
    [[nodiscard]] bool contains(TargetCatalogCode code) const;
    [[nodiscard]] std::size_t error_count() const;
    [[nodiscard]] std::size_t warning_count() const;
    [[nodiscard]] bool empty() const { return items.empty(); }
};

// The target address width used to validate memory ranges: 16 bits for kr216,
// 32 bits for kr32 and kr232, 0 for an unknown target id.
    unsigned target_address_bits(std::string_view target_id);

// Parses and fully validates one catalog document. `catalog_path` is the path
// of the catalog file the document came from (or would live at); assets are
// resolved relative to its parent directory, and the path is used in
// diagnostics. On failure `catalog` is left untouched and the diagnostics name
// the field and asset. On success `catalog.directory` and `catalog.file` hold
// absolute portable paths.
bool target_catalog_from_json(std::string_view json,
                              std::string_view catalog_path,
                              TargetCatalog& catalog,
                              TargetCatalogDiagnostics& diagnostics);

struct TargetCatalogLoadResult {
    bool ok = false;
    TargetCatalog catalog;
    TargetCatalogDiagnostics diagnostics;
    // Absolute portable path of the catalog.json that was read (or attempted).
    std::string file;
};

// Reads and validates a catalog from a catalog.json path or a target directory.
// A missing/unreadable catalog reports UnreadableFile; the caller turns that
// into "new v2 projects for this target are unavailable".
TargetCatalogLoadResult load_target_catalog(std::string_view path_or_directory);

// ---------------------------------------------------------------------------
// User and project catalog overlays (ADR 0087)
// ---------------------------------------------------------------------------
//
// An overlay is a separate document layered over the installed toolchain
// catalog:
//
//   {
//     "format": "krdbg-target-catalog-overlay", "version": 1,
//     "target": "kr232",
//     "groups": [ ... ], "memory": { "regions": [ ... ] }, "examples": [ ... ]
//   }
//
// Overlays are additive and patch by id: a group/item/region/example that
// names an existing id overrides that entry in place (fields present replace
// the base field, omitted fields keep the base value; the `units`, `requires`
// and `conflicts` arrays replace the whole list when present), and an entry
// with a new id is appended in document order. Removing base entries is not
// supported by version 1. The overlay's `target` must equal the base target.
// Top-level identity/toolchain fields (display_name, project_extension,
// optimization levels, listings support, source extensions) belong to the
// toolchain catalog and are not overlay fields.
//
// The merged catalog is revalidated strictly: duplicate ids, one-of default
// conflicts, required/allow_none conflicts, dangling or cyclic references,
// invalid or overlapping memory regions and missing unit assets are errors.
// Validation runs once after all layers are merged, so a higher-precedence
// overlay may satisfy a reference introduced by a lower-precedence overlay.
//
// Every layer has one allowed asset root. The toolchain layer's root is its
// catalog directory. An overlay layer's root is its
// TargetCatalogOverlayLayer::asset_root, or the overlay file's directory when
// that is empty. The resolver passes the project root for a project overlay
// (target_catalog_project_overlay_path); a user overlay uses the directory of
// the user settings document it sits beside (target_catalog_user_overlay_path).
// Asset paths stay relative and must not be absolute or escape the layer's
// asset root; each loaded unit/example records its layer's root in asset_root
// so asset_path(unit)/asset_path(example) resolves it.
enum class TargetCatalogLayerKind { Toolchain, User, Project };

struct TargetCatalogOverlayLayer {
    // Path to the overlay document (or a directory containing overlay.json).
    // Empty means the layer is absent.
    std::string file;
    // The only directory this layer's asset paths may resolve under. Empty
    // means the directory containing `file`.
    std::string asset_root;
};

struct TargetCatalogLayerPaths {
    // The installed/base catalog: catalog.json or its directory. Required.
    std::string toolchain;
    // Optional overlay layers; precedence project > user > toolchain.
    TargetCatalogOverlayLayer user;
    TargetCatalogOverlayLayer project;
};

struct TargetCatalogLayerInfo {
    TargetCatalogLayerKind kind = TargetCatalogLayerKind::Toolchain;
    std::string file;
    // Absolute portable allowed asset root for the layer.
    std::string asset_root;

    bool operator==(const TargetCatalogLayerInfo&) const = default;
};

struct TargetCatalogLayeredLoadResult {
    bool ok = false;
    TargetCatalog catalog;
    TargetCatalogDiagnostics diagnostics;
    // Layers actually read, lowest precedence first. Empty entries in
    // TargetCatalogLayerPaths (or overlay files that do not exist) are omitted.
    // On failure `catalog` and `layers` are empty; `diagnostics` identify the
    // failing layer file and field.
    std::vector<TargetCatalogLayerInfo> layers;
};

// `<project_root>/.krdbg/targets/<target>/overlay.json`; empty when the root or
// target id is empty/unknown.
std::string target_catalog_project_overlay_path(std::string_view project_root,
                                                std::string_view target_id);
// `<user_config_directory>/targets/<target>/overlay.json`; empty when the
// directory or target id is empty/unknown. `user_config_directory` is the
// directory holding the active user settings document.
std::string target_catalog_user_overlay_path(
    std::string_view user_config_directory, std::string_view target_id);
// Ready-made descriptors for those two conventional locations. The user
// layer's asset root is the directory containing overlay.json; the project
// layer's asset root is `project_root`, so its unit/example paths are
// project-root-relative and cannot escape the project.
TargetCatalogOverlayLayer target_catalog_user_overlay_layer(
    std::string_view user_config_directory, std::string_view target_id);
TargetCatalogOverlayLayer target_catalog_project_overlay_layer(
    std::string_view project_root, std::string_view target_id);

// Applies one overlay document to `base`. `overlay_file` is the overlay
// document's path (used for diagnostics and as the default asset root);
// `asset_root` is this layer's allowed root (empty = the overlay file's
// directory). The merged catalog is validated before it is written: on failure
// `catalog` is left untouched and diagnostics name the overlay file and field.
// This is the single-layer operation; load_target_catalog_layers() validates
// only after all layers are merged.
bool apply_target_catalog_overlay(const TargetCatalog& base,
                                  std::string_view overlay_json,
                                  std::string_view overlay_file,
                                  std::string_view asset_root,
                                  TargetCatalog& catalog,
                                  TargetCatalogDiagnostics& diagnostics);

// Loads the toolchain catalog and optionally layers the user and project
// overlays over it: toolchain < user < project. An empty overlay `file`, or an
// overlay path that does not exist, is skipped. An overlay that exists but is
// an invalid document fails the load; diagnostics are stamped with the layer
// file that produced them.
TargetCatalogLayeredLoadResult load_target_catalog_layers(
    const TargetCatalogLayerPaths& layers);

// `<prefix>/share/krc/targets/<target>/catalog.json` (the installed layout).
std::string target_catalog_path_from_prefix(std::string_view prefix,
                                            std::string_view target_id);
// `<sysroot>/../targets/<target>/catalog.json`; the builder has a sysroot path
// (`<prefix>/share/krc/sysroot`) rather than the prefix itself.
std::string target_catalog_path_from_sysroot(std::string_view sysroot,
                                             std::string_view target_id);
// The target catalog directory for a prefix.
std::string target_catalog_directory_from_prefix(std::string_view prefix,
                                                 std::string_view target_id);

} // namespace krdbg
