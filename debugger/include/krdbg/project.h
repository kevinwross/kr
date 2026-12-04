#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The neutral project model and the versioned `project.krproj` document
// (docs/project-manager-plan.md). A project is a directory: the document lives at
// its root and every path it records is relative to that root. This header owns
// the schema, the JSON reader/writer, root discovery, path resolution and
// validation. It never runs a compiler or touches the UI: the multi-unit build
// lives in `host::BuildChain` (Phase 1B) and the dialog in `ui`.
//
// The on-disk schema is:
//
//   {
//     "format": "krproj",
//     "version": 1,
//     "name": "startrekng",
//     "description": "optional user text",
//     "build_root": ".krdbg/build",
//     "sources": ["main.cpp"],
//     "targets": {
//       "kr232": {
//         "sources": {"add": ["input_kr232.cpp"], "exclude": ["input_kr32.cpp"]},
//         "output": ".krdbg/build/kr232/debug/stng.kr232",
//         "optimization": "-O2",
//         "entry": "_start",
//         "base": "0x200",
//         "far_calls": true,
//         "include_paths": ["include"],
//         "defines": ["KR232=1"],
//         "libraries": "auto",
//         "runtime": "auto"
//       }
//     },
//     "external": [{"path": "../shared", "reason": "shared math library"}],
//     "build": {"kind": "external",
//               "command": ["cmake", "-DKRC=<krc>", "-P", "build.cmake"],
//               "image": "build/stng.kr232"}
//   }
//
// A target profile may also write `"sources": ["extra.cpp"]` as shorthand for
// `{"add": ["extra.cpp"]}`. `libraries`/`runtime` are either the string "auto"
// (the standard runtime, the default) or an array of project-relative object
// paths (manual mode). Unknown fields are rejected: the schema is versioned, so a
// newer document declares a newer `version` instead of adding silent fields.
namespace krdbg::project {

// The canonical name of the document at a project root, and the extension that
// identifies a project document. A root holds exactly one project file:
// `project.krproj` when it exists, otherwise the single `<name>.krproj`.
inline constexpr std::string_view kProjectFileName = "project.krproj";
inline constexpr std::string_view kProjectExtension = ".krproj";
inline constexpr std::string_view kProjectFormat = "krproj";
inline constexpr std::uint32_t kProjectFormatVersion = 1;
inline constexpr std::string_view kDefaultBuildRoot = ".krdbg/build";

// The VM targets a project can enable, in canonical order. This is deliberately
// the host's runnable-target list (tool_settings.h) rather than an include of it:
// this header is the neutral model. The project tests assert the two lists agree,
// so a target cannot be addable here without a host load path.
const std::vector<std::string>& target_ids();
bool is_target_id(std::string_view id);
// "kr32, kr216 or kr232", for one-line diagnostics.
std::string target_ids_text();

// The optimization levels a profile may name. Project settings override the
// user's compiler optimization, so the set matches the dialog's choices: the
// compiler also accepts -Os, but the project schema is fixed at -O0/-O1/-O2 for
// the first version (a later version can add it deliberately).
const std::vector<std::string>& optimization_levels();
bool is_optimization_level(std::string_view level);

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

// One enabled VM target. An empty `output` means the default artifact path under
// the build root; an empty `entry`/`base` means the toolchain's default for that
// target (krld supplies the per-machine default). Paths keep the spelling the
// document used, so the editor round-trips it; normalization happens only for
// validation and resolution.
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

// An explicitly allowed path outside the project root. The document must list
// every source/include/library/runtime path that escapes the root here, with the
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

// A loaded project document. `version` is the schema version written back; the
// only known value is 1.
struct Project {
    std::uint32_t version = kProjectFormatVersion;
    std::string name;
    std::string description;
    std::string build_root = std::string(kDefaultBuildRoot);
    std::vector<std::string> sources;
    std::map<std::string, TargetProfile> targets;
    std::vector<ExternalEntry> external;
    std::optional<ExternalBuild> build;

    bool operator==(const Project&) const = default;
};

// Diagnostics are stable: the code, field path and message are contract, not
// decoration, so a test, the editor and the build view agree about a failure.
// `field` is a dotted JSON path (`targets.kr32.output`, `external[0].reason`), or
// empty for the document as a whole.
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
    // Targets.
    NoTargets,
    InvalidTarget,
    DuplicateTarget,
    // Values.
    InvalidOptimization,
    InvalidValue,
    InvalidDefine,
    InvalidBuildKind,
    InvalidBuildCommand,
    UnknownPlaceholder,
    // Paths.
    InvalidPath,
    AbsolutePath,
    PathEscapesRoot,
    DuplicatePath,
    Conflict,
    UnsupportedSourceExtension,
    // External declarations.
    ExternalReasonMissing,
    ExternalInsideRoot,
    ExternalPathUsed,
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
    [[nodiscard]] bool empty() const { return items.empty(); }
};

// The target profile a document gets when it names a target but omits fields:
// -O2, automatic libraries/runtime, no include/define/source overrides, and
// toolchain defaults for output/entry/base.
TargetProfile default_target_profile(std::string_view target_id);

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
std::string resolve_relative_path(std::string_view root, std::string_view relative_path);

// True when a project-relative path stays inside the root: normalized and not
// starting with "..". An absolute path is compared against `root` lexically.
bool path_is_inside_root(std::string_view root, std::string_view relative_path);

// --- Defaults and artifact resolution -------------------------------------

// The document name without its extension, or the root directory's leaf name
// when `name` is empty, or "project" when both are empty.
std::string resolve_name(const Project& project, std::string_view root);
// `.krdbg/build` when unset.
std::string resolve_build_root(const Project& project);
// The relative image path for an enabled target: its explicit `output`, or
// `<build_root>/<target>/debug/<name>.<target>`. Empty when the target is not
// enabled.
std::string resolve_output(const Project& project, std::string_view target_id,
                           std::string_view root = {});
// `<root>/project.krproj`, portable form.
std::string resolve_project_file(std::string_view root);

// --- JSON document ---------------------------------------------------------

// Canonical pretty-printed JSON: fixed field order, two-space indent, targets in
// canonical target order. `format`, `version`, `build_root`, `sources`,
// `targets` and `external` are always written; a profile always writes
// `optimization`, `libraries` and `runtime` (the primary controls) and omits the
// other fields until they are set.
std::string project_to_json(const Project& project);

// Parses and validates a document. Returns false when the document is not a
// valid project; `project` is only written on success. Root-independent rules
// (format, types, targets, values, absolute paths, external escapes) are checked
// here. `validate_project` adds the resolution checks that need a root (an
// absolute external entry covering an escaping source).
bool project_from_json(std::string_view json, Project& project,
                       Diagnostics& diagnostics);

// Validates a model. With an empty `root` the root-independent rules are checked;
// with a root, paths are resolved against it (absolute external coverage). The
// model validates path rules only: whether a source or library file exists is the
// build engine's check, because a project may legitimately be validated before a
// generated unit exists.
Diagnostics validate_project(const Project& project, std::string_view root = {});

// --- Discovery and file I/O ------------------------------------------------

struct ProjectLocation {
    std::string root;  // absolute, portable form
    std::string file;  // absolute, portable form

    bool operator==(const ProjectLocation&) const = default;
};

struct DiscoveryResult {
    bool ok = false;
    ProjectLocation location;
    Diagnostics diagnostics;
};

// Resolves the root and the document for a folder (or a project-file path).
// Enforces one project per root: a folder with two `.krproj` files is rejected
// even if one of them is `project.krproj`.
DiscoveryResult discover_project(std::string_view root_or_file);

struct LoadResult {
    bool ok = false;
    ProjectLocation location;
    Project project;
    Diagnostics diagnostics;
};

// Discovery plus reading, parsing and full root-aware validation.
LoadResult load_project(std::string_view root_or_file);

// Validates against the document's directory and writes it (creating the
// directory). Refuses a non-`.krproj` path and a root that already holds another
// project file. On failure nothing is written.
bool save_project_file(const std::string& path, const Project& project,
                       Diagnostics& diagnostics);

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
