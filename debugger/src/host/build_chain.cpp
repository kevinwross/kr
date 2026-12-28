#include "build_chain.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "catalog_build.h"
#include "krc/target/target.h"
#include "krdbg/project.h"
#include "krdbg/target_catalog.h"
#include "process.h"
#include "tool_settings.h"

namespace krdbg::host {
namespace {

namespace fs = std::filesystem;
namespace pm = krdbg::project;
using catalog_build::catalog_unit_compiles;
using catalog_build::catalog_layer_paths;
using catalog_build::first_catalog_error;
using catalog_build::item_link_settings;
using catalog_build::LinkSettings;
using catalog_build::unit_far_calls;

fs::path executable(const fs::path& directory, const std::string& name) {
#if defined(_WIN32)
    return directory / (name + ".exe");
#else
    return directory / name;
#endif
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return value;
}

void append(std::string& log, const std::string& text) {
    if (!text.empty()) {
        log += text;
        if (log.back() != '\n') {
            log.push_back('\n');
        }
    }
}

std::string unique_name(std::string base, std::set<std::string>& used) {
    const std::string candidate = std::move(base);
    if (used.insert(candidate).second) {
        return candidate;
    }
    for (unsigned suffix = 2;; ++suffix) {
        const std::string numbered = candidate + "-" + std::to_string(suffix);
        if (used.insert(numbered).second) {
            return numbered;
        }
    }
}

std::string first_diagnostic_error(const pm::Diagnostics& diagnostics) {
    for (const pm::Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.severity == pm::DiagnosticSeverity::Error) {
            return pm::format_diagnostic(diagnostic);
        }
    }
    return {};
}

// What a single-source build takes from the target catalog: the default
// `runtime` item and the default items of every other non-boot group, in
// catalog order. Boot groups are ignored: a source build is always one
// standalone image, while boot/kernel selection belongs to project builds.
struct SourceCatalog {
    TargetCatalog catalog;
    const TargetCatalogItem* runtime = nullptr;
    std::vector<const TargetCatalogItem*> libraries;
    std::string error;
};

SourceCatalog load_source_catalog(const ToolchainPaths& paths,
                                  const BuildOptions& options,
                                  const std::string& target) {
    SourceCatalog resolved;
    const std::string catalog_path =
        target_catalog_path_from_sysroot(paths.sysroot.generic_string(), target);
    const TargetCatalogLayerPaths layers = catalog_layer_paths(
        paths.sysroot.generic_string(),
        paths.user_config_directory.generic_string(),
        options.project_overlay_root, target);
    TargetCatalogLayeredLoadResult loaded = load_target_catalog_layers(layers);
    if (!loaded.ok) {
        std::string message = "the target catalog for \"" + target +
                              "\" is not installed at " +
                              (catalog_path.empty()
                                   ? std::string("<no toolchain sysroot>")
                                   : catalog_path) +
                              "; source builds for this target are unavailable";
        const std::string detail =
            first_catalog_error(loaded.diagnostics, catalog_path);
        if (!detail.empty()) {
            message += " (" + detail + ")";
        }
        resolved.error = message;
        return resolved;
    }
    resolved.catalog = std::move(loaded.catalog);
    // Use the project model's default selection so a source build and a new v2
    // project choose the same catalog items.
    pm::Project defaults;
    defaults.target = resolved.catalog.target;
    const pm::Diagnostics diagnostics =
        pm::apply_catalog_defaults(defaults, resolved.catalog);
    if (diagnostics.has_errors()) {
        resolved.error = first_diagnostic_error(diagnostics);
        if (resolved.error.empty()) {
            resolved.error = "the target catalog selections are not valid";
        }
        return resolved;
    }

    std::set<std::string> selected_ids;
    for (const TargetCatalogGroup& group : resolved.catalog.groups) {
        const std::vector<std::string> ids =
            defaults.selections.for_group(group.id);
        if (ids.empty()) {
            if (group.required) {
                resolved.error = "the target catalog for \"" +
                                 resolved.catalog.target +
                                 "\" has no default selection for required "
                                 "group \"" +
                                 group.id + "\"";
                return resolved;
            }
            continue;
        }
        if (group.selection == TargetCatalogSelection::One && ids.size() != 1) {
            resolved.error = "the target catalog group \"" + group.id +
                             "\" selects exactly one item; got " +
                             std::to_string(ids.size());
            return resolved;
        }
        for (const std::string& id : ids) {
            const TargetCatalogItem* item = group.find_item(id);
            if (item == nullptr) {
                resolved.error = "the target catalog group \"" + group.id +
                                 "\" names unknown item \"" + id + "\"";
                return resolved;
            }
            if (!selected_ids.insert(id).second) {
                resolved.error = "the target catalog selects item \"" + id +
                                 "\" more than once";
                return resolved;
            }
            if (group.id == "runtime") {
                if (resolved.runtime != nullptr) {
                    resolved.error =
                        "the target catalog selects more than one runtime "
                        "item";
                    return resolved;
                }
                resolved.runtime = item;
            } else if (group.id == "user_runtime") {
                // A single-source image has no boot item, so the user-runtime
                // option is ignored here just as ProjectBuilder ignores it
                // without a boot kernel. Its normal units include crt0_user.s;
                // linking those beside the runtime's crt0.s duplicates _start
                // as soon as section GC is off.
                continue;
            } else if (group.section != "boot") {
                resolved.libraries.push_back(item);
            }
        }
    }
    for (const TargetCatalogGroup& group : resolved.catalog.groups) {
        for (const std::string& id :
             defaults.selections.for_group(group.id)) {
            const TargetCatalogItem* item = group.find_item(id);
            if (item == nullptr) {
                continue;
            }
            for (const std::string& required : item->requires_items) {
                if (selected_ids.find(required) == selected_ids.end()) {
                    resolved.error = "the target catalog selects \"" + id +
                                     "\", which requires \"" + required +
                                     "\", but \"" + required +
                                     "\" is not selected";
                    return resolved;
                }
            }
            for (const std::string& conflicted : item->conflicts) {
                if (selected_ids.find(conflicted) != selected_ids.end()) {
                    resolved.error = "the target catalog selects \"" + id +
                                     "\", which conflicts with \"" +
                                     conflicted + "\"";
                    return resolved;
                }
            }
        }
    }
    return resolved;
}

// One single-source build's state. Everything the compile/link helpers need is
// resolved once: the output directory, the flat object naming under it, the
// shared krc prefix, and the catalog items chosen for this build.
struct BuildContext {
    const ToolchainPaths& paths;
    const BuildOptions& options;
    BuildResult& result;
    BuildContext(const ToolchainPaths& paths_in,
                 const BuildOptions& options_in, BuildResult& result_in)
        : paths(paths_in), options(options_in), result(result_in) {}

    fs::path output_directory;
    fs::path source;
    fs::path image;
    fs::path object;
    std::string stem;
    std::string target;
    bool assembly = false;
    std::vector<std::string> common;
    std::set<std::string> used_names;
    // Catalog-relative unit path -> flat object path. A fallback retry reuses
    // the same object for a unit the primary plan compiled; a fallback-only
    // unit gets a new unique name and is remembered for a later retry.
    std::map<std::string, fs::path> catalog_objects;
    const TargetCatalogItem* runtime_item = nullptr;
    std::vector<const TargetCatalogItem*> library_items;

    ProcessResult run(const fs::path& program,
                      const std::vector<std::string>& arguments) {
        std::vector<std::string> command;
        command.reserve(arguments.size() + 1);
        command.push_back(program.generic_string());
        command.insert(command.end(), arguments.begin(), arguments.end());
        result.commands.push_back(std::move(command));
        return run_process(program, arguments);
    }
};

fs::path catalog_object(BuildContext& context, const std::string& unit_path) {
    const auto found = context.catalog_objects.find(unit_path);
    if (found != context.catalog_objects.end()) {
        return found->second;
    }
    std::string flattened;
    flattened.reserve(unit_path.size());
    for (const char ch : unit_path) {
        flattened.push_back(ch == '/' || ch == '\\' ? '-' : ch);
    }
    const std::string unit_stem = fs::path(flattened).stem().string();
    const std::string base =
        context.stem + "-runtime-" +
        (unit_stem.empty() ? std::string("unit") : unit_stem);
    const std::string name = unique_name(base, context.used_names);
    fs::path object = context.output_directory / (name + ".kro");
    context.catalog_objects.emplace(unit_path, object);
    return object;
}

// Adds one catalog item's units (in item order) to `inputs`, compiling the
// source units that need krc. A unit that is assembled by krld or is an object
// asset is the direct asset path. `force_far_calls` is the fallback retry's
// wide setting: it compiles every source, assembly included, with
// --far-calls, matching the project builder's retry.
bool compile_catalog_item(BuildContext& context, const TargetCatalog& catalog,
                          const TargetCatalogItem& item, bool force_far_calls,
                          std::vector<std::string>& inputs) {
    for (const TargetCatalogUnit& unit : item.units) {
        const fs::path asset(catalog.asset_path(unit));
        const bool far_calls =
            force_far_calls || unit_far_calls(false, item, unit);
        if (!catalog_unit_compiles(unit, far_calls)) {
            inputs.push_back(asset.generic_string());
            continue;
        }
        const fs::path object = catalog_object(context, unit.path);
        std::vector<std::string> compile = context.common;
        if (far_calls) {
            compile.push_back("--far-calls");
        }
        compile.insert(compile.end(), unit.compile_flags.begin(),
                       unit.compile_flags.end());
        compile.push_back("-c");
        compile.push_back(asset.generic_string());
        compile.push_back("-o");
        compile.push_back(object.generic_string());
        const ProcessResult compiled = context.run(context.paths.krc, compile);
        append(context.result.log, compiled.output);
        if (compiled.exit_code != 0) {
            context.result.error =
                "krc failed to compile \"" + unit.path + "\"";
            return false;
        }
        inputs.push_back(object.generic_string());
    }
    return true;
}

bool compile_user_unit(BuildContext& context, const fs::path& source,
                       bool far_calls) {
    std::vector<std::string> compile = context.common;
    if (far_calls) {
        compile.push_back("--far-calls");
    }
    compile.push_back("-c");
    compile.push_back(source.generic_string());
    compile.push_back("-o");
    compile.push_back(context.object.generic_string());
    const ProcessResult compiled = context.run(context.paths.krc, compile);
    append(context.result.log, compiled.output);
    if (compiled.exit_code != 0) {
        context.result.error = "krc failed";
        return false;
    }
    return true;
}

// The program link settings for a source build: the BuildOptions entry/base,
// then the selected runtime item's non-empty catalog override. The linker
// `base` setting applies to kr32 only: a kr232 container records its own base
// and a kr216 image is self-addressed (the `ld.base` contract); a catalog item
// base still overrides everywhere.
LinkSettings program_link_settings(const BuildOptions& options,
                                   const std::string& target,
                                   const TargetCatalogItem* runtime_item) {
    LinkSettings settings;
    settings.entry =
        options.entry.empty() ? std::string("_start") : options.entry;
    settings.base = target == "kr32" ? options.base : std::string{};
    if (runtime_item != nullptr) {
        const LinkSettings override = item_link_settings(*runtime_item);
        if (!override.entry.empty()) {
            settings.entry = override.entry;
        }
        if (!override.base.empty()) {
            settings.base = override.base;
        }
    }
    return settings;
}

void append_link_tail(std::vector<std::string>& argv,
                      const BuildOptions& options, const fs::path& image,
                      const LinkSettings& settings) {
    argv.push_back("-o");
    argv.push_back(image.string());
    argv.push_back("--entry=" + settings.entry);
    if (!settings.base.empty()) {
        argv.push_back("--base=" + settings.base);
    }
    if (gc_sections_enabled(options)) {
        argv.push_back("--gc-sections");
    }
    if (options.map) {
        argv.push_back("--map=" + image.string() + ".map");
    }
    if (!options.source_root.empty()) {
        argv.push_back("--source-root=" + options.source_root);
    }
}

// Retries the program link with the runtime item's catalog `fallback` item
// (kr232 standard -> full), exactly as ProjectBuilder does: the fallback item's
// units replace the runtime inputs, the selected library items and the program
// source are recompiled with the fallback's wide setting, and the link is
// composed in the plan's order. No staged far-package copies are consulted:
// the catalog's library source units are compiled for the retry.
bool retry_with_fallback(BuildContext& context, const TargetCatalog& catalog,
                         const TargetCatalogItem& fallback_item,
                         std::string& retry_error) {
    retry_error.clear();
    const bool wide = fallback_item.far_calls;

    std::vector<std::string> runtime_retry;
    if (!compile_catalog_item(context, catalog, fallback_item, wide,
                              runtime_retry)) {
        retry_error = "fallback runtime: " + context.result.error;
        return false;
    }

    std::vector<std::string> user_retry;
    if (context.assembly) {
        user_retry.push_back(context.source.generic_string());
    } else {
        if (!compile_user_unit(context, context.source, wide)) {
            retry_error = "fallback program: " + context.result.error;
            return false;
        }
        user_retry.push_back(context.object.generic_string());
    }

    std::vector<std::string> library_retry;
    for (const TargetCatalogItem* item : context.library_items) {
        if (!compile_catalog_item(context, catalog, *item, wide,
                                  library_retry)) {
            retry_error = "fallback library: " + context.result.error;
            return false;
        }
    }

    LinkSettings settings = program_link_settings(
        context.options, context.target, context.runtime_item);
    const LinkSettings override = item_link_settings(fallback_item);
    if (!override.entry.empty()) {
        settings.entry = override.entry;
    }
    if (!override.base.empty()) {
        settings.base = override.base;
    }
    std::vector<std::string> link;
    link.push_back("--target=" + context.target);
    link.insert(link.end(), runtime_retry.begin(), runtime_retry.end());
    link.insert(link.end(), user_retry.begin(), user_retry.end());
    link.insert(link.end(), library_retry.begin(), library_retry.end());
    append_link_tail(link, context.options, context.image, settings);
    const ProcessResult linked = context.run(context.paths.krld, link);
    append(context.result.log, linked.output);
    if (linked.exit_code != 0) {
        retry_error = "retry link failed";
        return false;
    }
    return true;
}

} // namespace

bool discover_toolchain(const std::filesystem::path& prefix,
                        ToolchainPaths& paths, std::string& error) {
    if (prefix.empty()) {
        error = "toolchain prefix is empty";
        return false;
    }
    paths.prefix = prefix;
    // An installed prefix keeps the tools in bin/; a build collection (the tree's
    // canonical bin/ and bin/debug/) keeps them directly in the collection root.
    paths.krc = executable(prefix / "bin", "krc");
    paths.krld = executable(prefix / "bin", "krld");
    if (!std::filesystem::exists(paths.krc) || !std::filesystem::exists(paths.krld)) {
        paths.krc = executable(prefix, "krc");
        paths.krld = executable(prefix, "krld");
    }
    paths.sysroot = prefix / "share" / "krc" / "sysroot";
    if (!std::filesystem::exists(paths.krc)) {
        error = "krc is not installed under " + paths.krc.string();
        return false;
    }
    if (!std::filesystem::exists(paths.krld)) {
        error = "krld is not installed under " + paths.krld.string();
        return false;
    }
    if (!std::filesystem::exists(paths.sysroot)) {
        error = "the target sysroot is not installed under " +
                paths.sysroot.string();
        return false;
    }
    return true;
}

bool gc_sections_enabled(const BuildOptions& options) {
    return options.gc_sections.value_or(options.target == "kr216" ||
                                        options.target == "kr232");
}

BuildChain::BuildChain(ToolchainPaths paths) : paths_(std::move(paths)) {}

BuildResult BuildChain::build(const std::filesystem::path& source,
                              const BuildOptions& options) const {
    BuildResult result;
    const std::string extension = lower(source.extension().string());
    const bool assembly = extension == ".s";
    if (!assembly && extension != ".c" && extension != ".cpp" &&
        extension != ".cc" && extension != ".cxx") {
        result.error = "unsupported source type '" + extension + "'";
        return result;
    }
    if (!krdbg::is_supported_target(options.target)) {
        result.error = "unsupported target '" + options.target +
                       "' (expected " + krdbg::supported_targets_text() + ")";
        return result;
    }
    // -O2 is the compiler default and the family default for source builds.
    // Validate here so a bad settings file names the field instead of failing
    // inside krc.
    if (options.optimization != "-O0" && options.optimization != "-O1" &&
        options.optimization != "-O2") {
        result.error = "unsupported optimization '" + options.optimization +
                       "' (expected -O0, -O1 or -O2)";
        return result;
    }

    std::error_code code;
    const std::filesystem::path output_directory =
        std::filesystem::current_path(code) / "build" / "krdbg-host";
    if (code) {
        result.error = "cannot resolve the build directory";
        return result;
    }
    std::filesystem::create_directories(output_directory, code);
    if (code) {
        result.error = "cannot create " + output_directory.string();
        return result;
    }

    // Runtime and library/package units come from the installed target catalog.
    // A missing or invalid catalog is a clean failure naming its path; there is
    // no hard-coded per-target runtime path to fall back on.
    SourceCatalog catalog =
        load_source_catalog(paths_, options, options.target);
    if (!catalog.error.empty()) {
        result.error = catalog.error;
        return result;
    }

    const std::string stem = source.stem().string();
    // The image suffix comes from the compiler's one table, so a target added
    // there produces the right file name here without another branch.
    const auto target_id = krc::target::parse_target(options.target);
    const std::string image_suffix =
        target_id.has_value()
            ? std::string(krc::target::image_extension(*target_id))
            : std::string(".bin");

    BuildContext context(paths_, options, result);
    context.output_directory = output_directory;
    context.source = source;
    context.image = output_directory / (stem + image_suffix);
    context.object = output_directory / (stem + ".kro");
    context.stem = stem;
    context.target = options.target;
    context.assembly = assembly;
    context.runtime_item = catalog.runtime;
    context.library_items = catalog.libraries;

    context.common = {
        "--target=" + options.target,
        "--sysroot=" + paths_.sysroot.generic_string(),
    };
    // Leave -O2 off the command line: it is the compiler default. An explicit
    // lower level is a deliberate debugging choice and is passed through.
    if (options.optimization != "-O2") {
        context.common.push_back(options.optimization);
    }
    for (const std::string& define : options.defines) {
        context.common.push_back("-D" + define);
    }
    for (const std::string& include : options.include_paths) {
        context.common.push_back("-I" + include);
    }
    if (options.listing) {
        context.common.push_back("-l");
    }
    // The user's object keeps the stem name; catalog objects are namespaced
    // under `<stem>-runtime-...` so they can never collide with it.
    context.used_names.insert(stem);

    std::vector<std::string> runtime_inputs;
    if (catalog.runtime != nullptr &&
        !compile_catalog_item(context, catalog.catalog, *catalog.runtime,
                              false, runtime_inputs)) {
        return result;
    }

    std::vector<std::string> user_inputs;
    if (assembly) {
        // A raw `.s` program is assembled by krld as a direct link input, as it
        // always was.
        user_inputs.push_back(source.generic_string());
    } else {
        if (!compile_user_unit(context, source, false)) {
            return result;
        }
        user_inputs.push_back(context.object.generic_string());
    }

    std::vector<std::string> library_inputs;
    for (const TargetCatalogItem* item : catalog.libraries) {
        if (!compile_catalog_item(context, catalog.catalog, *item, false,
                                  library_inputs)) {
            return result;
        }
    }

    // The program link: runtime units, the user source, then selected library
    // items, in the same order the project builder composes them.
    LinkSettings settings =
        program_link_settings(options, options.target, catalog.runtime);
    std::vector<std::string> link;
    link.push_back("--target=" + options.target);
    link.insert(link.end(), runtime_inputs.begin(), runtime_inputs.end());
    link.insert(link.end(), user_inputs.begin(), user_inputs.end());
    link.insert(link.end(), library_inputs.begin(), library_inputs.end());
    append_link_tail(link, options, context.image, settings);

    const std::size_t link_log_start = result.log.size();
    const ProcessResult linked = context.run(paths_.krld, link);
    append(result.log, linked.output);
    bool link_ok = linked.exit_code == 0;
    if (!link_ok && catalog.runtime != nullptr &&
        !catalog.runtime->fallback.empty()) {
        // The selected runtime item declares a catalog fallback: retry through
        // it (kr232 standard -> full). The failed probe is not part of the
        // user-visible log when the retry succeeds, matching the project
        // builder.
        const std::size_t failed_probe_log_end = result.log.size();
        const TargetCatalogItem* fallback_item = nullptr;
        if (const TargetCatalogGroup* runtime_group =
                catalog.catalog.find_group("runtime")) {
            fallback_item =
                runtime_group->find_item(catalog.runtime->fallback);
        }
        std::string retry_error;
        bool retried = false;
        if (fallback_item == nullptr) {
            retry_error = "the catalog fallback \"" +
                          catalog.runtime->fallback +
                          "\" is not in the runtime group";
        } else {
            retried = retry_with_fallback(context, catalog.catalog,
                                          *fallback_item, retry_error);
        }
        if (!retried) {
            result.error = "krld failed";
            if (!retry_error.empty()) {
                result.error += "\nruntime fallback failed: " + retry_error;
            }
            return result;
        }
        if (failed_probe_log_end >= link_log_start) {
            result.log.erase(link_log_start,
                             failed_probe_log_end - link_log_start);
        }
        link_ok = true;
        result.error.clear();
    }
    if (!link_ok) {
        result.error = "krld failed";
        return result;
    }

    if (!std::filesystem::exists(context.image)) {
        result.error = "the build did not write " + context.image.string();
        return result;
    }
    result.ok = true;
    result.image = context.image;
    return result;
}

} // namespace krdbg::host
