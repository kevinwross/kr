#pragma once

#include <filesystem>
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
//
// The image path is the profile's `output` or the document default from
// `project::resolve_output`. Every artifact directory includes the target and the
// config, so two targets never share an object, an image or a map.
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

struct ProjectBuildOptions {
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
    // kr232 build that retries with the full runtime records the retry too.
    std::vector<std::vector<std::string>> commands;
    std::vector<ProjectArtifact> artifacts;
    std::filesystem::path image;
    std::string log;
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

private:
    ToolchainPaths paths_;
};

} // namespace krdbg::host
