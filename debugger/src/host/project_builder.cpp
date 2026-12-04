#include "project_builder.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "process.h"

namespace krdbg::host {
namespace {

namespace fs = std::filesystem;
namespace pm = krdbg::project;

std::string environment_value(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string result(value);
        std::free(value);
        return result;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
#endif
}

fs::path absolute_or_unchanged(const fs::path& path) {
    if (path.empty()) {
        return path;
    }
    std::error_code code;
    const fs::path absolute = fs::absolute(path, code);
    return code ? path : absolute.lexically_normal();
}

ToolchainPaths absolute_toolchain(ToolchainPaths paths) {
    paths.prefix = absolute_or_unchanged(paths.prefix);
    paths.krc = absolute_or_unchanged(paths.krc);
    paths.krld = absolute_or_unchanged(paths.krld);
    paths.sysroot = absolute_or_unchanged(paths.sysroot);
    return paths;
}

void append_log(std::string& log, const std::string& text) {
    if (text.empty()) {
        return;
    }
    log += text;
    if (log.back() != '\n') {
        log.push_back('\n');
    }
}

void append_diagnostics(pm::Diagnostics& target, const pm::Diagnostics& source) {
    target.items.insert(target.items.end(), source.items.begin(),
                        source.items.end());
}

// A one-line rendering of an argv array for a diagnostic. This is never executed
// and never re-parsed; argument boundaries stay in the vector.
std::string display_command(const std::vector<std::string>& argv) {
    std::string text;
    for (const std::string& argument : argv) {
        if (!text.empty()) {
            text += ' ';
        }
        text += argument;
    }
    return text;
}

std::string enabled_targets_text(const pm::Project& project) {
    std::string text;
    for (const std::string& id : pm::target_ids()) {
        if (project.targets.find(id) == project.targets.end()) {
            continue;
        }
        if (!text.empty()) {
            text += ", ";
        }
        text += id;
    }
    return text.empty() ? "none" : text;
}

// The object stem for one project-relative source. Directory separators become
// "-" so two same-named sources in different folders keep distinct objects;
// `unique_name` settles the remaining same-stem collisions deterministically.
std::string unit_stem(std::string_view relative_path) {
    const std::string normalized = pm::normalize_relative_path(relative_path);
    std::string flattened;
    flattened.reserve(normalized.size());
    for (const char ch : normalized) {
        flattened.push_back(ch == '/' ? '-' : ch);
    }
    const std::string stem = fs::path(flattened).stem().generic_string();
    return stem.empty() ? std::string("unit") : stem;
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

fs::path resolve_path(const std::string& root, const std::string& relative) {
    return fs::path(pm::resolve_relative_path(root, relative));
}

void add_artifact(std::vector<ProjectArtifact>& artifacts, std::string kind,
                  const fs::path& path, std::string unit) {
    artifacts.push_back(ProjectArtifact{std::move(kind), path.generic_string(),
                                        std::move(unit)});
}

// The compile prefix the plan and the kr232 full-runtime retry share. The argv is
// a vector from the first element on; nothing here builds a shell line.
std::vector<std::string> compile_prefix(
    const ToolchainPaths& paths, const std::string& target,
    const std::string& optimization, const std::vector<std::string>& defines,
    const std::vector<std::string>& include_paths, bool far_calls) {
    std::vector<std::string> prefix;
    prefix.push_back(paths.krc.generic_string());
    prefix.push_back("--target=" + target);
    if (!paths.sysroot.empty()) {
        prefix.push_back("--sysroot=" + paths.sysroot.generic_string());
    }
    // -O2 is the compiler default: leaving it off keeps the argv identical to the
    // single-source chain. A lower level is a deliberate choice.
    if (optimization != "-O2") {
        prefix.push_back(optimization);
    }
    for (const std::string& define : defines) {
        prefix.push_back("-D" + define);
    }
    for (const std::string& include : include_paths) {
        prefix.push_back("-I" + include);
    }
    if (far_calls) {
        prefix.push_back("--far-calls");
    }
    return prefix;
}

void append_compile_arguments(std::vector<std::string>& argv,
                              const fs::path& source, const fs::path& object) {
    argv.push_back("-c");
    argv.push_back(source.generic_string());
    argv.push_back("-o");
    argv.push_back(object.generic_string());
}

void add_compile_command(ProjectBuildPlan& plan,
                         const std::vector<std::string>& prefix,
                         const fs::path& source, const fs::path& object,
                         const fs::path& listing, const std::string& unit,
                         bool listings) {
    // `krc -c` on an assembly source assembles it directly and writes no
    // listing, so the plan must not claim one.
    const bool assembly = source.extension() == ".s";
    ProjectCommand command;
    command.kind = "compile";
    command.unit = unit;
    command.argv = prefix;
    append_compile_arguments(command.argv, source, object);
    if (listings && !assembly) {
        command.argv.push_back("--listing=" + listing.generic_string());
    }
    plan.commands.push_back(std::move(command));
    plan.compile_sources.push_back(source.generic_string());
    add_artifact(plan.artifacts, "object", object, unit);
    if (listings && !assembly) {
        add_artifact(plan.artifacts, "listing", listing, unit);
    }
}

// The `.kro` packages the target sysroot installs beside the kr232 runtime.
std::vector<fs::path> kr232_packages(const ToolchainPaths& paths) {
    std::vector<fs::path> packages;
    const fs::path directory = paths.sysroot / "kr232" / "lib";
    std::error_code code;
    fs::directory_iterator iterator(directory, code);
    if (code) {
        return packages;
    }
    while (iterator != fs::directory_iterator()) {
        std::error_code entry_code;
        const fs::path candidate = iterator->path();
        if (fs::is_regular_file(candidate, entry_code) && !entry_code &&
            candidate.extension() == ".kro") {
            packages.push_back(candidate);
        }
        iterator.increment(code);
        if (code) {
            return {};
        }
    }
    std::sort(packages.begin(), packages.end(),
              [](const fs::path& left, const fs::path& right) {
                  return left.generic_string() < right.generic_string();
              });
    return packages;
}

std::vector<std::string> split_path_entries() {
    const std::string value = environment_value("PATH");
#if defined(_WIN32)
    constexpr char separator = ';';
#else
    constexpr char separator = ':';
#endif
    std::vector<std::string> entries;
    std::size_t start = 0;
    while (start <= value.size()) {
        const std::size_t end = value.find(separator, start);
        entries.push_back(value.substr(
            start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return entries;
}

// Resolves the program word of a command. A `<krc>`-style expansion is already
// an absolute path; a bare name such as "cmake" is looked up on PATH because
// `run_process` executes the path it is given and does not search. An empty path
// means the program was not found, so the caller can name it.
fs::path resolve_program(const fs::path& executable,
                         const fs::path& working_directory) {
    const std::string text = executable.generic_string();
    if (text.empty()) {
        return {};
    }
    std::error_code code;
    if (text.find('/') != std::string::npos) {
        fs::path candidate = executable;
        if (executable.is_relative() && !working_directory.empty()) {
            candidate = working_directory / executable;
        }
        candidate = candidate.lexically_normal();
        if (fs::exists(candidate, code) && !code) {
            return candidate;
        }
        return {};
    }
    std::vector<std::string> names{text};
#if defined(_WIN32)
    if (executable.extension().empty()) {
        names.push_back(text + ".exe");
    }
#endif
    for (const std::string& directory : split_path_entries()) {
        if (directory.empty()) {
            continue;
        }
        for (const std::string& name : names) {
            const fs::path candidate = fs::path(directory) / name;
            if (fs::exists(candidate, code) && !code) {
                return candidate;
            }
        }
    }
    return {};
}

// Runs one planned argv array. The composed command is recorded before the
// process starts, so a failure can name the exact invocation and a test can
// assert what reached the command line.
bool run_command(const std::vector<std::string>& argv,
                 const fs::path& working_directory,
                 std::vector<std::vector<std::string>>& executed,
                 std::string& log, std::string& error) {
    if (argv.empty()) {
        error = "empty command";
        return false;
    }
    const fs::path program = resolve_program(argv.front(), working_directory);
    if (program.empty()) {
        error = "cannot find program \"" + argv.front() + "\"";
        return false;
    }
    executed.push_back(argv);
    const std::vector<std::string> arguments(argv.begin() + 1, argv.end());
    const ProcessResult run = run_process(program, arguments, working_directory);
    append_log(log, run.output);
    if (run.exit_code != 0) {
        error = "command failed (exit " + std::to_string(run.exit_code) + "): " +
                display_command(argv);
        return false;
    }
    return true;
}

std::string first_error(const pm::Diagnostics& diagnostics) {
    for (const pm::Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.severity == pm::DiagnosticSeverity::Error) {
            return pm::format_diagnostic(diagnostic);
        }
    }
    return {};
}

// The target-profile values both the plan and the kr232 retry need.
struct NativeSettings {
    std::string optimization;
    std::vector<std::string> include_paths;
    bool far_calls = false;
};

NativeSettings native_settings(const pm::ProjectLocation& location,
                               const ProjectBuildOptions& options,
                               const pm::TargetProfile& profile) {
    NativeSettings settings;
    settings.optimization = options.optimization.empty()
                                ? profile.optimization
                                : options.optimization;
    for (const std::string& include : profile.include_paths) {
        settings.include_paths.push_back(
            pm::resolve_relative_path(location.root, include));
    }
    settings.far_calls = profile.far_calls && options.target == "kr232";
    return settings;
}

// --- Native plan -----------------------------------------------------------

ProjectBuildPlan plan_native(const ToolchainPaths& paths,
                             const pm::Project& project,
                             const pm::ProjectLocation& location,
                             const ProjectBuildOptions& options) {
    ProjectBuildPlan plan;
    plan.target = options.target;
    plan.config = options.config.empty() ? "debug" : options.config;
    plan.location = location;
    const std::string root = location.root;

    append_diagnostics(plan.diagnostics, pm::validate_project(project, root));
    if (plan.diagnostics.has_errors()) {
        plan.error = "the project document is not valid";
        return plan;
    }
    if (!pm::is_target_id(options.target)) {
        plan.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget, "targets",
                                   "unknown target \"" + options.target + "\"");
        plan.error = "unknown target \"" + options.target + "\"";
        return plan;
    }
    const auto profile_it = project.targets.find(options.target);
    if (profile_it == project.targets.end()) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidTarget, "targets." + options.target,
            "the project does not enable target \"" + options.target +
                "\" (enabled: " + enabled_targets_text(project) + ")");
        plan.error = "target \"" + options.target +
                     "\" is not enabled in the project (enabled: " +
                     enabled_targets_text(project) + ")";
        return plan;
    }
    if (paths.krc.empty() || paths.krld.empty() || paths.sysroot.empty()) {
        plan.error =
            "the toolchain is not discovered (krc, krld and the sysroot are "
            "required for a native build)";
        return plan;
    }
    const pm::TargetProfile& profile = profile_it->second;
    const NativeSettings settings =
        native_settings(location, options, profile);
    if (!pm::is_optimization_level(settings.optimization)) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidOptimization,
            "targets." + options.target + ".optimization",
            "unsupported optimization \"" + settings.optimization +
                "\"; expected -O0, -O1 or -O2");
        plan.error = "unsupported optimization \"" + settings.optimization + "\"";
        return plan;
    }

    plan.build_directory = fs::path(pm::resolve_relative_path(
        root, pm::resolve_build_root(project) + "/" + options.target + "/" +
                  plan.config));
    const fs::path object_directory = plan.build_directory / "obj";
    const fs::path runtime_directory = plan.build_directory / "runtime";
    const std::string output = pm::resolve_output(project, options.target, root);
    if (output.empty()) {
        plan.error = "the project does not resolve an output for target \"" +
                     options.target + "\"";
        return plan;
    }
    plan.image = fs::path(pm::resolve_relative_path(root, output));
    if (options.map) {
        plan.map = fs::path(plan.image.generic_string() + ".map");
    }
    plan.source_root = options.source_root.empty() ? root : options.source_root;

    const auto prefix = [&](bool far_calls) {
        return compile_prefix(paths, options.target, settings.optimization,
                              profile.defines, settings.include_paths, far_calls);
    };

    std::set<std::string> used_names;

    // 1. Runtime and startup. Automatic mode follows the sysroot conventions the
    // single-source chain already uses; manual mode uses the profile's objects.
    if (profile.runtime == pm::AutoMode::Auto) {
        if (options.target == "kr32") {
            // kr32 assembles its runtime inside krld: the .s files are link
            // inputs, not objects this build compiles.
            for (const char* name : {"crt0.s", "fileio.s", "eh.s"}) {
                plan.runtime_inputs.push_back(
                    (paths.sysroot / "kr32" / "lib" / name).generic_string());
            }
        } else if (options.target == "kr216") {
            for (const char* name :
                 {"crt0.s", "syscalls.s", "eh.s", "libc.c", "display.c"}) {
                const fs::path source = paths.sysroot / "kr216" / "lib" / name;
                const std::string stem = unique_name(
                    "runtime-" + fs::path(name).stem().generic_string(),
                    used_names);
                const fs::path object = runtime_directory / (stem + ".kro");
                const fs::path listing = runtime_directory / (stem + ".lst");
                add_compile_command(plan, prefix(settings.far_calls), source,
                                    object, listing,
                                    "runtime/" + std::string(name),
                                    options.listings);
                plan.runtime_inputs.push_back(object.generic_string());
            }
        } else {
            // kr232 compiles its startup and takes the installed packages.
            const fs::path source = paths.sysroot / "kr232" / "lib" / "crt0.s";
            const std::string stem = unique_name("runtime-crt0", used_names);
            const fs::path object = runtime_directory / (stem + ".kro");
            const fs::path listing = runtime_directory / (stem + ".lst");
            add_compile_command(plan, prefix(settings.far_calls), source, object,
                                listing, "runtime/crt0.s", options.listings);
            plan.runtime_inputs.push_back(object.generic_string());
        }
    } else {
        for (const std::string& unit : profile.runtime_units) {
            plan.runtime_inputs.push_back(
                resolve_path(root, unit).generic_string());
        }
    }

    // 2. Libraries in automatic mode, or the profile's explicit objects.
    if (profile.libraries == pm::AutoMode::Auto) {
        if (options.target == "kr32") {
            plan.library_inputs.push_back(
                (paths.sysroot / "kr32" / "lib" / "libkrcrt.kro")
                    .generic_string());
        } else if (options.target == "kr232") {
            for (const fs::path& package : kr232_packages(paths)) {
                plan.library_inputs.push_back(package.generic_string());
            }
        }
        // kr216's libc and display are runtime sources compiled above.
    } else {
        for (const std::string& object : profile.library_objects) {
            plan.library_inputs.push_back(
                resolve_path(root, object).generic_string());
        }
    }

    // 3. The user units, in document order (shared list, then target additions),
    // minus target exclusions. An assembly unit is assembled by krld, as the
    // single-source chain does.
    std::vector<std::string> units;
    const auto excluded = [&profile](const std::string& normalized) {
        for (const std::string& entry : profile.sources.exclude) {
            if (pm::normalize_relative_path(entry) == normalized) {
                return true;
            }
        }
        return false;
    };
    for (const std::string& source : project.sources) {
        const std::string normalized = pm::normalize_relative_path(source);
        if (!normalized.empty() && !excluded(normalized)) {
            units.push_back(normalized);
        }
    }
    for (const std::string& addition : profile.sources.add) {
        const std::string normalized = pm::normalize_relative_path(addition);
        if (normalized.empty()) {
            continue;
        }
        if (std::find(units.begin(), units.end(), normalized) == units.end()) {
            units.push_back(normalized);
        }
    }
    plan.units = units;

    for (const std::string& unit : units) {
        const fs::path source = resolve_path(root, unit);
        if (source.extension() == ".s") {
            plan.unit_inputs.push_back(source.generic_string());
            continue;
        }
        const std::string stem = unique_name(unit_stem(unit), used_names);
        const fs::path object = object_directory / (stem + ".kro");
        const fs::path listing = object_directory / (stem + ".lst");
        add_compile_command(plan, prefix(settings.far_calls), source, object,
                            listing, unit, options.listings);
        plan.unit_inputs.push_back(object.generic_string());
    }

    // 4. The link, in the plan's order: runtime/startup, then the manifest's
    // user units, then the libraries. Entry and base come from the profile or the
    // target's toolchain defaults.
    std::vector<std::string> link;
    link.push_back(paths.krld.generic_string());
    link.push_back("--target=" + options.target);
    link.insert(link.end(), plan.runtime_inputs.begin(),
                plan.runtime_inputs.end());
    link.insert(link.end(), plan.unit_inputs.begin(), plan.unit_inputs.end());
    link.insert(link.end(), plan.library_inputs.begin(),
                plan.library_inputs.end());
    link.push_back("-o");
    link.push_back(plan.image.generic_string());
    link.push_back("--entry=" + (profile.entry.empty() ? std::string("_start")
                                                       : profile.entry));
    if (!profile.base.empty()) {
        link.push_back("--base=" + profile.base);
    }
    if (options.map) {
        link.push_back("--map=" + plan.map.generic_string());
    }
    if (!plan.source_root.empty()) {
        link.push_back("--source-root=" + plan.source_root);
    }
    plan.commands.push_back(ProjectCommand{"link", "", std::move(link)});
    add_artifact(plan.artifacts, "image", plan.image, "");
    if (options.map) {
        add_artifact(plan.artifacts, "map", plan.map, "");
    }
    plan.ok = true;
    return plan;
}

// --- External plan ---------------------------------------------------------

ProjectBuildPlan plan_external(const ToolchainPaths& paths,
                               const pm::Project& project,
                               const pm::ProjectLocation& location,
                               const ProjectBuildOptions& options) {
    ProjectBuildPlan plan;
    plan.target = options.target;
    plan.config = options.config.empty() ? "debug" : options.config;
    plan.location = location;
    const std::string root = location.root;

    append_diagnostics(plan.diagnostics, pm::validate_project(project, root));
    if (plan.diagnostics.has_errors()) {
        plan.error = "the project document is not valid";
        return plan;
    }
    if (!project.build.has_value()) {
        plan.error = "the project has no external build section";
        return plan;
    }
    if (project.targets.find(options.target) == project.targets.end()) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidTarget, "targets." + options.target,
            "the project does not enable target \"" + options.target +
                "\" (enabled: " + enabled_targets_text(project) + ")");
        plan.error = "target \"" + options.target +
                     "\" is not enabled in the project (enabled: " +
                     enabled_targets_text(project) + ")";
        return plan;
    }
    const pm::BuildToolchain toolchain{paths.krc.generic_string(),
                                       paths.krld.generic_string(),
                                       paths.sysroot.generic_string()};
    const pm::CommandResult expanded =
        pm::expand_build_command(project.build->command, toolchain);
    append_diagnostics(plan.diagnostics, expanded.diagnostics);
    if (!expanded.ok || expanded.argv.empty()) {
        plan.error = "the external build command is not valid";
        return plan;
    }
    plan.build_directory = fs::path(pm::resolve_relative_path(
        root, pm::resolve_build_root(project) + "/" + options.target + "/" +
                  plan.config));
    plan.image = resolve_path(root, project.build->image);
    plan.external = true;
    plan.requires_confirmation = !options.external_command_confirmed;
    plan.commands.push_back(ProjectCommand{"external", "", expanded.argv});
    add_artifact(plan.artifacts, "image", plan.image, "");
    plan.ok = true;
    return plan;
}

// --- Execution -------------------------------------------------------------

// Checks every compile input the plan names, so a missing source or an
// uninstalled staged runtime is reported as that file rather than as a tool
// failure. The link's runtime and library inputs are checked after the compiles
// have written the objects this build produces.
bool check_compile_inputs(const ProjectBuildPlan& plan, const std::string& root,
                          std::string& error) {
    std::error_code code;
    for (const std::string& unit : plan.units) {
        if (!fs::exists(resolve_path(root, unit), code) || code) {
            error = "source unit \"" + unit + "\" does not exist under " + root;
            return false;
        }
    }
    for (const std::string& source : plan.compile_sources) {
        if (!fs::exists(fs::path(source), code) || code) {
            error = "compile input is not installed at " + source;
            return false;
        }
    }
    return true;
}

bool check_link_inputs(const ProjectBuildPlan& plan, std::string& error) {
    std::error_code code;
    for (const std::string& input : plan.runtime_inputs) {
        if (!fs::exists(fs::path(input), code) || code) {
            error = "the runtime is not installed at " + input;
            return false;
        }
    }
    for (const std::string& input : plan.library_inputs) {
        if (!fs::exists(fs::path(input), code) || code) {
            error = "a library object is not installed at " + input;
            return false;
        }
    }
    return true;
}

bool execute_compiles(const ProjectBuildPlan& plan,
                      std::vector<std::vector<std::string>>& executed,
                      std::string& log, std::string& error) {
    const fs::path root(plan.location.root);
    for (const ProjectCommand& command : plan.commands) {
        if (command.kind != "compile") {
            continue;
        }
        std::string failure;
        if (!run_command(command.argv, root, executed, log, failure)) {
            error = "krc failed to compile \"" + command.unit + "\"";
            if (!failure.empty()) {
                error += " (" + failure + ")";
            }
            return false;
        }
    }
    return true;
}

bool execute_link(const ProjectBuildPlan& plan,
                  std::vector<std::vector<std::string>>& executed,
                  std::string& log, std::string& error) {
    for (const ProjectCommand& command : plan.commands) {
        if (command.kind != "link") {
            continue;
        }
        return run_command(command.argv, fs::path(plan.location.root), executed,
                           log, error);
    }
    error = "the plan has no link command";
    return false;
}

// The kr232 sysroot stages its long runtime beside the packages. A program that
// uses malloc, printf or stdio leaves symbols unresolved against the package-only
// link; retry with the staged full runtime and wide calls, exactly as the
// single-source chain does. Returns true only when the retry writes the image.
bool retry_kr232_full_runtime(const ToolchainPaths& paths,
                              const pm::Project& project,
                              const pm::ProjectLocation& location,
                              const ProjectBuildOptions& options,
                              const ProjectBuildPlan& plan,
                              std::vector<std::vector<std::string>>& executed,
                              std::vector<ProjectArtifact>& artifacts,
                              std::string& log) {
    if (plan.target != "kr232") {
        return false;
    }
    const auto profile_it = project.targets.find(plan.target);
    if (profile_it == project.targets.end() ||
        profile_it->second.runtime != pm::AutoMode::Auto) {
        return false;
    }
    const NativeSettings settings =
        native_settings(location, options, profile_it->second);
    const fs::path runtime_directory = plan.build_directory / "runtime";
    const fs::path full_runtime = paths.sysroot / "kr232" / "lib" / "debug-runtime";
    if (!fs::exists(full_runtime)) {
        return false;
    }
    std::error_code code;
    fs::create_directories(runtime_directory, code);
    if (code) {
        return false;
    }

    const auto compile = [&](const fs::path& source, bool far_calls,
                             const std::string& unit) {
        const fs::path object = runtime_directory / ("debug-" + unit + ".kro");
        std::vector<std::string> argv =
            compile_prefix(paths, plan.target, settings.optimization,
                           profile_it->second.defines, settings.include_paths,
                           far_calls);
        append_compile_arguments(argv, source, object);
        std::string failure;
        if (!run_command(argv, fs::path(location.root), executed, log,
                         failure)) {
            return fs::path{};
        }
        add_artifact(artifacts, "object", object, "runtime/" + unit);
        return object;
    };
    std::vector<std::string> full_objects;
    for (const auto& [name, far_calls] : std::vector<std::pair<const char*, bool>>{
             {"libc_full.c", true}, {"fileio_full.s", true}, {"eh.s", false}}) {
        const fs::path source = full_runtime / name;
        if (!fs::exists(source)) {
            return false;
        }
        const std::string unit = fs::path(name).stem().generic_string();
        const fs::path object = compile(source, far_calls, unit);
        if (object.empty()) {
            return false;
        }
        full_objects.push_back(object.generic_string());
    }
    // Recompile the program units with wide calls: the full runtime makes the
    // image exceed a short call range, as the single-source chain found.
    std::vector<std::string> wide_units;
    for (const std::string& unit : plan.units) {
        const fs::path source = resolve_path(location.root, unit);
        if (source.extension() == ".s") {
            wide_units.push_back(source.generic_string());
            continue;
        }
        const fs::path object = [&]() {
            for (const ProjectArtifact& artifact : plan.artifacts) {
                if (artifact.kind == "object" && artifact.unit == unit) {
                    return fs::path(artifact.path);
                }
            }
            return fs::path{};
        }();
        if (object.empty()) {
            continue;
        }
        std::vector<std::string> argv =
            compile_prefix(paths, plan.target, settings.optimization,
                           profile_it->second.defines, settings.include_paths,
                           true);
        append_compile_arguments(argv, source, object);
        std::string failure;
        if (!run_command(argv, fs::path(location.root), executed, log,
                         failure)) {
            return false;
        }
        wide_units.push_back(object.generic_string());
    }

    std::vector<std::string> link;
    link.push_back(paths.krld.generic_string());
    link.push_back("--target=" + plan.target);
    link.insert(link.end(), plan.runtime_inputs.begin(),
                plan.runtime_inputs.end());
    link.insert(link.end(), full_objects.begin(), full_objects.end());
    link.insert(link.end(), wide_units.begin(), wide_units.end());
    link.insert(link.end(), plan.library_inputs.begin(),
                plan.library_inputs.end());
    link.push_back("-o");
    link.push_back(plan.image.generic_string());
    const pm::TargetProfile& profile = profile_it->second;
    link.push_back("--entry=" + (profile.entry.empty() ? std::string("_start")
                                                       : profile.entry));
    if (!profile.base.empty()) {
        link.push_back("--base=" + profile.base);
    }
    if (!plan.map.empty()) {
        link.push_back("--map=" + plan.map.generic_string());
    }
    if (!plan.source_root.empty()) {
        link.push_back("--source-root=" + plan.source_root);
    }
    std::string failure;
    if (!run_command(link, fs::path(location.root), executed, log, failure)) {
        return false;
    }
    return fs::exists(plan.image, code) && !code;
}

} // namespace

ProjectLoad load_project(std::string_view root_or_file,
                         const std::filesystem::path& working_directory) {
    ProjectLoad result;
    std::string request(root_or_file);
    if (request.empty()) {
        std::error_code code;
        const fs::path directory = working_directory.empty()
                                       ? fs::current_path(code)
                                       : working_directory;
        if (code) {
            result.diagnostics.add_error(
                pm::DiagnosticCode::RootNotFound, "",
                "cannot resolve the working directory");
            return result;
        }
        request = directory.generic_string();
    }
    pm::LoadResult loaded = pm::load_project(request);
    result.ok = loaded.ok;
    result.location = std::move(loaded.location);
    result.project = std::move(loaded.project);
    result.diagnostics = std::move(loaded.diagnostics);
    return result;
}

ProjectBuilder::ProjectBuilder(ToolchainPaths paths)
    : paths_(absolute_toolchain(std::move(paths))) {}

ProjectBuildPlan ProjectBuilder::plan(const pm::Project& project,
                                      const pm::ProjectLocation& location,
                                      const ProjectBuildOptions& options,
                                      ProjectBuildMode mode) const {
    const bool external = mode == ProjectBuildMode::External ||
                          (mode == ProjectBuildMode::Auto &&
                           project.build.has_value());
    if (external) {
        return plan_external(paths_, project, location, options);
    }
    return plan_native(paths_, project, location, options);
}

ProjectBuildPlan ProjectBuilder::plan(
    std::string_view root_or_file, const ProjectBuildOptions& options,
    ProjectBuildMode mode, const std::filesystem::path& working_directory) const {
    const ProjectLoad loaded = load_project(root_or_file, working_directory);
    if (!loaded.ok) {
        ProjectBuildPlan plan;
        plan.target = options.target;
        plan.config = options.config.empty() ? "debug" : options.config;
        plan.diagnostics = loaded.diagnostics;
        plan.error = first_error(loaded.diagnostics);
        if (plan.error.empty()) {
            plan.error = "cannot load the project";
        }
        return plan;
    }
    return plan(loaded.project, loaded.location, options, mode);
}

ProjectBuildResult ProjectBuilder::build(const pm::Project& project,
                                         const pm::ProjectLocation& location,
                                         const ProjectBuildOptions& options,
                                         ProjectBuildMode mode) const {
    ProjectBuildResult result;
    result.plan = plan(project, location, options, mode);
    result.image = result.plan.image;
    result.artifacts = result.plan.artifacts;
    if (!result.plan.ok) {
        result.error = result.plan.error;
        if (result.error.empty()) {
            result.error = first_error(result.plan.diagnostics);
        }
        return result;
    }
    const fs::path root(location.root);
    if (result.plan.external) {
        if (!options.external_command_confirmed) {
            result.error =
                "the external build command is not confirmed; show " +
                display_command(result.plan.commands.front().argv) +
                " to the user and confirm before running it";
            return result;
        }
        std::string failure;
        if (!run_command(result.plan.commands.front().argv, root,
                         result.commands, result.log, failure)) {
            result.error = "the external build command failed: " + failure;
            return result;
        }
        std::error_code code;
        if (!fs::exists(result.plan.image, code) || code) {
            result.error = "the external build command did not write " +
                           result.plan.image.generic_string();
            return result;
        }
        result.ok = true;
        return result;
    }

    if (!check_compile_inputs(result.plan, location.root, result.error)) {
        return result;
    }
    std::error_code code;
    fs::create_directories(result.plan.build_directory / "obj", code);
    if (code) {
        result.error = "cannot create the build directory " +
                       (result.plan.build_directory / "obj").generic_string();
        return result;
    }
    code.clear();
    fs::create_directories(result.plan.build_directory / "runtime", code);
    if (code) {
        result.error = "cannot create the build directory " +
                       (result.plan.build_directory / "runtime")
                           .generic_string();
        return result;
    }

    if (!execute_compiles(result.plan, result.commands, result.log,
                          result.error)) {
        return result;
    }
    if (!check_link_inputs(result.plan, result.error)) {
        return result;
    }
    if (!execute_link(result.plan, result.commands, result.log, result.error)) {
        const std::string original_error = result.error;
        result.artifacts = result.plan.artifacts;
        if (!retry_kr232_full_runtime(paths_, project, location, options,
                                      result.plan, result.commands,
                                      result.artifacts, result.log)) {
            result.error = original_error;
            return result;
        }
        // The retry wrote the image; the first link's failure is history.
        result.error.clear();
    }
    code.clear();
    if (!fs::exists(result.plan.image, code) || code) {
        result.error = "the build did not write " +
                       result.plan.image.generic_string();
        return result;
    }
    if (options.map && !result.plan.map.empty() &&
        (!fs::exists(result.plan.map, code) || code)) {
        result.error =
            "the link did not write the map " + result.plan.map.generic_string();
        return result;
    }
    result.ok = true;
    return result;
}

ProjectBuildResult ProjectBuilder::build(
    std::string_view root_or_file, const ProjectBuildOptions& options,
    ProjectBuildMode mode, const std::filesystem::path& working_directory) const {
    const ProjectLoad loaded = load_project(root_or_file, working_directory);
    if (!loaded.ok) {
        ProjectBuildResult result;
        result.plan.target = options.target;
        result.plan.config = options.config.empty() ? "debug" : options.config;
        result.plan.diagnostics = loaded.diagnostics;
        result.error = first_error(loaded.diagnostics);
        if (result.error.empty()) {
            result.error = "cannot load the project";
        }
        return result;
    }
    return build(loaded.project, loaded.location, options, mode);
}

} // namespace krdbg::host
