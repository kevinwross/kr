#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "build_chain.h"
#include "krdbg/project.h"

// The multi-unit project build engine (docs/project-manager-plan.md Phase 1B).
//
// `project` owns the folder-rooted document; this layer turns one enabled target
// into a build plan and, when asked, runs it:
//
//   <root>/<build_root>/<target>/<config>/obj/<unit>.kro        compiled units
//   <root>/<build_root>/<target>/<config>/obj/<unit>.lst        their listings
//   <root>/<build_root>/<target>/<config>/image.<target>        the image
//   <root>/<build_root>/<target>/<config>/image.<target>.map    its map
//   <root>/<build_root>/<target>/<config>/cache/objects.txt     the object cache
//
// The image path is the profile's `output` or the document default from
// `project::resolve_output`. Every artifact directory includes the target and the
// config, so two targets never share an object, an image or a map.
//
// The object cache (docs/project-manager-plan.md §6.2) is deliberately
// conservative: a compile is reused only when every input in its key matches and
// the object still has the recorded bytes. The key covers the target, the config,
// the whole resolved compile argv (optimization, compiler flags, defines and
// include path arguments), the source content digest, the identity of the
// include-path directory trees, the installed runtime/link inputs, and the
// toolchain (krc/krld binary identity plus a digest of the sysroot tree). Any
// mismatch recompiles that unit; a malformed manifest, a missing object or an
// object whose bytes no longer match is treated as corruption: the whole manifest
// is discarded and every unit is recompiled. The manifest lives inside the
// target/config build directory, so `clean()` removes it with the artifacts and a
// target/config never reuses another one's objects. The kr232 automatic
// full-runtime retry recompiles planned units with wide calls; it discards the
// manifest first so the next build cannot link stale narrow-call objects.
//
// Compilation and linking run the installed `krc`/`krld` as argv arrays; no shell
// is involved and no string is re-parsed. A project may instead name one external
// build command (`build` in the document). Its argv is expanded from `<krc>`,
// `<krld>` and `<sysroot>` and it runs with the project root as working directory,
// but only after the host confirmed it: `build()` refuses an unconfirmed external
// command even when the plan is valid.
namespace krdbg::host {

// One process a plan runs: a unit compile, the link, or the single external build
// command. `argv[0]` is the executable; every later element is exactly one
// argument.
struct ProjectCommand {
    std::string kind;  // "compile", "link" or "external"
    std::string unit;  // project-relative owner; empty for link/external
    std::vector<std::string> argv;
};

// A file the build writes. `path` is absolute and portable ("/" form).
struct ProjectArtifact {
    std::string kind;  // "object", "listing", "image" or "map"
    std::string path;
    std::string unit;  // project-relative source/runtime owner where one exists
};

// One compile unit's cache decision, for the tests and the editor's report. `key`
// is the 32-character hexadecimal cache key; two builds of unchanged inputs
// produce the same key. `object` is the absolute object path.
struct ProjectCacheUnit {
    std::string unit;    // project-relative source owner (or "runtime/...")
    std::string object;
    std::string key;
    bool reused = false;
};

// What the object cache did for one native build. External builds never cache.
struct ProjectCacheReport {
    bool enabled = false;         // the native path consulted the cache
    bool manifest_found = false;  // a manifest existed in the build directory
    bool manifest_valid = false;  // it parsed as a well-formed manifest
    bool corrupt = false;         // corruption forced a full rebuild
    // At least one unit was recompiled although the manifest was there: a key
    // mismatch (invalidated input) or corruption.
    bool invalidated = false;
    // The kr232 full-runtime retry discarded the manifest (wide-call objects
    // overwrite the planned ones; the next build must not reuse them).
    bool manifest_discarded = false;
    std::size_t units = 0;     // compile commands in the plan
    std::size_t reused = 0;    // objects reused without running krc
    std::size_t compiled = 0;  // compile commands that actually ran
    std::string manifest;      // absolute manifest path ("/" form)
    std::vector<ProjectCacheUnit> entries;  // one entry per compile, plan order
};

// The inputs a per-unit cache key is derived from. `compile_argv` is the resolved
// argv of exactly one compile command; it already carries the target, the
// optimization level, the compiler flags, the defines and the include path
// arguments. The digests are opaque 32-character hexadecimal strings so the
// focused tests can vary one field at a time without a toolchain.
struct ProjectObjectCacheKey {
    std::string target;
    std::string config;
    std::vector<std::string> compile_argv;
    std::string source_digest;   // content digest of the compiled source
    std::string include_digest;  // identity of every -I directory tree
    std::string runtime_digest;  // identity of installed runtime/link inputs
    std::string toolchain_digest;  // krc/krld identity plus the sysroot tree
};

// The conservative cache key: a stable 32-character hexadecimal digest over every
// field of `key` in a fixed order. Exposed so the focused tests can prove each
// component participates; the builder is the only production caller.
std::string project_object_cache_key(const ProjectObjectCacheKey& key);

struct ProjectBuildOptions {
    // Optional progress sink: receives the exact command about to run and the
    // captured stdout/stderr once that command finishes. Used by the project
    // editor to show live BUILD progress; a headless build leaves it empty.
    std::function<void(std::string_view)> progress;
    // The enabled target to build; required.
    std::string target;
    // Artifact config directory under the build root. Phase 1 builds one config.
    std::string config = "debug";
    // Overrides the profile's -O level when non-empty.
    std::string optimization;
    // Debug source root handed to the linker. The project root when empty.
    std::string source_root;
    bool listings = true;
    bool map = true;
    // `--gc-sections` for the link and for the KR232 fileio/full-runtime
    // retries. Unset uses the target default: on for kr216 and kr232, off for
    // kr32. An explicit false is the no-GC opt-out.
    std::optional<bool> gc_sections;
    // Reuse unchanged objects from the target/config cache. Off forces a full
    // rebuild and drops the stale manifest once the compiles succeed.
    bool cache = true;
    // The caller showed the expanded external argv and the user confirmed it. The
    // builder never runs an external command without this; a native build does
    // not need it.
    bool external_command_confirmed = false;
};

enum class ProjectBuildMode {
    // The document's external build when it has one, otherwise a native build.
    Auto,
    Native,
    External,
};

struct ProjectLoad {
    bool ok = false;
    project::Project project;
    project::ProjectLocation location;
    project::Diagnostics diagnostics;
};

// Discovery plus loading. `root_or_file` is a project folder or a `.krproj` file;
// an empty string discovers the project in `working_directory` (the current
// directory when empty). This is the model's one-project-per-root rule.
ProjectLoad load_project(std::string_view root_or_file,
                         const std::filesystem::path& working_directory = {});

// The outcome of planning one target without running anything. `commands` and
// `artifacts` are the resolved argv arrays and paths, which is what the UI shows
// and what the focused tests assert without a toolchain.
struct ProjectBuildPlan {
    bool ok = false;
    bool external = false;
    // The project names an external command the host has not confirmed yet.
    bool requires_confirmation = false;
    std::string target;
    std::string config;
    project::ProjectLocation location;
    std::filesystem::path build_directory;
    std::filesystem::path image;
    std::filesystem::path map;
    // The debug source root handed to krld.
    std::string source_root;
    // Project-relative user sources in link order (target additions included,
    // exclusions removed).
    std::vector<std::string> units;
    // Resolved plan inputs, split the way the link composes them: the runtime and
    // startup, the user units, then the libraries. The build retries kr232 with
    // the staged full runtime, and the UI can show what the link consumes.
    std::vector<std::string> runtime_inputs;
    std::vector<std::string> unit_inputs;
    std::vector<std::string> library_inputs;
    // Every source an in-plan compile command reads, for the input check.
    std::vector<std::string> compile_sources;
    std::vector<ProjectCommand> commands;
    std::vector<ProjectArtifact> artifacts;
    project::Diagnostics diagnostics;
    std::string error;
};

struct ProjectBuildResult {
    bool ok = false;
    ProjectBuildPlan plan;
    // Every process that actually ran, executable and arguments, in order. A
    // kr232 build that retries with the full runtime records the retry too. Cache
    // hits are not executed, so a warm build records only the link.
    std::vector<std::vector<std::string>> commands;
    std::vector<ProjectArtifact> artifacts;
    std::filesystem::path image;
    ProjectCacheReport cache;
    std::string log;
    std::string error;
};

// The outcome of `clean`: the target/config build directory removed and nothing
// else. `removed` is false when the directory did not exist (a clean of an
// already clean target still succeeds).
struct ProjectCleanResult {
    bool ok = false;
    std::string target;
    std::string config;
    std::filesystem::path build_directory;
    bool removed = false;
    std::string error;
};

class ProjectBuilder {
public:
    explicit ProjectBuilder(ToolchainPaths paths);

    [[nodiscard]] ProjectBuildPlan plan(
        const project::Project& project,
        const project::ProjectLocation& location,
        const ProjectBuildOptions& options,
        ProjectBuildMode mode = ProjectBuildMode::Auto) const;

    [[nodiscard]] ProjectBuildResult build(
        const project::Project& project,
        const project::ProjectLocation& location,
        const ProjectBuildOptions& options,
        ProjectBuildMode mode = ProjectBuildMode::Auto) const;

    // load_project + plan/build; an empty `root_or_file` discovers the project in
    // `working_directory`.
    [[nodiscard]] ProjectBuildPlan plan(
        std::string_view root_or_file,
        const ProjectBuildOptions& options,
        ProjectBuildMode mode = ProjectBuildMode::Auto,
        const std::filesystem::path& working_directory = {}) const;

    [[nodiscard]] ProjectBuildResult build(
        std::string_view root_or_file,
        const ProjectBuildOptions& options,
        ProjectBuildMode mode = ProjectBuildMode::Auto,
        const std::filesystem::path& working_directory = {}) const;

    // Removes one target/config build directory
    // (`<root>/<build_root>/<target>/<config>`) and nothing else: not the build
    // root's other targets or configs, and never a source or the project file.
    // Needs no toolchain. A path that would resolve outside the project root, an
    // unknown target and an unsafe config are refused rather than deleted.
    [[nodiscard]] ProjectCleanResult clean(
        const project::Project& project,
        const project::ProjectLocation& location,
        const ProjectBuildOptions& options) const;

    // load_project + clean.
    [[nodiscard]] ProjectCleanResult clean(
        std::string_view root_or_file,
        const ProjectBuildOptions& options,
        const std::filesystem::path& working_directory = {}) const;

private:
    ToolchainPaths paths_;
};

} // namespace krdbg::host
