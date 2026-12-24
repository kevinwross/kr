#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/target_catalog.h"

// The neutral project model and the versioned `project` document
// (docs/project-workflow-implementation.md §5). A project is a directory: the
// document lives at its root and every path it records is relative to that
// root. This header owns the schema, the JSON reader/writer, root discovery,
// path resolution and validation. It never runs a compiler or touches the UI.
//
// Version 2 is a single-target document. The file extension identifies the
// target (`.kr32proj`, `.kr216proj`, `.kr232proj`) and the document's `target`
// must agree with it; a root holds exactly one active project file. The fields
// are:
//
//   {
//     "format": "krproj", "version": 2, "target": "kr232",
//     "name": "formtest", "description": "", "build_root": ".krdbg/build",
//     "sources": ["sources/main.cpp"],
//     "optimization": "-O2", "listings": false,
//     "selections": {"runtime": "standard", "libraries": ["display", "input"],
//                    "kernel": "minimal"},
//     "output": "", "entry": "", "base": "", "far_calls": true,
//     "include_paths": [], "defines": [], "custom_objects": [],
//     "external": [], "build": null
//   }
//
// `selections` maps a catalog group id to a one-of string (or null for an
// explicit "none") or a many array of item ids. Unknown fields are rejected;
// the schema is versioned, so a newer document declares a newer `version`.
//
// Version 1 documents (`"version": 1`, a `targets` map and per-target source
// add/exclude lists) are read-only: the `v1` namespace parses them for the
// migration prompt and `convert_legacy_project` produces a v2 model for one
// chosen target. v1 files are never overwritten or saved as v1.
//
// Version 3 is the multi-target document. It uses the `.krproj` extension and
// is distinguished from the read-only version-1 legacy document by its
// `version`. Shared fields live at the top level and `targets` holds one
// profile per enabled target:
//
//   {
//     "format": "krproj", "version": 3,
//     "name": "formtest", "description": "", "build_root": ".krdbg/build",
//     "sources": ["sources/main.cpp", "sources/formtest.cpp"],
//     "targets": {
//       "kr32":  { "optimization": "-O2", "listings": false,
//                  "selections": {...}, "output": "", "entry": "", "base": "",
//                  "far_calls": false, "include_paths": [], "defines": [],
//                  "custom_objects": [] },
//       "kr232": { ... }
//     },
//     "external": [], "build": null
//   }
//
// A profile is resolved to the single-target Project view with
// resolve_target_project() before it is built or edited; a v2 model is never
// written as a v3 document and vice versa. Version-2 documents keep their
// target extension (`.kr32proj`, `.kr216proj`, `.kr232proj`) and stay
// single-target.
namespace krdbg::project {

// The v2 document format and version.
inline constexpr std::string_view kProjectFormat = "krproj";
inline constexpr std::uint32_t kProjectFormatVersion = 2;
inline constexpr std::uint32_t kLegacyProjectFormatVersion = 1;
// The multi-target document version. It lives in a `.krproj` file, the same
// extension as the legacy version-1 document; the document's `version` is the
// discriminator.
inline constexpr std::uint32_t kMultiTargetProjectFormatVersion = 3;
inline constexpr std::string_view kDefaultBuildRoot = ".krdbg/build";

// A v1 document is `project.krproj` or `<name>.krproj`; `.krproj` is the legacy
// extension: version 1 is read-only migration input, version 3 is an active
// multi-target project. New v2 files use the target extension.
inline constexpr std::string_view kLegacyProjectExtension = ".krproj";
inline constexpr std::string_view kMultiTargetProjectExtension = ".krproj";
inline constexpr std::string_view kLegacyProjectFileName = "project.krproj";
// The canonical document of a v2 project when the project has no name yet.
inline constexpr std::string_view kDefaultProjectName = "project";

// The VM targets a project can name, in canonical order. This is deliberately
// the host's runnable-target list (tool_settings.h) rather than an include of
// it: this header is the neutral model.
const std::vector<std::string>& target_ids();
bool is_target_id(std::string_view id);
// "kr32, kr216 or kr232", for one-line diagnostics.
std::string target_ids_text();

// --- Target extension mapping ---------------------------------------------

// ".kr32proj", ".kr216proj", ".kr232proj"; empty for an unknown target id.
std::string_view project_extension_for(std::string_view target_id);
// The target id named by an extension (with or without its leading '.') or by a
// file name's extension; empty when the name is not a v2 project file.
std::string_view target_for_project_extension(std::string_view extension_or_name);
bool is_v2_project_file_name(std::string_view file_name);
// `.krproj` with a name before the extension. The name alone does not say
// whether the document is legacy v1 or multi-target v3; read the document's
// version. Kept for the legacy-extension filters and migration prompt.
bool is_legacy_project_file_name(std::string_view file_name);
// `.krproj` with a name before the extension. The extension is shared by
// legacy v1 and multi-target v3; read the document's `version` to tell them
// apart (project_document_version).
bool is_multi_target_project_file_name(std::string_view file_name);
// True for a target-extension file, a legacy `.krproj` or a multi-target
// `.krproj`.
bool is_project_file_name(std::string_view file_name);
// `<name>` + the target's extension; empty when the target id is unknown.
std::string project_file_name(std::string_view name, std::string_view target_id);
// `<name>.krproj` (the default name when empty; an existing `.krproj` suffix
// is not doubled).
std::string multi_target_project_file_name(std::string_view name);
// `<root>/<name><extension>` (portable form).
std::string resolve_project_file(std::string_view root, std::string_view name,
                                 std::string_view target_id);
// The integer `version` a project document declares, or nullopt when the text
// is not a JSON object with a non-negative integer `version`. Reads only the
// envelope: use v1/project/multi-target validation for the rest.
std::optional<std::uint32_t> project_document_version(std::string_view json);

// The optimization levels the compiler accepts. A project's `optimization` is
// validated against its target catalog; these are the values a catalog may
// offer.
const std::vector<std::string>& optimization_levels();
bool is_optimization_level(std::string_view level);

// --- Project model (v2) ----------------------------------------------------

// A project's catalog selections: group id -> selected item ids in selection
// order. A key that is absent means "omit" (the catalog default applies on
// load); a key present with an empty list is an explicit "none" and is only
// valid when the group allows it. One-of groups hold at most one id.
struct ProjectSelections {
    std::map<std::string, std::vector<std::string>> groups;
    // Group ids whose selection is an array (a many group). Filled from the
    // catalog by project_from_json/load_project/apply_catalog_defaults so the
    // JSON writer emits one-of strings and many arrays without needing the
    // catalog again. Not part of the project data and not compared for equality.
    std::set<std::string> many_groups;

    [[nodiscard]] bool has_group(std::string_view group_id) const;
    [[nodiscard]] std::vector<std::string> for_group(std::string_view group_id) const;
    // The selected id of a one-of group (empty when none or not selected).
    [[nodiscard]] std::string single(std::string_view group_id) const;
    void set(std::string_view group_id, std::vector<std::string> item_ids);
    void set_single(std::string_view group_id, std::string_view item_id);
    void clear_group(std::string_view group_id);

    bool operator==(const ProjectSelections& other) const {
        return groups == other.groups;
    }
};

// An explicitly allowed path outside the project root. The document must list
// every source/include/custom-object path that escapes the root here, with the
// reason shown to the user. `path` may be absolute or project-relative (a
// relative entry escapes with `..`).
struct ExternalEntry {
    std::string path;
    std::string reason;

    bool operator==(const ExternalEntry&) const = default;
};

// The external-build escape hatch (an existing CMake/make recipe). `command` is
// an argv array, never a shell string. The placeholders `<krc>`, `<krld>` and
// `<sysroot>` expand from the resolved toolchain; `image` is the project-relative
// artifact the command produces and the debugger loads.
struct ExternalBuild {
    std::string kind = "external";
    std::vector<std::string> command;
    std::string image;

    bool operator==(const ExternalBuild&) const = default;
};

// A loaded v2 project document. `version` is the schema version written back.
// All sources are the project's ordered list; there is no per-target add/exclude
// list. `optimization` and `selections` are validated against the target catalog
// when a catalog is supplied. `selections`/`custom_objects` hold catalog item
// ids and project-relative (or external-covered) object paths, respectively.
struct Project {
    std::uint32_t version = kProjectFormatVersion;
    std::string target;
    std::string name;
    std::string description;
    std::string build_root = std::string(kDefaultBuildRoot);
    std::vector<std::string> sources;
    std::string optimization = "-O2";
    bool listings = false;
    ProjectSelections selections;
    std::vector<std::string> custom_objects;
    std::string output;
    std::string entry;
    std::string base;
    bool far_calls = false;
    std::vector<std::string> include_paths;
    std::vector<std::string> defines;
    std::vector<ExternalEntry> external;
    std::optional<ExternalBuild> build;

    bool operator==(const Project&) const = default;
};

// --- Multi-target project model (v3) --------------------------------------

// Everything that can differ between the targets of one version-3 project.
// Paths are project-relative (or covered by a shared `external` entry),
// selections are catalog item ids, and the defaults match the single-target
// model so a profile with no fields is a valid default profile.
struct TargetProfile {
    std::string optimization = "-O2";
    bool listings = false;
    ProjectSelections selections;
    std::string output;
    std::string entry;
    std::string base;
    bool far_calls = false;
    std::vector<std::string> include_paths;
    std::vector<std::string> defines;
    std::vector<std::string> custom_objects;

    bool operator==(const TargetProfile&) const = default;
};

// A loaded version-3 multi-target document. `sources`, `external`, `build`,
// `name`, `description` and `build_root` are shared by every target; `targets`
// maps each enabled target id to its profile. Use resolve_target_project() to
// get the single-target Project view the builder and editor consume.
struct MultiTargetProject {
    std::uint32_t version = kMultiTargetProjectFormatVersion;
    std::string name;
    std::string description;
    std::string build_root = std::string(kDefaultBuildRoot);
    std::vector<std::string> sources;
    std::map<std::string, TargetProfile> targets;
    std::vector<ExternalEntry> external;
    std::optional<ExternalBuild> build;

    bool operator==(const MultiTargetProject&) const = default;
};

// The target catalogs available to a multi-target document, keyed by target
// id. A target with no entry is validated structurally only, exactly as a v2
// project loaded without a catalog.
using TargetCatalogMap = std::map<std::string, const TargetCatalog*>;

// Diagnostics are stable: the code, field path and message are contract, not
// decoration, so a test, the editor and the build view agree about a failure.
// `field` is a dotted JSON path (`sources[3]`, `selections.runtime`,
// `external[0].reason`), or empty for the document as a whole.
enum class DiagnosticSeverity { Error, Warning };

enum class DiagnosticCode {
    // Document shape.
    JsonInvalid,
    RootNotObject,
    MissingField,
    WrongType,
    UnknownField,
    UnsupportedFormat,
    UnsupportedVersion,
    // Root/file discovery.
    RootNotFound,
    NotAProjectFile,
    ProjectFileNotFound,
    MultipleProjectFiles,
    UnreadableFile,
    UnwritableFile,
    FileExists,
    // Targets.
    NoTargets,
    InvalidTarget,
    DuplicateTarget,
    // A document's `target` disagrees with its extension or its catalog.
    TargetMismatch,
    // Values.
    InvalidOptimization,
    InvalidValue,
    InvalidDefine,
    InvalidBuildKind,
    InvalidBuildCommand,
    UnknownPlaceholder,
    // Catalog selections.
    UnknownSelection,
    MissingSelection,
    SelectionNotAllowed,
    DuplicateSelection,
    InvalidSelection,
    Conflict,
    ListingsUnsupported,
    // Paths.
    InvalidPath,
    AbsolutePath,
    PathEscapesRoot,
    DuplicatePath,
    UnsupportedSourceExtension,
    // External declarations.
    ExternalReasonMissing,
    ExternalInsideRoot,
    ExternalPathUsed,
    // Legacy v1 conversion warnings/errors.
    LegacyTargetsDropped,
    LegacyManualObjects,
    LegacyProjectReadOnly,
    // Save As / target change.
    RetargetReset,
};

struct Diagnostic {
    DiagnosticSeverity severity = DiagnosticSeverity::Error;
    DiagnosticCode code = DiagnosticCode::InvalidValue;
    std::string field;
    std::string message;

    bool operator==(const Diagnostic&) const = default;
};

// Stable snake_case spelling of a code, for tests and machine-readable output.
std::string_view diagnostic_code_name(DiagnosticCode code);

// "field: message", or the message when the diagnostic is document-wide.
std::string format_diagnostic(const Diagnostic& diagnostic);

struct Diagnostics {
    std::vector<Diagnostic> items;

    void add_error(DiagnosticCode code, std::string field, std::string message);
    void add_warning(DiagnosticCode code, std::string field, std::string message);
    [[nodiscard]] bool has_errors() const;
    [[nodiscard]] bool contains(DiagnosticCode code) const;
    [[nodiscard]] std::size_t error_count() const;
    [[nodiscard]] std::size_t warning_count() const;
    [[nodiscard]] bool empty() const { return items.empty(); }
};

// --- Legacy v1 model (read-only) -------------------------------------------

namespace v1 {

inline constexpr std::uint32_t kVersion = 1;

// "auto" (the default: the standard runtime for the target) or "manual" (the
// explicit list beside it).
enum class AutoMode { Auto, Manual };

// Target-only additions and exclusions applied on top of the shared `sources`
// list. Both lists are project-relative.
struct TargetSources {
    std::vector<std::string> add;
    std::vector<std::string> exclude;

    bool operator==(const TargetSources&) const = default;
};

// One enabled VM target of a v1 document.
struct TargetProfile {
    TargetSources sources;
    std::string output;
    std::string optimization = "-O2";
    std::string entry;
    std::string base;
    bool far_calls = false;
    std::vector<std::string> include_paths;
    std::vector<std::string> defines;
    AutoMode libraries = AutoMode::Auto;
    std::vector<std::string> library_objects;
    AutoMode runtime = AutoMode::Auto;
    std::vector<std::string> runtime_units;

    bool operator==(const TargetProfile&) const = default;
};

struct Project {
    std::uint32_t version = kVersion;
    std::string name;
    std::string description;
    std::string build_root = std::string(kDefaultBuildRoot);
    std::vector<std::string> sources;
    std::map<std::string, TargetProfile> targets;
    std::vector<ExternalEntry> external;
    std::optional<ExternalBuild> build;

    bool operator==(const Project&) const = default;
};

// Parses and validates a v1 document read-only. Returns false on any error.
bool project_from_json(std::string_view json, Project& project,
                       Diagnostics& diagnostics);

// Root-aware validation of a v1 model (path/external rules only).
Diagnostics validate_project(const Project& project, std::string_view root = {});

} // namespace v1

// The target ids a legacy document enables, in canonical order. The migration
// prompt preselects the only entry when there is exactly one.
std::vector<std::string> legacy_target_choices(const v1::Project& legacy);

struct LegacyConversionResult {
    bool ok = false;
    Project project;
    Diagnostics diagnostics;
};

// Converts a v1 document to a v2 project for one chosen target:
// - shared sources plus the chosen profile's additions minus its exclusions
//   become the ordered `sources` list;
// - the profile's optimization, output, entry, base, far_calls, include paths
//   and defines map to project fields; `listings` is set to true to preserve
//   the old behaviour;
// - automatic runtime/libraries map to the target catalog's defaults;
// - manual runtime/library object lists are preserved in `custom_objects` (in
//   runtime-then-library order) with a warning naming them;
// - other targets are dropped with a warning summary;
// - `external` and `build` are copied unchanged.
// The result is validated against `catalog` (the catalog must be for the chosen
// target). On failure `result.project` is not written.
LegacyConversionResult convert_legacy_project(const v1::Project& legacy,
                                              const TargetCatalog& catalog,
                                              std::string_view target);

// --- Path rules ------------------------------------------------------------
//
// Project-relative paths use either separator in the document and are portable:
// normalization returns the "/" form with "." segments removed. These helpers
// never touch the filesystem and never throw.

// True for a POSIX-rooted, Windows drive-rooted or UNC path. Detection is
// platform-independent so a Windows-written document is rejected on Linux too
// (and vice versa) rather than silently resolving against an unintended root.
bool is_absolute_path(std::string_view path);

// The portable "/" form of a project-relative path. "." becomes empty, "a/../b"
// becomes "b", ".." segments that leave the start are kept. Absolute input is
// returned normalized without a leading drive/root (callers validate first).
std::string normalize_relative_path(std::string_view path);

// Root-joined portable path; an absolute `relative_path` is returned normalized.
std::string resolve_relative_path(std::string_view root,
                                  std::string_view relative_path);

// True when a project-relative path stays inside the root: normalized and not
// starting with "..". An absolute path is compared against `root` lexically.
bool path_is_inside_root(std::string_view root, std::string_view relative_path);

// --- Defaults and artifact resolution -------------------------------------

// The project name without its extension, or the root directory's leaf name
// when `name` is empty, or "project" when both are empty.
std::string resolve_name(const Project& project, std::string_view root);
// `.krdbg/build` when unset.
std::string resolve_build_root(const Project& project);
// The relative image path for the project's target: its explicit `output`, or
// `<build_root>/<target>/debug/<name>.<target>`.
std::string resolve_output(const Project& project, std::string_view root = {});
// The canonical v2 file for a project: `<root>/<resolve_name><extension>`.
std::string resolve_project_file(const Project& project,
                                 std::string_view root);
// The same shared-field resolution for a multi-target document: `name`, else
// the root leaf, else "project"; `.krdbg/build` when unset; its canonical file
// is `<root>/<resolve_name>.krproj`.
std::string resolve_name(const MultiTargetProject& project,
                         std::string_view root);
std::string resolve_build_root(const MultiTargetProject& project);
std::string resolve_project_file(const MultiTargetProject& project,
                                 std::string_view root);

// --- Catalog application, validation and retargeting ----------------------

// Fills in selections for catalog groups omitted from the model (one-of: the
// group's default item; many: every item marked default) and clears nothing.
// A group with no default is left absent, so validation reports it when it is
// required. Does not validate; call validate_project afterwards.
Diagnostics apply_catalog_defaults(Project& project, const TargetCatalog& catalog);

// Structural validation without a catalog: format version, target id, paths,
// values, external declarations, external build. Catalog-dependent rules
// (optimization, selections, listings support, target/catalog agreement) are
// checked by the overload below.
Diagnostics validate_project(const Project& project, std::string_view root = {});

// Complete validation against the target catalog. `catalog.target` must match
// the project's target. Selections are checked against every catalog group:
// required groups present, one-of cardinality, many arrays, unknown ids, none
// not allowed by `allow_none`, requires/conflicts. Defaults are not applied
// here; call apply_catalog_defaults first (project_from_json and load_project
// do).
Diagnostics validate_project(const Project& project, const TargetCatalog& catalog,
                             std::string_view root = {});

// Changes the project's target to `catalog.target` for Save As / New Project and
// revalidates: selections that do not exist in the new catalog are dropped and
// reset to that group's default (with a RetargetReset warning naming every
// dropped id); optimization not offered by the new catalog resets to its
// default (warning); listings off when unsupported (warning). Groups new to the
// target get their defaults. Returns any RetargetReset warnings plus the
// validation diagnostics for the retargeted model; does not mutate when the
// catalog target is unknown or the target is unchanged.
Diagnostics retarget_project(Project& project, const TargetCatalog& catalog);

// --- Multi-target documents (v3): resolution, defaults and validation ------

// True when the project has a profile for `target_id`.
bool has_target_profile(const MultiTargetProject& project,
                        std::string_view target_id);
// The profiled target ids in canonical order (target_ids()); unknown ids
// follow in map order so a malformed model can still be inspected.
std::vector<std::string> target_profile_ids(const MultiTargetProject& project);

struct TargetResolutionResult {
    bool ok = false;
    Project project;
    Diagnostics diagnostics;
};

// The single-target view of `target`: shared fields copied, the target's
// profile applied and `version` set to kProjectFormatVersion (2), so the result
// is a valid single-target model for validate_project() and the builder. Fails
// with InvalidTarget when `target` is unknown or has no profile. The view
// carries no document identity: a multi-target project keeps its own `.krproj`
// path.
TargetResolutionResult resolve_target_project(const MultiTargetProject& project,
                                              std::string_view target);

// Selects which profile of a multi-target document a host opens or builds. An
// explicit `required` target (a target-locked VM host or a `--target` request)
// must be profiled, with no fallback; otherwise `preferred` (the active or last
// used target) is used when profiled, else the first profile in canonical
// order. Returns an empty string and fills `error` when no profile can be
// chosen.
std::string choose_target_profile(const MultiTargetProject& project,
                                  std::string_view required,
                                  std::string_view preferred,
                                  std::string* error = nullptr);

// Extracts the per-target fields of a single-target Project (the inverse of
// resolve_target_project for one target).
TargetProfile target_profile_from_project(const Project& project);
// Promotes a single-target Project to a one-profile version-3 document: shared
// fields copied and `project.target`'s profile filled. An empty target yields a
// document with no profiles (which validation rejects).
MultiTargetProject multi_target_from_project(const Project& project);

// Fills omitted selections for every profiled target whose catalog is in
// `catalogs` (one-of defaults and default-marked many items), leaving other
// targets and groups alone. A catalog for the wrong target is an error.
Diagnostics apply_catalog_defaults(MultiTargetProject& project,
                                   const TargetCatalogMap& catalogs);

// Structural validation without catalogs: version, at least one profile, known
// and non-duplicate target ids, shared sources/build root/external/build, and
// every profile's paths, optimization, entry, base, defines and custom
// objects. Profile field paths are rooted at `targets.<id>.`.
Diagnostics validate_multi_target_project(const MultiTargetProject& project,
                                           std::string_view root = {});

// Structural plus catalog validation for every profiled target that has a
// catalog in `catalogs`: optimization offered, listings support, source
// extensions, selection rules. Defaults are not applied here; call
// apply_catalog_defaults first (the JSON/load/save helpers do).
Diagnostics validate_multi_target_project(const MultiTargetProject& project,
                                           const TargetCatalogMap& catalogs,
                                           std::string_view root = {});

// --- JSON document ---------------------------------------------------------

// Canonical pretty-printed JSON with fixed field order (format, version,
// target, name, description, build_root, sources, optimization, listings,
// selections, output, entry, base, far_calls, include_paths, defines,
// custom_objects, external, build). Every field is written, with `build: null`
// when absent, so the document is explicit and round-trips byte-for-byte.
// Selections are written with runtime, libraries and kernel first (then any
// other group id in map order); one-of groups write a string (or null for an
// explicit none) and many groups an array. A selection's array-vs-string shape
// comes from the catalog shape recorded by apply_catalog_defaults; a model that
// never touched a catalog falls back to a multi-element heuristic.
std::string project_to_json(const Project& project);

// Parses and validates a v2 document. Root-independent structural rules are
// always checked. With a catalog, missing selections get the catalog defaults
// and the catalog rules (optimization, selections, listings) are validated too;
// without one the model is parsed structurally and `selections` keeps only what
// the document wrote. Returns false when the document is not a valid project;
// `project` is only written on success.
bool project_from_json(std::string_view json, Project& project,
                       Diagnostics& diagnostics);
bool project_from_json(std::string_view json, const TargetCatalog& catalog,
                       Project& project, Diagnostics& diagnostics);

// Canonical pretty-printed v3 JSON with fixed field order (format, version,
// name, description, build_root, sources, targets, external, build). Profiles
// are written in canonical target order with every field present
// (optimization, listings, selections, output, entry, base, far_calls,
// include_paths, defines, custom_objects) and `build: null` when absent, so a
// loaded document round-trips byte-for-byte. Selection shapes come from the
// catalog metadata recorded by apply_catalog_defaults (or the multi-element
// heuristic without it), as in v2.
std::string multi_target_project_to_json(const MultiTargetProject& project);

// Parses and validates a v3 document. Without catalogs the structural rules
// run and selections are kept as written. With catalogs, profiles whose target
// has a catalog get defaults applied and full catalog validation. `project` is
// only written on success.
bool multi_target_project_from_json(std::string_view json,
                                    MultiTargetProject& project,
                                    Diagnostics& diagnostics);
bool multi_target_project_from_json(std::string_view json,
                                    const TargetCatalogMap& catalogs,
                                    MultiTargetProject& project,
                                    Diagnostics& diagnostics);

// --- Discovery and file I/O ------------------------------------------------

struct ProjectLocation {
    std::string root;  // absolute, portable form
    std::string file;  // absolute, portable form

    bool operator==(const ProjectLocation&) const = default;
};

struct DiscoveryResult {
    bool ok = false;
    // True when the discovered file is a version-1 legacy `.krproj` document
    // (read-only migration input).
    bool legacy = false;
    // True when the discovered file is a version-3 multi-target `.krproj`
    // document. Both flags are false for a v2 target-extension file.
    bool multi_target = false;
    ProjectLocation location;
    Diagnostics diagnostics;
};

// Resolves the root and the document for a folder (or a project-file path).
// A root may hold exactly one active project: a v2 target-extension file or a
// version-3 `.krproj`. When no active project exists, a single legacy v1
// `.krproj` is returned for migration. Two active files, or two legacy files,
// are an error. A legacy `.krproj` sitting beside an active project is left in
// place (the active project wins). The `.krproj` extension is shared by v1 and
// v3, so a `.krproj` is classified by its document's `version`; an unreadable,
// malformed or version-2 `.krproj` stays in the legacy slot so the loader can
// report the precise problem.
DiscoveryResult discover_project(std::string_view root_or_file);

struct LoadResult {
    bool ok = false;
    // True for a readable v1 document: `project` is empty and `legacy_project`
    // holds the read-only model the migration prompt converts. A v1 load never
    // counts as a v2 project and never modifies the file.
    bool legacy = false;
    // True when the discovered file is a version-3 multi-target document.
    // `multi_project` holds the document; `project` is the resolved target view
    // when a target was supplied and empty otherwise.
    bool multi_target = false;
    ProjectLocation location;
    Project project;
    MultiTargetProject multi_project;
    v1::Project legacy_project;
    Diagnostics diagnostics;
};

// Discovery plus reading, parsing and validation. For a v2 document the
// target/extension agreement is checked here. With a catalog the document is
// fully validated against it and defaults are applied; without one only the
// structural rules run. A v1 document is parsed read-only and returned with
// `legacy = true` regardless of the catalog (the caller converts it with the
// chosen catalog).
//
// A version-3 multi-target document is returned with `multi_target = true` and
// `multi_project` populated. `target` selects the profile: `project` is then
// the resolved single-target view (validated against `catalog`, which must be
// for that target) and `ok` is true. Without a target the load fails with
// InvalidTarget but still fills `multi_project` so the caller can offer the
// profiled targets. For a v2 document a non-empty `target` must equal the
// document's target.
LoadResult load_project(std::string_view root_or_file,
                        const TargetCatalog* catalog = nullptr,
                        std::string_view target = {});

struct MultiTargetLoadResult {
    bool ok = false;
    ProjectLocation location;
    MultiTargetProject project;
    Diagnostics diagnostics;
};

// Loads and validates a version-3 `.krproj` document: version 3, the
// multi-target extension, structural rules and, for every profiled target that
// has a catalog in `catalogs`, catalog defaults plus catalog rules. A v1 legacy
// document or a v2 target-extension file is refused (the caller chooses the
// migration or single-target path instead).
MultiTargetLoadResult load_multi_target_project(
    std::string_view root_or_file, const TargetCatalogMap& catalogs = {});

// Validates against the document's directory and writes it (creating the
// directory). Refuses a path whose extension is not a v2 target extension, a
// target/extension mismatch, a root that already holds another project file
// (v2, v3 or legacy), and an invalid model. With a catalog the full catalog
// validation runs. On failure nothing is written.
bool save_project_file(const std::string& path, const Project& project,
                       Diagnostics& diagnostics);
bool save_project_file(const std::string& path, const Project& project,
                       const TargetCatalog& catalog, Diagnostics& diagnostics);

// Validates against the document's directory and writes a version-3 `.krproj`.
// Refuses any other extension, a root that already holds another project file,
// an existing version-1 legacy document at the destination (it is read-only),
// and an invalid model. With catalogs, defaults are applied to the profiled
// targets that have one and full catalog validation runs. On failure nothing is
// written.
bool save_multi_target_project_file(const std::string& path,
                                    const MultiTargetProject& project,
                                    Diagnostics& diagnostics);
bool save_multi_target_project_file(const std::string& path,
                                    const MultiTargetProject& project,
                                    const TargetCatalogMap& catalogs,
                                    Diagnostics& diagnostics);

// The `.bak` sibling a legacy conversion renames the v1 file to.
std::string legacy_backup_path(std::string_view legacy_file);

struct LegacySaveResult {
    bool ok = false;
    ProjectLocation location;  // the new v2 document
    std::string backup_path;   // the v1 document's `.bak` sibling
    Diagnostics diagnostics;
};

// The legacy migration save: validates the converted model against `catalog`,
// refuses an existing destination (or any other project file in the folder,
// and an existing `.bak`), writes the new v2 document, and only after that
// succeeds renames `legacy_file` to `<legacy_file>.bak`. A collision or write
// failure leaves the legacy file and recents untouched. If the rename fails the
// new document is removed again so no second active project is left behind.
// `new_path` must end in the extension for `converted.target`.
LegacySaveResult save_converted_legacy_project(const std::string& legacy_file,
                                               const std::string& new_path,
                                               const Project& converted,
                                               const TargetCatalog& catalog);

// --- External build command ------------------------------------------------

// The resolved tool paths an external command may name with a placeholder.
struct BuildToolchain {
    std::string krc;
    std::string krld;
    std::string sysroot;

    bool operator==(const BuildToolchain&) const = default;
};

struct CommandResult {
    bool ok = false;
    std::vector<std::string> argv;
    Diagnostics diagnostics;
};

// Expands `<krc>`, `<krld>` and `<sysroot>` inside each argv element. An unknown
// `<...>` placeholder, an empty argv or an empty element is an error; nothing is
// ever shell-quoted or concatenated.
CommandResult expand_build_command(const std::vector<std::string>& command,
                                   const BuildToolchain& toolchain);

} // namespace krdbg::project
