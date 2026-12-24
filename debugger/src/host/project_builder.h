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
#include "krdbg/target_catalog.h"

// The catalog-driven project build engine (docs/project-workflow-implementation.md
// §8).
//
// `project` owns the folder-rooted v2 document; this layer turns its single
// target into a build plan and, when asked, runs it:
//
//   <root>/<build_root>/<target>/<config>/obj/<unit>.kro          compiled units
//   <root>/<build_root>/<target>/<config>/obj/<unit>.lst          their listings
//   <root>/<build_root>/<target>/<config>/runtime/<unit>.kro      runtime/library units
//   <root>/<build_root>/<target>/<config>/runtime/<unit>.lst      their listings
//   <root>/<build_root>/<target>/<config>/kernel/obj/<unit>.kro   kernel units
//   <root>/<build_root>/<target>/<config>/kernel/<item>.<target>  the boot kernel image
//   <root>/<build_root>/<target>/<config>/kernel/<item>.<target>.map its map
//   <root>/<build_root>/<target>/<config>/image.<target>          the program image
//   <root>/<build_root>/<target>/<config>/image.<target>.map      its map
//   <root>/<build_root>/<target>/<config>/cache/objects.txt       the object cache
//
// The image path is the project's `output` or the document default from
// `project::resolve_output`. Every artifact directory includes the target and the
// config, so two targets never share an object, an image or a map.
//
// The target catalog is resolved from the toolchain sysroot
// (`target_catalog_path_from_sysroot`) plus the user (from
// ToolchainPaths::user_config_directory) and project (from the project root)
// catalog overlays, precedence project > user > toolchain (ADR 0087); there
// are no per-target runtime or package branches here. Each unit/example asset
// resolves through its own layer's root (`catalog.asset_path(unit)`). The
// selected `runtime` item supplies the startup and
// runtime units, every selected `libraries`-section item supplies its units in
// selection order, and a selected `boot` item builds its own image and map under
// `kernel/`. A source unit compiles with the project's optimization/listings/
// defines/includes plus the unit's compile flags and far-call setting; an
// assembly source that carries no far-call or extra compile flag is assembled by
// krld as a direct link input (krc's `-c` refuses assembly for kr32); an object
// unit links as-is. Link order is runtime units, user sources, library units,
// then custom objects, matching the plan's input lists.
//
// The object cache is deliberately conservative: a compile is reused only when
// every input in its key matches and the object still has the recorded bytes.
// The key covers the target, the config, the whole resolved compile argv
// (optimization, compiler flags, defines and include path arguments), the source
// content digest, the identity of the include-path directory trees, the installed
// runtime/link inputs, and the toolchain (krc/krld binary identity plus a digest
// of the sysroot tree). Any mismatch recompiles that unit; a malformed manifest,
// a missing object or an object whose bytes no longer match is treated as
// corruption: the whole manifest is discarded and every unit is recompiled. The
// manifest lives inside the target/config build directory, so `clean()` removes
// it with the artifacts and a target/config never reuses another one's objects.
// A runtime item's catalog `fallback` (kr232 standard -> full) retries the program
// link with the fallback item's units and wide calls; it discards the manifest
// first so the next build cannot link stale narrow-call objects.
//
// Compilation and linking run the installed `krc`/`krld` as argv arrays; no shell
// is involved and no string is re-parsed. A project may instead name one external
// build command (`build` in the document). Its argv is expanded from `<krc>`,
// `<krld>` and `<sysroot>` and it runs with the project root as working directory,
// but only after the host confirmed it: `build()` refuses an unconfirmed external
// command even when the plan is valid.
//
// `build()` only compiles and links; it never loads, resets or touches a
// debugger session. Build & Debug is the host's `build()` call followed by its
// pair-aware load (`kr232adapter::load_kernel` when `plan.has_kernel()`), and
// Build is `build()` alone. The result carries the program image and map plus,
// when a boot item was selected, `kernel`/`kernel_map`, so the host can load the
// pair without re-reading the plan or the catalog.
namespace krdbg::host {

// One process a plan runs: a unit compile, the program link, the kernel link, or
// the single external build command. `argv[0]` is the executable; every later
// element is exactly one argument.
struct ProjectCommand {
    // "compile", "link" (program), "kernel-link" (boot kernel) or "external".
    std::string kind;
    std::string unit;  // project/catalog-relative owner; empty for links/external
    std::vector<std::string> argv;
};

// A file the build writes. `path` is absolute and portable ("/" form).
struct ProjectArtifact {
    // "object", "listing", "image", "map", "kernel" or "kernel-map".
    std::string kind;
    std::string path;
    std::string unit;  // project/catalog-relative source owner where one exists
};

// One compile unit's cache decision, for the tests and the editor's report. `key`
// is the 32-character hexadecimal cache key; two builds of unchanged inputs
// produce the same key. `object` is the absolute object path.
struct ProjectCacheUnit {
    std::string unit;    // project-relative source, or a catalog unit path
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
    // A runtime `fallback` retry discarded the manifest (wide-call objects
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
    // The target to build. The v2 document has one target; empty uses
    // `project.target`, and a non-empty value that differs from it is a
    // TargetMismatch diagnostic.
    std::string target;
    // Artifact config directory under the build root.
    std::string config = "debug";
    // Debug source root handed to the linker. The project root when empty.
    std::string source_root;
    // Listings come from the project; a value here overrides it for a caller that
    // builds an unsaved draft. The optimizer level always comes from the project.
    std::optional<bool> listings;
    bool map = true;
    // `--gc-sections` for the link and for the runtime fallback. Unset uses the
    // target default: on for kr216 and kr232, off for kr32. An explicit false is
    // the no-GC opt-out.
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
    // True for a readable v1 document: `project` is empty and `legacy_project`
    // holds the read-only model the migration prompt converts.
    bool legacy = false;
    // True for a version-3 multi-target document: `multi_project` holds the
    // whole document and `project` is the resolved profile for the selected
    // target.
    bool multi_target = false;
    project::Project project;
    project::MultiTargetProject multi_project;
    project::v1::Project legacy_project;
    project::ProjectLocation location;
    project::Diagnostics diagnostics;
};

// Discovery plus loading against the structural v2 rules only (no catalog:
// selections are kept as written and not validated). A v1 document is returned
// read-only. This is the load-only path for resolving an image without a
// toolchain, and the loader used by clean.
ProjectLoad load_project(std::string_view root_or_file,
                         const std::filesystem::path& working_directory = {},
                         std::string_view target = {});

// Discovery plus loading with the target catalog: catalog defaults are applied
// and the full catalog rules (optimization, selections, listings) are validated.
// A v1 document is still returned read-only; the caller converts it with the
// chosen catalog.
ProjectLoad load_project(std::string_view root_or_file,
                         const TargetCatalog& catalog,
                         const std::filesystem::path& working_directory = {},
                         std::string_view target = {});

// The outcome of planning the project without running anything. `commands` and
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
    // The program image and its linker map. Empty `map` when map output is off.
    std::filesystem::path image;
    std::filesystem::path map;
    // Selected boot item, when the catalog selection names one. `kernel` and
    // `kernel_map` are the kernel image and its map under build_directory/kernel.
    // `kernel_item` is empty for a single-image build.
    std::string kernel_group;
    std::string kernel_item;
    std::filesystem::path kernel;
    std::filesystem::path kernel_map;
    // The debug source root handed to krld.
    std::string source_root;
    // Project-relative user sources in link order.
    std::vector<std::string> units;
    // The selected catalog ids: the runtime item (one-of) and the library items
    // in catalog group order with their selection order preserved.
    std::string runtime_item;
    std::vector<std::string> library_items;
    // Resolved plan inputs, split the way the link composes them: the runtime
    // item's units, the user units, the selected library items' units, then the
    // project's custom objects. An input is an absolute object path or, for an
    // object unit or a directly assembled `.s` unit, the catalog asset path.
    std::vector<std::string> runtime_inputs;
    std::vector<std::string> unit_inputs;
    std::vector<std::string> library_inputs;
    std::vector<std::string> custom_object_inputs;
    std::vector<std::string> kernel_inputs;
    // Every source an in-plan compile command reads, for the input check.
    std::vector<std::string> compile_sources;
    std::vector<ProjectCommand> commands;
    std::vector<ProjectArtifact> artifacts;
    project::Diagnostics diagnostics;
    std::string error;

    [[nodiscard]] bool has_kernel() const { return !kernel_item.empty(); }
};

struct ProjectBuildResult {
    bool ok = false;
    ProjectBuildPlan plan;
    // Every process that actually ran, executable and arguments, in order. A
    // runtime fallback that retries the program link records the retry too.
    // Cache hits are not executed, so a warm build records only the links.
    std::vector<std::vector<std::string>> commands;
    std::vector<ProjectArtifact> artifacts;
    // Absolute artifact paths: the program image and map, and the kernel pair
    // when the plan selected a boot item. `kernel`/`kernel_map` equal the plan's
    // values and are empty for a single-image build.
    std::filesystem::path image;
    std::filesystem::path map;
    std::filesystem::path kernel;
    std::filesystem::path kernel_map;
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

    // Resolves the target catalog from the toolchain sysroot, loads and validates.
    // A project needs that catalog (a missing catalog is reported naming its
    // expected path); a v1 document is returned read-only without one. For a
    // version-3 multi-target document `target` selects the profile (empty uses
    // the first profile in canonical order), and `multi_project` carries the
    // whole document.
    [[nodiscard]] ProjectLoad load_project(
        std::string_view root_or_file,
        const std::filesystem::path& working_directory = {},
        std::string_view target = {}) const;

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
    // `working_directory`. Catalog resolution happens in the plan, so a missing
    // catalog is reported there with its expected path.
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
    // Needs no toolchain or catalog. A path that would resolve outside the
    // project root, an unknown target and an unsafe config are refused rather
    // than deleted. `options.target` may be empty (the project's target) and
    // must otherwise agree with it.
    [[nodiscard]] ProjectCleanResult clean(
        const project::Project& project,
        const project::ProjectLocation& location,
        const ProjectBuildOptions& options) const;

    // load_project (structural) + clean.
    [[nodiscard]] ProjectCleanResult clean(
        std::string_view root_or_file,
        const ProjectBuildOptions& options,
        const std::filesystem::path& working_directory = {}) const;

private:
    ToolchainPaths paths_;
};

} // namespace krdbg::host
