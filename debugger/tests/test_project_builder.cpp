#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "build_chain.h"
#include "krdbg/project.h"
#include "project_builder.h"

#if defined(KRDBG_HAVE_KR32)
#include "kr32_adapter.h"
#endif

namespace fs = std::filesystem;
namespace pm = krdbg::project;
namespace host = krdbg::host;

namespace {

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

// The test tree writes into the build directory: CI and the developer sandbox
// both guarantee it is writable, and each test removes what it made.
fs::path test_work_root() {
#if defined(KRDBG_TEST_TEMP_DIR)
    return fs::path(KRDBG_TEST_TEMP_DIR);
#else
    return fs::temp_directory_path();
#endif
}

struct TempDir {
    fs::path path;

    TempDir() {
        static unsigned counter = 0;
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path = test_work_root() / ("krdbg-project-builder-" +
                                   std::to_string(stamp) + "-" +
                                   std::to_string(counter++));
        std::error_code code;
        fs::create_directories(path, code);
        CHECK(!code);
    }
    ~TempDir() {
        std::error_code code;
        fs::remove_all(path, code);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] std::string text() const { return path.generic_string(); }
    [[nodiscard]] std::string child(std::string_view relative) const {
        return (path / fs::path(std::string(relative))).generic_string();
    }
    void write(std::string_view relative, std::string_view content) const {
        const fs::path file = path / fs::path(std::string(relative));
        std::error_code code;
        fs::create_directories(file.parent_path(), code);
        std::ofstream output(file, std::ios::binary);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
};

// One fake installed toolchain: the paths and sysroot files the plan resolves.
// Plan tests never execute these files, so their content is irrelevant; the
// sysroot layout is the real one each target's automatic runtime reads.
host::ToolchainPaths write_fake_toolchain(const TempDir& temp) {
    host::ToolchainPaths paths;
    paths.prefix = temp.path / "toolchain";
    paths.krc = paths.prefix / "bin" / "krc";
    paths.krld = paths.prefix / "bin" / "krld";
    paths.sysroot = paths.prefix / "share" / "krc" / "sysroot";

    temp.write("toolchain/bin/krc", "fake krc\n");
    temp.write("toolchain/bin/krld", "fake krld\n");
    for (const char* name : {"crt0.s", "fileio.s", "eh.s", "libkrcrt.kro"}) {
        temp.write(std::string("toolchain/share/krc/sysroot/kr32/lib/") + name,
                   "");
    }
    for (const char* name :
         {"crt0.s", "syscalls.s", "eh.s", "libc.c", "display.c"}) {
        temp.write(std::string("toolchain/share/krc/sysroot/kr216/lib/") + name,
                   "");
    }
    temp.write("toolchain/share/krc/sysroot/kr232/lib/crt0.s", "");
    temp.write("toolchain/share/krc/sysroot/kr232/lib/cons_user.kro", "");
    temp.write("toolchain/share/krc/sysroot/kr232/lib/syscall6.kro", "");
    for (const char* name : {"libc_full.c", "fileio_full.s", "eh.s"}) {
        temp.write(std::string("toolchain/share/krc/sysroot/kr232/lib/"
                               "debug-runtime/") +
                       name,
                   "");
    }
    return paths;
}

pm::ProjectLocation fake_location(const TempDir& temp) {
    pm::ProjectLocation location;
    location.root = temp.text();
    location.file = temp.child("project.krproj");
    return location;
}

pm::Project simple_project() {
    pm::Project project;
    project.name = "demo";
    project.sources = {"main.c", "util.c"};
    project.targets["kr32"] = pm::TargetProfile{};
    return project;
}

const host::ProjectCommand* command_of_kind(
    const host::ProjectBuildPlan& plan, std::string_view kind) {
    for (const host::ProjectCommand& command : plan.commands) {
        if (command.kind == kind) {
            return &command;
        }
    }
    return nullptr;
}

std::vector<const host::ProjectCommand*> commands_of_kind(
    const host::ProjectBuildPlan& plan, std::string_view kind) {
    std::vector<const host::ProjectCommand*> commands;
    for (const host::ProjectCommand& command : plan.commands) {
        if (command.kind == kind) {
            commands.push_back(&command);
        }
    }
    return commands;
}

bool has_token(const std::vector<std::string>& argv, std::string_view token) {
    return std::find(argv.begin(), argv.end(), std::string(token)) !=
           argv.end();
}

std::size_t index_of(const std::vector<std::string>& argv,
                     std::string_view token) {
    const auto found =
        std::find(argv.begin(), argv.end(), std::string(token));
    return found == argv.end()
               ? std::string::npos
               : static_cast<std::size_t>(found - argv.begin());
}

std::set<std::string> artifact_paths(const host::ProjectBuildPlan& plan) {
    std::set<std::string> paths;
    for (const host::ProjectArtifact& artifact : plan.artifacts) {
        paths.insert(artifact.path);
    }
    return paths;
}

std::string read_text(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

bool write_project_document(const TempDir& temp, std::string_view json) {
    temp.write("project.krproj", json);
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Planning: units, artifact layout and target isolation
// ---------------------------------------------------------------------------

KRDBG_TEST(project_plan_orders_units_and_writes_target_isolated_artifacts) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    project.targets["kr216"] = pm::TargetProfile{};
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildPlan kr32 = builder.plan(project, location, options);
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    // The manifest order is the link order: main first, then util.
    CHECK(kr32.units == std::vector<std::string>({"main.c", "util.c"}));
    CHECK(kr32.build_directory ==
          temp.path / ".krdbg" / "build" / "kr32" / "debug");
    CHECK(kr32.image ==
          temp.path / ".krdbg" / "build" / "kr32" / "debug" / "demo.kr32");
    CHECK(kr32.map == kr32.image.generic_string() + ".map");
    CHECK(kr32.artifacts.size() == 6U);  // 2 objects + 2 listings + image + map
    const auto compiles = commands_of_kind(kr32, "compile");
    CHECK_EQ(compiles.size(), 2U);
    if (compiles.size() == 2U) {
        CHECK_EQ(compiles[0]->unit, std::string("main.c"));
        CHECK_EQ(compiles[1]->unit, std::string("util.c"));
        CHECK(has_token(compiles[0]->argv, "--target=kr32"));
        CHECK(has_token(compiles[0]->argv,
                        (temp.path / ".krdbg" / "build" / "kr32" / "debug" /
                         "obj" / "main.kro")
                            .generic_string()));
        CHECK(has_token(compiles[0]->argv,
                        "--listing=" +
                            (temp.path / ".krdbg" / "build" / "kr32" /
                             "debug" / "obj" / "main.lst")
                                .generic_string()));
    }
    const host::ProjectCommand* link = command_of_kind(kr32, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        // The runtime comes first and the manifest order is preserved after it.
        const std::size_t main_object = index_of(
            link->argv,
            (temp.path / ".krdbg" / "build" / "kr32" / "debug" / "obj" /
             "main.kro")
                .generic_string());
        const std::size_t util_object = index_of(
            link->argv,
            (temp.path / ".krdbg" / "build" / "kr32" / "debug" / "obj" /
             "util.kro")
                .generic_string());
        CHECK(main_object != std::string::npos);
        CHECK(util_object != std::string::npos);
        if (main_object != std::string::npos &&
            util_object != std::string::npos) {
            CHECK(main_object < util_object);
        }
        CHECK(has_token(link->argv, "--map=" + kr32.map.generic_string()));
    }

    options.target = "kr216";
    const host::ProjectBuildPlan kr216 = builder.plan(project, location, options);
    CHECK(kr216.ok);
    if (!kr216.ok) {
        return;
    }
    CHECK(kr216.build_directory ==
          temp.path / ".krdbg" / "build" / "kr216" / "debug");
    CHECK(kr216.image ==
          temp.path / ".krdbg" / "build" / "kr216" / "debug" / "demo.kr216");
    // No artifact path may be shared by two targets.
    const std::set<std::string> kr32_paths = artifact_paths(kr32);
    for (const std::string& path : artifact_paths(kr216)) {
        CHECK(kr32_paths.count(path) == 0U);
    }
    CHECK(kr32.image != kr216.image);
}

KRDBG_TEST(project_plan_passes_profile_flags_and_resolves_project_paths) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    pm::TargetProfile& profile = project.targets["kr32"];
    profile.optimization = "-O1";
    profile.defines = {"FEATURE=1", "DEBUG"};
    profile.include_paths = {"include", "include/generated"};
    profile.entry = "start";
    profile.base = "0x200";
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildPlan plan = builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), 2U);
    if (compiles.size() == 2U) {
        const std::vector<std::string>& argv = compiles[0]->argv;
        CHECK(has_token(argv, "--target=kr32"));
        CHECK(has_token(argv, "--sysroot=" + paths.sysroot.generic_string()));
        CHECK(has_token(argv, "-O1"));
        CHECK(has_token(argv, "-DFEATURE=1"));
        CHECK(has_token(argv, "-DDEBUG"));
        CHECK(has_token(argv, "-I" + temp.child("include")));
        CHECK(has_token(argv, "-I" + temp.child("include/generated")));
        CHECK(has_token(argv, "-c"));
        CHECK(has_token(argv, temp.child("main.c")));
    }
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv, "--target=kr32"));
        CHECK(has_token(link->argv, "--entry=start"));
        CHECK(has_token(link->argv, "--base=0x200"));
        CHECK(has_token(link->argv,
                        "--source-root=" + temp.text()));
    }
}

// ---------------------------------------------------------------------------
// Planning: automatic and manual runtime selection
// ---------------------------------------------------------------------------

KRDBG_TEST(project_plan_selects_the_target_runtime) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    project.targets["kr216"] = pm::TargetProfile{};
    project.targets["kr232"] = pm::TargetProfile{};
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildPlan kr32 = builder.plan(project, location, options);
    CHECK(kr32.ok);
    if (kr32.ok) {
        const std::string lib = paths.sysroot.generic_string();
        CHECK(kr32.runtime_inputs ==
              std::vector<std::string>({
                  lib + "/kr32/lib/crt0.s",
                  lib + "/kr32/lib/fileio.s",
                  lib + "/kr32/lib/eh.s",
              }));
        CHECK(kr32.library_inputs ==
              std::vector<std::string>({lib + "/kr32/lib/libkrcrt.kro"}));
        // kr32 assembles its runtime in krld: only the two user units compile.
        CHECK_EQ(commands_of_kind(kr32, "compile").size(), 2U);
    }

    options.target = "kr216";
    const host::ProjectBuildPlan kr216 = builder.plan(project, location, options);
    CHECK(kr216.ok);
    if (kr216.ok) {
        // The five staged runtime sources compile before the user units.
        const auto compiles = commands_of_kind(kr216, "compile");
        CHECK_EQ(compiles.size(), 7U);
        if (compiles.size() == 7U) {
            CHECK_EQ(compiles[0]->unit, std::string("runtime/crt0.s"));
            CHECK_EQ(compiles[1]->unit, std::string("runtime/syscalls.s"));
            CHECK_EQ(compiles[2]->unit, std::string("runtime/eh.s"));
            CHECK_EQ(compiles[3]->unit, std::string("runtime/libc.c"));
            CHECK_EQ(compiles[4]->unit, std::string("runtime/display.c"));
            CHECK_EQ(compiles[5]->unit, std::string("main.c"));
        }
        CHECK_EQ(kr216.runtime_inputs.size(), 5U);
        CHECK(kr216.library_inputs.empty());
        for (const std::string& input : kr216.runtime_inputs) {
            CHECK(input.find(kr216.build_directory.generic_string()) == 0U);
        }
        // krc assembles a `.s` source without writing a listing, so the plan
        // claims none for the assembly runtime units.
        for (const host::ProjectArtifact& artifact : kr216.artifacts) {
            if (artifact.unit == "runtime/crt0.s" ||
                artifact.unit == "runtime/syscalls.s" ||
                artifact.unit == "runtime/eh.s") {
                CHECK(artifact.kind != "listing");
            }
        }
    }

    options.target = "kr232";
    const host::ProjectBuildPlan kr232 = builder.plan(project, location, options);
    CHECK(kr232.ok);
    if (kr232.ok) {
        const std::string lib = paths.sysroot.generic_string();
        // The startup is compiled; the runtime inputs are its object.
        CHECK_EQ(kr232.runtime_inputs.size(), 1U);
        if (!kr232.runtime_inputs.empty()) {
            CHECK(kr232.runtime_inputs.front().find(
                      kr232.build_directory.generic_string()) == 0U);
        }
        // The installed packages are the automatic libraries, in stable order.
        CHECK(kr232.library_inputs ==
              std::vector<std::string>({lib + "/kr232/lib/cons_user.kro",
                                        lib + "/kr232/lib/syscall6.kro"}));
        const auto compiles = commands_of_kind(kr232, "compile");
        CHECK_EQ(compiles.size(), 3U);  // startup + two user units
        if (compiles.size() == 3U) {
            CHECK_EQ(compiles[0]->unit, std::string("runtime/crt0.s"));
        }
    }
}

KRDBG_TEST(project_plan_uses_manual_runtime_and_libraries) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    pm::TargetProfile& profile = project.targets["kr32"];
    profile.runtime = pm::AutoMode::Manual;
    profile.runtime_units = {"runtime/start.kro"};
    profile.libraries = pm::AutoMode::Manual;
    profile.library_objects = {"lib/extra.kro"};
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildPlan plan = builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK(plan.runtime_inputs ==
          std::vector<std::string>({temp.child("runtime/start.kro")}));
    CHECK(plan.library_inputs ==
          std::vector<std::string>({temp.child("lib/extra.kro")}));
    // Manual runtime objects are link inputs, not something this build compiles.
    for (const host::ProjectCommand* command :
         commands_of_kind(plan, "compile")) {
        CHECK_EQ(command->unit, std::string("main.c"));
        break;
    }
    CHECK_EQ(commands_of_kind(plan, "compile").size(), 2U);
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv, temp.child("runtime/start.kro")));
        CHECK(has_token(link->argv, temp.child("lib/extra.kro")));
        CHECK(!has_token(link->argv,
                         paths.sysroot.generic_string() +
                             "/kr32/lib/libkrcrt.kro"));
    }

    // A manual runtime still takes the automatic libraries: the two controls are
    // independent in the schema.
    profile.libraries = pm::AutoMode::Auto;
    profile.library_objects.clear();
    const host::ProjectBuildPlan auto_libraries =
        builder.plan(project, location, options);
    CHECK(auto_libraries.ok);
    if (auto_libraries.ok) {
        CHECK(auto_libraries.library_inputs ==
              std::vector<std::string>({paths.sysroot.generic_string() +
                                        "/kr32/lib/libkrcrt.kro"}));
    }
}

KRDBG_TEST(project_plan_passes_far_calls_to_every_kr232_compile) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    project.targets["kr232"] = pm::TargetProfile{};
    project.targets["kr232"].far_calls = true;
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr232";
    const host::ProjectBuildPlan plan = builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    // The startup and every user unit carry the wide-call flag.
    for (const host::ProjectCommand* command :
         commands_of_kind(plan, "compile")) {
        CHECK(has_token(command->argv, "--far-calls"));
    }
}

// ---------------------------------------------------------------------------
// Planning: external command argv and trust
// ---------------------------------------------------------------------------

KRDBG_TEST(project_plan_expands_external_command_placeholders_without_a_shell) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    pm::ExternalBuild build;
    build.command = {"cmake",
                     "-DKRC=<krc>",
                     "-DKRLD=<krld>",
                     "-DSYSROOT=<sysroot>",
                     "-P",
                     "build.cmake"};
    build.image = "build/stng.kr32";
    project.build = build;
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildPlan plan = builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK(plan.external);
    CHECK(plan.requires_confirmation);
    CHECK_EQ(plan.commands.size(), 1U);
    const host::ProjectCommand& command = plan.commands.front();
    CHECK_EQ(command.kind, std::string("external"));
    CHECK_EQ(command.argv.size(), 6U);
    if (command.argv.size() == 6U) {
        CHECK_EQ(command.argv[0], std::string("cmake"));
        CHECK_EQ(command.argv[1], "-DKRC=" + paths.krc.generic_string());
        CHECK_EQ(command.argv[2], "-DKRLD=" + paths.krld.generic_string());
        CHECK_EQ(command.argv[3],
                 "-DSYSROOT=" + paths.sysroot.generic_string());
        CHECK_EQ(command.argv[5], std::string("build.cmake"));
        // Every placeholder was expanded: no '<' survives the argv array.
        for (const std::string& argument : command.argv) {
            CHECK(argument.find('<') == std::string::npos);
        }
    }
    CHECK(plan.image == temp.path / "build" / "stng.kr32");

    options.external_command_confirmed = true;
    const host::ProjectBuildPlan confirmed =
        builder.plan(project, location, options);
    CHECK(confirmed.ok);
    CHECK(!confirmed.requires_confirmation);

    // An unknown placeholder is rejected at plan time.
    pm::ExternalBuild bad = build;
    bad.command = {"cmake", "-DX=<root>"};
    project.build = bad;
    const host::ProjectBuildPlan rejected =
        builder.plan(project, location, options);
    CHECK(!rejected.ok);
    CHECK(rejected.diagnostics.contains(pm::DiagnosticCode::UnknownPlaceholder));
}

KRDBG_TEST(project_build_refuses_an_unconfirmed_external_command) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    pm::ExternalBuild build;
    // A command that would create a marker; the refusal must leave it absent.
    build.command = {"cmake", "-E", "touch", "ran.txt"};
    build.image = "ran.kr32";
    project.build = build;
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildResult result =
        builder.build(project, location, options);
    CHECK(!result.ok);
    CHECK(result.error.find("not confirmed") != std::string::npos);
    CHECK(result.commands.empty());  // nothing was started
    std::error_code code;
    CHECK(!fs::exists(temp.path / "ran.txt", code));
}

KRDBG_TEST(project_plan_can_force_the_native_path_over_the_external_build) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    pm::ExternalBuild build;
    build.command = {"cmake", "-P", "build.cmake"};
    build.image = "build/app.kr32";
    project.build = build;
    const pm::ProjectLocation location = fake_location(temp);

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectBuildPlan external = builder.plan(
        project, location, options, host::ProjectBuildMode::External);
    CHECK(external.ok);
    CHECK(external.external);
    const host::ProjectBuildPlan native = builder.plan(
        project, location, options, host::ProjectBuildMode::Native);
    CHECK(native.ok);
    CHECK(!native.external);
    // Auto prefers the document's command, as the plan's phase-1 acceptance
    // path does.
    const host::ProjectBuildPlan automatic = builder.plan(project, location, options);
    CHECK(automatic.ok);
    CHECK(automatic.external);
}

// ---------------------------------------------------------------------------
// Discovery
// ---------------------------------------------------------------------------

KRDBG_TEST(project_load_discovers_a_folder_a_file_and_the_working_directory) {
    TempDir temp;
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "discovered",
  "sources": ["main.c"],
  "targets": {"kr32": {}}
})json");
    const host::ProjectLoad folder = host::load_project(temp.text());
    CHECK(folder.ok);
    if (folder.ok) {
        CHECK_EQ(folder.location.root, temp.text());
        CHECK_EQ(folder.location.file, temp.child("project.krproj"));
        CHECK_EQ(folder.project.name, std::string("discovered"));
    }
    const host::ProjectLoad file =
        host::load_project(temp.child("project.krproj"));
    CHECK(file.ok);
    if (file.ok) {
        CHECK_EQ(file.location.root, temp.text());
    }
    // An empty request discovers the project in the working directory.
    const host::ProjectLoad directory =
        host::load_project("", fs::path(temp.text()));
    CHECK(directory.ok);
    if (directory.ok) {
        CHECK_EQ(directory.location.root, temp.text());
    }
}

KRDBG_TEST(project_load_reports_a_folder_without_a_project_file) {
    TempDir temp;
    host::ProjectLoad missing = host::load_project(temp.text());
    CHECK(!missing.ok);
    CHECK(missing.diagnostics.contains(
        pm::DiagnosticCode::ProjectFileNotFound));
    // With a project file present, the builder resolves the target's image
    // without a toolchain: this is the load-only path the CLI's `--project`
    // without `--build` takes.
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "load-only",
  "sources": ["main.c"],
  "targets": {"kr32": {}}
})json");
    const host::ProjectBuildOptions options = [] {
        host::ProjectBuildOptions value;
        value.target = "kr32";
        return value;
    }();
    const host::ProjectLoad loaded = host::load_project("", fs::path(temp.text()));
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    const std::string image = pm::resolve_relative_path(
        loaded.location.root,
        pm::resolve_output(loaded.project, options.target,
                           loaded.location.root));
    CHECK_EQ(image, temp.child(".krdbg/build/kr32/debug/load-only.kr32"));
}

// ---------------------------------------------------------------------------
// Executed builds (need an installed toolchain, as the other host rows do)
// ---------------------------------------------------------------------------

namespace {

std::optional<host::ToolchainPaths> installed_toolchain() {
    const std::string prefix = environment_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return std::nullopt;
    }
    host::ToolchainPaths paths;
    std::string error;
    if (!host::discover_toolchain(prefix, paths, error)) {
        return std::nullopt;
    }
    return paths;
}

void write_multi_unit_project(const TempDir& temp) {
    temp.write("main.c",
               "int util(void);\n"
               "int main(void) { return util(); }\n");
    temp.write("util.c", "int util(void) { return 7; }\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "multi",
  "sources": ["main.c", "util.c"],
  "targets": {
    "kr32": {},
    "kr216": {},
    "kr232": {}
  }
})json");
}

host::ProjectBuildOptions build_options_for(std::string_view target,
                                            std::string_view root) {
    host::ProjectBuildOptions options;
    options.target = std::string(target);
    options.source_root = std::string(root);
    return options;
}

} // namespace

KRDBG_TEST(project_builder_compiles_and_links_multiple_units) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;  // no installed prefix in this configure
    }
    TempDir temp;
    write_multi_unit_project(temp);
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult built =
        builder.build(temp.text(), build_options_for("kr32", temp.text()));
    CHECK(built.ok);
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    // Every declared artifact exists; the image and the map are non-empty.
    for (const host::ProjectArtifact& artifact : built.artifacts) {
        std::error_code code;
        CHECK(fs::exists(artifact.path, code));
        CHECK(!code);
        if (artifact.kind == "image" || artifact.kind == "map") {
            CHECK(fs::file_size(artifact.path, code) > 0U);
            CHECK(!code);
        }
    }
    std::error_code image_code;
    CHECK(fs::file_size(built.image, image_code) > 0U);
    CHECK(!image_code);
    // The build ran one compile per unit and one link, in plan order.    CHECK_EQ(built.commands.size(), 3U);
    if (built.commands.size() == 3U) {
        CHECK(has_token(built.commands[0], "-c"));
        CHECK(has_token(built.commands[0], temp.child("main.c")));
        CHECK(has_token(built.commands[1], temp.child("util.c")));
    }
#if defined(KRDBG_HAVE_KR32)
    // The produced image loads through the ordinary adapter path: a project
    // build is not a different kind of artifact.
    krdbg::kr32adapter::LoadedProgram loaded;
    krdbg::kr32adapter::Options adapter_options;
    adapter_options.source_roots = {temp.text()};
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(built.image.string(),
                                              adapter_options, loaded, error));
    CHECK(loaded.info.has_value());
    if (loaded.info.has_value()) {
        bool saw_main = false;
        for (const krdbg::SourceFile& source : loaded.info->sources) {
            saw_main = saw_main || source.path.find("main.c") != std::string::npos;
        }
        CHECK(saw_main);
    }
#endif
}

KRDBG_TEST(project_builder_keeps_target_artifacts_isolated) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp);
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult kr32 =
        builder.build(temp.text(), build_options_for("kr32", temp.text()));
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    const std::string kr32_bytes = read_text(kr32.image);
    const host::ProjectBuildResult kr216 =
        builder.build(temp.text(), build_options_for("kr216", temp.text()));
    CHECK(kr216.ok);
    if (!kr216.ok) {
        return;
    }
    // Same source tree, two machines: different artifact directories, different
    // images, and the second build leaves the first image byte-identical.
    CHECK(kr32.image != kr216.image);
    CHECK(kr32.plan.build_directory != kr216.plan.build_directory);
    std::error_code code;
    CHECK(fs::exists(kr216.image, code));
    CHECK(!code);
    CHECK_EQ(read_text(kr32.image), kr32_bytes);
    CHECK(kr32.image.extension() == ".kr32");
    CHECK(kr216.image.extension() == ".kr216");
    CHECK(fs::exists(temp.path / ".krdbg" / "build" / "kr32" / "debug" /
                         "obj" / "main.kro",
                     code));
    CHECK(fs::exists(temp.path / ".krdbg" / "build" / "kr216" / "debug" /
                         "obj" / "main.kro",
                     code));
    // The third machine: the kr232 automatic runtime compiles the startup and
    // links the installed packages, into its own directory.
    const host::ProjectBuildResult kr232 =
        builder.build(temp.text(), build_options_for("kr232", temp.text()));
    CHECK(kr232.ok);
    if (kr232.ok) {
        CHECK(kr232.image.extension() == ".kr232");
        CHECK(fs::exists(kr232.image, code));
        CHECK(!code);
        CHECK(kr232.plan.build_directory ==
              temp.path / ".krdbg" / "build" / "kr232" / "debug");
        CHECK_EQ(read_text(kr32.image), kr32_bytes);
    }
}

KRDBG_TEST(project_builder_runs_a_confirmed_external_command_with_placeholders) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c", "int main(void) { return 0; }\n");
    // The recipe is the shape the plan specifies for startrekng: an argv array
    // with the toolchain placeholders, run with the project root as the working
    // directory. Here it compiles and links one image through krc/krld.
    temp.write("build.cmake", R"cmake(
file(MAKE_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build")
execute_process(
    COMMAND "${KRC}" -c --target=kr32 --sysroot=${SYSROOT} ${LEVEL}
            "${CMAKE_CURRENT_LIST_DIR}/main.c"
            -o "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/main.kro"
    RESULT_VARIABLE compiled)
if(NOT compiled EQUAL 0)
    message(FATAL_ERROR "krc failed")
endif()
execute_process(
    COMMAND "${KRLD}" --target=kr32
            "${SYSROOT}/kr32/lib/crt0.s" "${SYSROOT}/kr32/lib/fileio.s"
            "${SYSROOT}/kr32/lib/eh.s" "${SYSROOT}/kr32/lib/libkrcrt.kro"
            "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/main.kro"
            -o "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/external.kr32"
    RESULT_VARIABLE linked)
if(NOT linked EQUAL 0)
    message(FATAL_ERROR "krld failed")
endif()
)cmake");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "external",
  "sources": [],
  "targets": {"kr32": {}},
  "build": {
    "kind": "external",
    "command": ["cmake", "-DKRC=<krc>", "-DKRLD=<krld>",
                "-DSYSROOT=<sysroot>", "-DLEVEL=-O2", "-P", "build.cmake"],
    "image": ".krdbg/build/external.kr32"
  }
})json");
    const host::ProjectBuilder builder(*toolchain);
    host::ProjectBuildOptions options = build_options_for("kr32", temp.text());
    options.external_command_confirmed = true;
    const host::ProjectBuildResult built = builder.build(
        temp.text(), options, host::ProjectBuildMode::External);
    CHECK(built.ok);
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    CHECK_EQ(built.commands.size(), 1U);
    if (!built.commands.empty()) {
        const std::vector<std::string>& argv = built.commands.front();
        // The program word is resolved on PATH but the recorded command keeps
        // the argv the document named, with placeholders expanded.
        CHECK_EQ(argv.front(), std::string("cmake"));
        CHECK(has_token(argv, "-DKRC=" + toolchain->krc.generic_string()));
        CHECK(has_token(argv, "-DKRLD=" + toolchain->krld.generic_string()));
        CHECK(has_token(argv, "-DSYSROOT=" + toolchain->sysroot.generic_string()));
        for (const std::string& argument : argv) {
            CHECK(argument.find('<') == std::string::npos);
        }
    }
    CHECK(fs::exists(built.image));
    CHECK(built.image == temp.path / ".krdbg" / "build" / "external.kr32");
#if defined(KRDBG_HAVE_KR32)
    krdbg::kr32adapter::LoadedProgram loaded;
    krdbg::kr32adapter::Options adapter_options;
    adapter_options.source_roots = {temp.text()};
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(built.image.string(),
                                              adapter_options, loaded, error));
#endif
}

// ---------------------------------------------------------------------------
// The startrekng pilot project (docs/project-manager-plan.md §7)
// ---------------------------------------------------------------------------
//
// The checked-in `vm/kr232/examples/stng/project.krproj` is the phase-1 pilot:
// the eleven shared program units, the kr232 target and the external build.cmake
// command. These rows prove the manifest the tree ships is the one the plan
// describes and that the model/build engine accept the same source list for the
// other target profiles without touching the example sources. The executed
// pilot row (a real build, image load and multi-unit breakpoints) lives in
// test_kr232_scenarios.cpp where the kr232 adapter is linked.

namespace {

// The merged tree's examples folder. KRDBG_SOURCE_ROOT is the debugger
// directory, so the repository root is its parent; a component-only checkout
// has no vm/ folder and the pilot rows report why they did nothing.
fs::path stng_project_root() {
    return fs::path(KRDBG_SOURCE_ROOT).parent_path() / "vm" / "kr232" /
           "examples" / "stng";
}

bool have_stng_project() {
    std::error_code code;
    return fs::is_directory(stng_project_root(), code) && !code;
}

// build.cmake's link order for the eleven program translation units.
std::vector<std::string> stng_units() {
    return {"device.cpp",       "galaxy.cpp",  "game.cpp",
            "klingon.cpp",      "kr232_display.cpp", "kr232_input.cpp",
            "library_computer.cpp", "main.cpp", "quadrant.cpp",
            "random.cpp",       "ship.cpp"};
}

} // namespace

KRDBG_TEST(project_stng_manifest_describes_the_shared_source_tree) {
    if (!have_stng_project()) {
        return;
    }
    const fs::path root = stng_project_root();
    // Discovery from the folder and from the project file agree on the root.
    const host::ProjectLoad folder = host::load_project(root.generic_string());
    CHECK(folder.ok);
    if (!folder.ok) {
        return;
    }
    const host::ProjectLoad file = host::load_project(
        (root / "project.krproj").generic_string());
    CHECK(file.ok);
    if (file.ok) {
        CHECK_EQ(file.location.root, folder.location.root);
    }
    CHECK_EQ(folder.project.name, std::string("startrekng"));
    CHECK(folder.project.sources == stng_units());
    CHECK_EQ(folder.project.targets.size(), 1U);
    CHECK(folder.project.targets.count("kr232") == 1U);
    const auto profile = folder.project.targets.find("kr232");
    if (profile != folder.project.targets.end()) {
        CHECK_EQ(profile->second.optimization, std::string("-O2"));
        CHECK(profile->second.far_calls);
        CHECK_EQ(profile->second.entry, std::string("_start"));
        CHECK_EQ(profile->second.base, std::string("0x200"));
        CHECK_EQ(profile->second.output, std::string("build/stng.kr232"));
    }
    CHECK(folder.project.build.has_value());
    if (folder.project.build.has_value()) {
        CHECK_EQ(folder.project.build->kind, std::string("external"));
        CHECK_EQ(folder.project.build->image, std::string("build/stng.kr232"));
        CHECK(folder.project.build->command.size() >= 2U);
        if (!folder.project.build->command.empty()) {
            CHECK_EQ(folder.project.build->command.front(), std::string("cmake"));
            CHECK_EQ(folder.project.build->command.back(),
                     std::string("build.cmake"));
        }
    }
    CHECK(!pm::validate_project(folder.project, folder.location.root)
               .has_errors());
    // The target's declared artifact is the image path the recipe writes, so a
    // load-only open and the build agree about one file.
    CHECK_EQ(pm::resolve_output(folder.project, "kr232", folder.location.root),
             std::string("build/stng.kr232"));
}

KRDBG_TEST(project_stng_external_build_plans_before_trust) {
    if (!have_stng_project()) {
        return;
    }
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    const host::ProjectLoad loaded =
        host::load_project(stng_project_root().generic_string());
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    host::ProjectBuildOptions options;
    options.target = "kr232";
    const host::ProjectBuildPlan plan =
        builder.plan(loaded.project, loaded.location, options);
    CHECK(plan.ok);
    CHECK(plan.external);
    CHECK(plan.requires_confirmation);
    CHECK_EQ(plan.commands.size(), 1U);
    if (!plan.commands.empty()) {
        const std::vector<std::string>& argv = plan.commands.front().argv;
        CHECK_EQ(argv.front(), std::string("cmake"));
        // Every placeholder expands from the resolved toolchain and no '<'
        // survives: the command is an argv array, never a shell line.
        CHECK(has_token(argv, "-DKRC=" + paths.krc.generic_string()));
        CHECK(has_token(argv, "-DKRLD=" + paths.krld.generic_string()));
        CHECK(has_token(argv, "-DSYSROOT=" + paths.sysroot.generic_string()));
        CHECK(has_token(argv, "-DLEVEL=-O2"));
        CHECK_EQ(argv.at(argv.size() - 2), std::string("-P"));
        CHECK_EQ(argv.back(), std::string("build.cmake"));
        for (const std::string& argument : argv) {
            CHECK(argument.find('<') == std::string::npos);
        }
    }
    // The artifact is project-relative and stays inside the stng folder, so a
    // moved or copied project still describes its own output.
    CHECK(plan.image == fs::path(loaded.location.root) / "build" /
                             "stng.kr232");
    // The command is not run until the caller confirms it.
    const host::ProjectBuildResult refused =
        builder.build(loaded.project, loaded.location, options);
    CHECK(!refused.ok);
    CHECK(refused.error.find("not confirmed") != std::string::npos);
    CHECK(refused.commands.empty());
    // A confirmed plan drops the confirmation requirement.
    options.external_command_confirmed = true;
    const host::ProjectBuildPlan confirmed =
        builder.plan(loaded.project, loaded.location, options);
    CHECK(confirmed.ok);
    CHECK(!confirmed.requires_confirmation);
}

KRDBG_TEST(project_stng_source_list_is_accepted_for_every_target_profile) {
    if (!have_stng_project()) {
        return;
    }
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    const host::ProjectLoad loaded =
        host::load_project(stng_project_root().generic_string());
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    // The same shared list, enabled for the other two target profiles the schema
    // accepts: validation stays clean and the native plan resolves all eleven
    // units in manifest order, without touching the example sources.
    pm::Project project = loaded.project;
    project.targets["kr32"] = pm::default_target_profile("kr32");
    project.targets["kr216"] = pm::default_target_profile("kr216");
    CHECK(!pm::validate_project(project, loaded.location.root).has_errors());
    for (const char* target : {"kr32", "kr216"}) {
        host::ProjectBuildOptions options;
        options.target = target;
        const host::ProjectBuildPlan plan = builder.plan(
            project, loaded.location, options, host::ProjectBuildMode::Native);
        CHECK(plan.ok);
        if (plan.ok) {
            CHECK(plan.units == stng_units());
        }
    }
    // A target override that repeats a shared source is refused, not silently
    // compiled or linked twice.
    project.targets["kr216"].sources.add = {"main.cpp"};
    CHECK(pm::validate_project(project, loaded.location.root)
              .contains(pm::DiagnosticCode::Conflict));
}
