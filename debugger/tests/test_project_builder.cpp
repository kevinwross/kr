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
#include <utility>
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
    for (const char* name : {"crt0.s", "fileio.s", "eh.s", "display.kro", "display_call.s", "libkrcrt.kro"}) {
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

    // GC defaults on for kr216 (its runtime is per-function sections) and stays
    // off for kr32; kr216's link command carries the flag.
    const host::ProjectCommand* kr32_link = command_of_kind(kr32, "link");
    CHECK(kr32_link != nullptr);
    if (kr32_link != nullptr) {
        CHECK(!has_token(kr32_link->argv, "--gc-sections"));
    }
    const host::ProjectCommand* kr216_link = command_of_kind(kr216, "link");
    CHECK(kr216_link != nullptr);
    if (kr216_link != nullptr) {
        CHECK(has_token(kr216_link->argv, "--gc-sections"));
    }
}

KRDBG_TEST(project_plan_gc_sections_defaults_on_for_kr216_and_kr232_with_opt_out) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project();
    project.targets["kr216"] = pm::TargetProfile{};
    project.targets["kr232"] = pm::TargetProfile{};
    const pm::ProjectLocation location = fake_location(temp);

    const auto link_has_gc = [&builder, &project, &location](
                                 const std::string& target,
                                 std::optional<bool> gc_sections) {
        host::ProjectBuildOptions options;
        options.target = target;
        options.gc_sections = gc_sections;
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(plan.ok);
        const host::ProjectCommand* link = command_of_kind(plan, "link");
        if (link == nullptr) {
            return false;
        }
        return has_token(link->argv, "--gc-sections");
    };
    CHECK(link_has_gc("kr216", std::nullopt));
    CHECK(!link_has_gc("kr216", false));
    CHECK(link_has_gc("kr216", true));
    CHECK(link_has_gc("kr232", std::nullopt));
    CHECK(!link_has_gc("kr232", false));
    CHECK(link_has_gc("kr232", true));
    CHECK(!link_has_gc("kr32", std::nullopt));
    CHECK(link_has_gc("kr32", true));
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
                  lib + "/kr32/lib/display.kro",
                  lib + "/kr32/lib/display_call.s",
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

// The cache entry for one project-relative unit, or nullptr.
const host::ProjectCacheUnit* cached_unit(const host::ProjectBuildResult& result,
                                          std::string_view unit) {
    for (const host::ProjectCacheUnit& entry : result.cache.entries) {
        if (entry.unit == unit) {
            return &entry;
        }
    }
    return nullptr;
}

void overwrite_file(const fs::path& file, std::string_view bytes) {
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void append_file(const fs::path& file, std::string_view bytes) {
    std::ofstream output(file, std::ios::binary | std::ios::app);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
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
        bool saw_util = false;
        for (const krdbg::SourceFile& source : loaded.info->sources) {
            // Project-relative debug paths must resolve to real files under the
            // project root, not merely keep their relative spelling.
            if (source.path.find("main.c") != std::string::npos ||
                source.path.find("util.c") != std::string::npos) {
                CHECK(fs::path(source.path).is_absolute());
                CHECK(fs::exists(source.path));
            }
            saw_main = saw_main || source.path.find("main.c") != std::string::npos;
            saw_util = saw_util || source.path.find("util.c") != std::string::npos;
        }
        CHECK(saw_main);
        CHECK(saw_util);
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

// A kr232 program that needs the staged full runtime still links when the
// profile leaves far_calls at its default: the retry must recompile crt0 (and
// the units) with wide calls, not just reuse the narrow startup object.
KRDBG_TEST(project_builder_kr232_full_runtime_retry_recompiles_crt0_wide) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "extern char *strcpy(char *destination, const char *source);\n"
               "static char buffer[32];\n"
               "int main(void) { strcpy(buffer, \"startrek\"); return buffer[0]; }\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "runtime-retry",
  "sources": ["main.c"],
  "targets": { "kr232": { "runtime": "auto", "libraries": "auto" } }
})json");
    const host::ProjectBuilder builder(*toolchain);
    host::ProjectBuildOptions options =
        build_options_for("kr232", temp.text());
    std::vector<std::string> progress;
    options.progress = [&progress](std::string_view line) {
        progress.emplace_back(line);
    };
    const host::ProjectBuildResult built =
        builder.build(temp.text(), options);
    CHECK(built.ok);
    CHECK(!progress.empty());
    CHECK(std::any_of(progress.begin(), progress.end(),
                      [](const std::string& line) {
                          return line.find("krc") != std::string::npos;
                      }));
    CHECK(std::any_of(progress.begin(), progress.end(),
                      [](const std::string& line) {
                          return line.find("krld") != std::string::npos;
                      }));
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    std::error_code code;
    CHECK(fs::exists(built.image, code));
    CHECK(!code);
    CHECK(fs::file_size(built.image, code) > 0U);
    CHECK(!code);
    // The package-runtime probe is an internal fallback. A successful
    // full-runtime link must not leave its undefined-symbol failure in the
    // log the Build tab presents as the result.
    CHECK(built.log.find("undefined symbol") == std::string::npos);

    // The retry links inherit the plan's default GC choice and the staged
    // far-call package copies; before this was fixed the retry silently linked
    // without --gc-sections and with the narrow packages.
    bool saw_link = false;
    bool all_links_gc = true;
    bool saw_far = false;
    for (const std::vector<std::string>& command : built.commands) {
        if (command.empty() ||
            command.front().find("krld") == std::string::npos) {
            continue;
        }
        saw_link = true;
        all_links_gc =
            all_links_gc && has_token(command, "--gc-sections");
        for (const std::string& argument : command) {
            saw_far = saw_far ||
                      (argument.find("debug-runtime") != std::string::npos &&
                       argument.find("far") != std::string::npos);
        }
    }
    CHECK(saw_link);
    CHECK(all_links_gc);
    CHECK(saw_far);
}

// A putchar-only project needs fileio_full.s, not libc_full.c: the retry must
// try fileio alone first and leave the full runtime out of the image.
KRDBG_TEST(project_builder_kr232_putchar_uses_fileio_only_retry) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "int putchar(int ch);\n"
               "int main(void) { putchar('A'); return 7; }\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "putchar-retry",
  "sources": ["main.c"],
  "targets": { "kr232": { "runtime": "auto", "libraries": "auto" } }
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for("kr232", temp.text());
    const host::ProjectBuildResult built =
        builder.build(temp.text(), options);
    CHECK(built.ok);
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    std::error_code code;
    CHECK(fs::exists(built.image, code));
    CHECK(!code);
    CHECK(fs::exists(built.plan.build_directory / "runtime" /
                         "debug-fileio_full.kro",
                     code));
    CHECK(!code);
    CHECK(!fs::exists(built.plan.build_directory / "runtime" /
                          "debug-libc_full.kro",
                      code));
    CHECK(!code);
    // The failed package probe and the fileio-only retry are internal; the
    // visible log must not carry the probe's unresolved-symbol failure.
    CHECK(built.log.find("undefined symbol") == std::string::npos);
    bool saw_libc = false;
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_libc = saw_libc || argument.find("libc_full") != std::string::npos;
        }
    }
    CHECK(!saw_libc);
    CHECK(built.cache.manifest_discarded);
}

KRDBG_TEST(project_builder_kr232_full_runtime_retry_honours_gc_opt_out) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "extern char *strcpy(char *destination, const char *source);\n"
               "static char buffer[32];\n"
               "int main(void) { strcpy(buffer, \"startrek\"); return buffer[0]; }\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "runtime-retry-opt-out",
  "sources": ["main.c"],
  "targets": { "kr232": { "runtime": "auto", "libraries": "auto" } }
})json");
    const host::ProjectBuilder builder(*toolchain);
    host::ProjectBuildOptions options = build_options_for("kr232", temp.text());
    options.gc_sections = false;
    const host::ProjectBuildResult built = builder.build(temp.text(), options);
    CHECK(built.ok);
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    std::error_code code;
    CHECK(fs::exists(built.image, code));
    CHECK(!code);
    CHECK(built.log.find("undefined symbol") == std::string::npos);
    bool saw_link = false;
    bool saw_gc = false;
    bool saw_far = false;
    for (const std::vector<std::string>& command : built.commands) {
        if (command.empty() ||
            command.front().find("krld") == std::string::npos) {
            continue;
        }
        saw_link = true;
        saw_gc = saw_gc || has_token(command, "--gc-sections");
        for (const std::string& argument : command) {
            saw_far = saw_far ||
                      (argument.find("debug-runtime") != std::string::npos &&
                       argument.find("far") != std::string::npos);
        }
    }
    CHECK(saw_link);
    CHECK(!saw_gc);
    CHECK(saw_far);
}

KRDBG_TEST(project_builder_kr232_full_fallback_requires_far_packages) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir missing;
    std::error_code code;
    fs::create_directories(missing.path / "sysroot" / "kr232" / "lib" /
                               "debug-runtime",
                           code);
    CHECK(!code);
    for (const char* relative :
         {"kr232/lib/crt0.s", "kr232/lib/debug-runtime/fileio_full.s"}) {
        std::error_code copy_error;
        fs::copy_file(toolchain->sysroot / relative,
                      missing.path / "sysroot" / relative,
                      fs::copy_options::overwrite_existing, copy_error);
        CHECK(!copy_error);
    }
    host::ToolchainPaths paths = *toolchain;
    paths.sysroot = missing.path / "sysroot";
    const auto write_project = [&](TempDir& temp, const std::string& source_name,
                                   const std::string& source) {
        temp.write(source_name, source);
        write_project_document(
            temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "far-required",
  "sources": ["main.c"],
  "targets": { "kr232": { "runtime": "auto", "libraries": "auto" } }
})json");
    };
    write_project(missing, "main.c",
                  "extern void *malloc(unsigned int);\n"
                  "int main(void) { return malloc(4) == 0; }\n");
    const host::ProjectBuilder builder(paths);
    const host::ProjectBuildResult failed = builder.build(
        missing.text(), build_options_for("kr232", missing.text()));
    CHECK(!failed.ok);
    CHECK(failed.error.find("toolchain prefix") != std::string::npos);
    CHECK(failed.error.find("far") != std::string::npos);
    CHECK(failed.error.find("debug-runtime") != std::string::npos);
    CHECK(failed.error.find("refresh the toolchain prefix") != std::string::npos);

    // A fileio-only program keeps the narrow-first retry and needs no far
    // packages, because it never reaches the full-runtime fallback.
    TempDir fileio;
    write_project(fileio, "main.c",
                  "int putchar(int ch);\n"
                  "int main(void) { return putchar('x') == 0; }\n");
    const host::ProjectBuildResult loaded = builder.build(
        fileio.text(), build_options_for("kr232", fileio.text()));
    CHECK(loaded.ok);
    if (loaded.ok) {
        bool saw_fileio = false;
        bool saw_libc = false;
        for (const std::vector<std::string>& command : loaded.commands) {
            for (const std::string& argument : command) {
                saw_fileio =
                    saw_fileio || argument.find("fileio_full") != std::string::npos;
                saw_libc = saw_libc || argument.find("libc_full") != std::string::npos;
            }
        }
        CHECK(saw_fileio);
        CHECK(!saw_libc);
    }
}

KRDBG_TEST(project_builder_kr216_gc_opt_out_is_executed) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c", "int main(void) { return 0; }\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "kr216-gc-opt-out",
  "sources": ["main.c"],
  "targets": { "kr216": {} }
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options = build_options_for("kr216", temp.text());
    const host::ProjectBuildResult defaulted = builder.build(temp.text(), options);
    CHECK(defaulted.ok);
    if (!defaulted.ok) {
        return;
    }
    const auto link_has_gc = [](const host::ProjectBuildResult& result) {
        bool saw_link = false;
        bool saw_gc = false;
        for (const std::vector<std::string>& command : result.commands) {
            if (command.empty() ||
                command.front().find("krld") == std::string::npos) {
                continue;
            }
            saw_link = true;
            saw_gc = saw_gc || has_token(command, "--gc-sections");
        }
        return saw_link && saw_gc;
    };
    CHECK(link_has_gc(defaulted));
    std::error_code size_error;
    const auto default_size =
        fs::file_size(defaulted.image, size_error);
    CHECK(!size_error);

    host::ProjectBuildOptions opted_out = options;
    opted_out.gc_sections = false;
    const host::ProjectBuildResult no_gc = builder.build(temp.text(), opted_out);
    CHECK(no_gc.ok);
    if (!no_gc.ok) {
        return;
    }
    bool saw_link = false;
    bool saw_gc = false;
    for (const std::vector<std::string>& command : no_gc.commands) {
        if (command.empty() ||
            command.front().find("krld") == std::string::npos) {
            continue;
        }
        saw_link = true;
        saw_gc = saw_gc || has_token(command, "--gc-sections");
    }
    CHECK(saw_link);
    CHECK(!saw_gc);
    size_error.clear();
    const auto no_gc_size = fs::file_size(no_gc.image, size_error);
    CHECK(!size_error);
    CHECK(no_gc_size > default_size);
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
// Object cache and clean (docs/project-manager-plan.md §6.2)
// ---------------------------------------------------------------------------
//
// The executed rows need the installed toolchain; like the other host rows they
// return early without KRDBG_KRC_PREFIX and the root gate still passes. The key
// coverage and clean rows need no toolchain.

namespace {

// One keyed compile per planned unit, in plan order, as (unit, key). Sorted so a
// comparison does not depend on the plan's compile order.
std::vector<std::pair<std::string, std::string>> sorted_cache_keys(
    const host::ProjectBuildResult& result) {
    std::vector<std::pair<std::string, std::string>> keys;
    for (const host::ProjectCacheUnit& entry : result.cache.entries) {
        keys.emplace_back(entry.unit, entry.key);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

// KRDBG_CACHE_TIMING=1 prints the cold/warm wall times measured by the cache hit
// test. The gate never sets it; it exists so the performance evidence can be
// re-measured rather than quoted from memory.
bool cache_timing_enabled() {
    const std::string value = environment_value("KRDBG_CACHE_TIMING");
    return !value.empty();
}

long long elapsed_milliseconds(std::chrono::steady_clock::time_point start,
                                std::chrono::steady_clock::time_point end) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
        .count();
}

} // namespace

KRDBG_TEST(project_builder_cache_reuses_unchanged_objects) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;  // no installed prefix in this configure
    }
    TempDir temp;
    write_multi_unit_project(temp);
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for("kr32", temp.text());

    const auto cold_start = std::chrono::steady_clock::now();
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    const auto cold_end = std::chrono::steady_clock::now();
    CHECK(cold.ok);
    if (!cold.ok) {
        CHECK_EQ(cold.error, std::string{});
        return;
    }
    // A cold build has no manifest: every compile runs and every key is recorded.
    CHECK(cold.cache.enabled);
    CHECK(!cold.cache.manifest_found);
    CHECK(!cold.cache.manifest_valid);
    CHECK(!cold.cache.corrupt);
    CHECK(!cold.cache.invalidated);
    CHECK_EQ(cold.cache.units, 2U);
    CHECK_EQ(cold.cache.reused, 0U);
    CHECK_EQ(cold.cache.compiled, 2U);
    CHECK_EQ(cold.commands.size(), 3U);  // two compiles and the link
    CHECK_EQ(cold.cache.entries.size(), 2U);
    const fs::path manifest =
        cold.plan.build_directory / "cache" / "objects.txt";
    CHECK_EQ(cold.cache.manifest, manifest.generic_string());
    std::error_code code;
    CHECK(fs::is_regular_file(manifest, code));
    CHECK(!code);
    for (const host::ProjectCacheUnit& entry : cold.cache.entries) {
        CHECK(!entry.reused);
        CHECK_EQ(entry.key.size(), 32U);
        CHECK(fs::is_regular_file(entry.object, code));
        CHECK(!code);
    }
    const std::string cold_keys = [&] {
        std::string text;
        for (const auto& [unit, key] : sorted_cache_keys(cold)) {
            text += unit + "=" + key + ";";
        }
        return text;
    }();
    CHECK(!cold_keys.empty());
    const std::string cold_image = read_text(cold.image);

    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    const auto warm_end = std::chrono::steady_clock::now();
    CHECK(warm.ok);
    if (!warm.ok) {
        return;
    }
    if (cache_timing_enabled()) {
        std::cout << "[ cache timing ] cold build "
                  << elapsed_milliseconds(cold_start, cold_end)
                  << " ms (2 compiles + link), warm build "
                  << elapsed_milliseconds(cold_end, warm_end)
                  << " ms (link only)\n";
    }
    // A warm build reuses every unchanged object: only the link runs.
    CHECK(warm.cache.manifest_found);
    CHECK(warm.cache.manifest_valid);
    CHECK(!warm.cache.corrupt);
    CHECK(!warm.cache.invalidated);
    CHECK_EQ(warm.cache.reused, 2U);
    CHECK_EQ(warm.cache.compiled, 0U);
    CHECK_EQ(warm.commands.size(), 1U);
    if (!warm.commands.empty()) {
        CHECK_EQ(warm.commands.front().front(),
                 toolchain->krld.generic_string());
        CHECK(has_token(warm.commands.front(), "--target=kr32"));
    }
    for (const host::ProjectCacheUnit& entry : warm.cache.entries) {
        CHECK(entry.reused);
    }
    const std::string warm_keys = [&] {
        std::string text;
        for (const auto& [unit, key] : sorted_cache_keys(warm)) {
            text += unit + "=" + key + ";";
        }
        return text;
    }();
    CHECK_EQ(warm_keys, cold_keys);
    // The image is byte-identical: the objects the link consumed did not change.
    CHECK_EQ(read_text(warm.image), cold_image);

    // A forced rebuild ignores the manifest and runs every compile; it drops the
    // stale manifest rather than leaving one that describes other bytes.
    host::ProjectBuildOptions forced = options;
    forced.cache = false;
    const host::ProjectBuildResult rebuilt = builder.build(temp.text(), forced);
    CHECK(rebuilt.ok);
    if (rebuilt.ok) {
        CHECK(!rebuilt.cache.enabled);
        CHECK_EQ(rebuilt.commands.size(), 3U);
        std::error_code exists_code;
        CHECK(!fs::exists(manifest, exists_code));
        CHECK(!exists_code);
    }
}

KRDBG_TEST(project_builder_cache_invalidates_changed_source_and_flags) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp);
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for("kr32", temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const host::ProjectCacheUnit* cold_main = cached_unit(cold, "main.c");
    const host::ProjectCacheUnit* cold_util = cached_unit(cold, "util.c");
    CHECK(cold_main != nullptr);
    CHECK(cold_util != nullptr);
    if (cold_main == nullptr || cold_util == nullptr) {
        return;
    }
    const std::string main_key = cold_main->key;
    const std::string util_key = cold_util->key;

    // A changed source recompiles only that unit: the other object is reused.
    temp.write("main.c",
               "int util(void);\n"
               "int main(void) { return util() + 1; }\n");
    const host::ProjectBuildResult source_changed =
        builder.build(temp.text(), options);
    CHECK(source_changed.ok);
    if (!source_changed.ok) {
        return;
    }
    CHECK(source_changed.cache.manifest_found);
    CHECK(source_changed.cache.manifest_valid);
    CHECK(!source_changed.cache.corrupt);
    CHECK(source_changed.cache.invalidated);
    CHECK_EQ(source_changed.cache.reused, 1U);
    CHECK_EQ(source_changed.cache.compiled, 1U);
    CHECK_EQ(source_changed.commands.size(), 2U);  // one compile and the link
    const host::ProjectCacheUnit* changed_main =
        cached_unit(source_changed, "main.c");
    const host::ProjectCacheUnit* changed_util =
        cached_unit(source_changed, "util.c");
    CHECK(changed_main != nullptr);
    CHECK(changed_util != nullptr);
    if (changed_main != nullptr && changed_util != nullptr) {
        CHECK(!changed_main->reused);
        CHECK(changed_util->reused);
        CHECK(changed_main->key != main_key);
        CHECK_EQ(changed_util->key, util_key);
    }

    // A changed define reaches every compile, so every key changes.
    const host::ProjectLoad loaded = host::load_project(temp.text());
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    pm::Project project = loaded.project;
    project.targets["kr32"].defines = {"FEATURE=1"};
    const host::ProjectBuildResult defines_changed =
        builder.build(project, loaded.location, options);
    CHECK(defines_changed.ok);
    if (defines_changed.ok) {
        CHECK(defines_changed.cache.invalidated);
        CHECK(!defines_changed.cache.corrupt);
        CHECK_EQ(defines_changed.cache.reused, 0U);
        CHECK_EQ(defines_changed.cache.compiled, 2U);
    }

    // A changed optimization does the same.
    project.targets["kr32"].defines.clear();
    project.targets["kr32"].optimization = "-O1";
    const host::ProjectBuildResult level_changed =
        builder.build(project, loaded.location, options);
    CHECK(level_changed.ok);
    if (level_changed.ok) {
        CHECK(level_changed.cache.invalidated);
        CHECK_EQ(level_changed.cache.reused, 0U);
        CHECK_EQ(level_changed.cache.compiled, 2U);
    }

    // Back to the recorded -O2 build with the original source: the manifest from
    // the -O1 build does not match, so the next -O2 build is cold again; the one
    // after it is a hit.
    project.targets["kr32"].optimization = "-O2";
    temp.write("main.c",
               "int util(void);\n"
               "int main(void) { return util(); }\n");
    const host::ProjectBuildResult rebuilt =
        builder.build(project, loaded.location, options);
    CHECK(rebuilt.ok);
    if (rebuilt.ok) {
        CHECK_EQ(rebuilt.cache.reused, 0U);
        CHECK_EQ(rebuilt.cache.compiled, 2U);
    }
    const host::ProjectBuildResult hit =
        builder.build(project, loaded.location, options);
    CHECK(hit.ok);
    if (hit.ok) {
        CHECK_EQ(hit.cache.reused, 2U);
        CHECK_EQ(hit.commands.size(), 1U);
    }
}

KRDBG_TEST(project_builder_cache_invalidates_changed_include_content) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "#include \"value.h\"\n"
               "int util(void);\n"
               "int main(void) { return util() + VALUE; }\n");
    temp.write("util.c", "int util(void) { return 7; }\n");
    temp.write("include/value.h", "#define VALUE 1\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "with-include",
  "sources": ["main.c", "util.c"],
  "targets": {"kr32": {"include_paths": ["include"]}}
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for("kr32", temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK_EQ(warm.cache.reused, 2U);
    }
    // The key covers the include path's contents, so a changed header is a cache
    // miss even though neither source file changed.
    temp.write("include/value.h", "#define VALUE 2\n");
    const host::ProjectBuildResult header_changed =
        builder.build(temp.text(), options);
    CHECK(header_changed.ok);
    if (header_changed.ok) {
        CHECK(header_changed.cache.invalidated);
        CHECK(!header_changed.cache.corrupt);
        CHECK_EQ(header_changed.cache.reused, 0U);
        CHECK_EQ(header_changed.cache.compiled, 2U);
    }
}

KRDBG_TEST(project_builder_cache_falls_back_on_corrupt_objects_and_manifest) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp);
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for("kr32", temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const host::ProjectCacheUnit* main_unit = cached_unit(cold, "main.c");
    CHECK(main_unit != nullptr);
    if (main_unit == nullptr) {
        return;
    }
    const fs::path main_object = main_unit->object;
    const fs::path manifest = cold.cache.manifest;

    // A garbage object is corruption: the whole cache is discarded and every unit
    // is recompiled, which restores a valid manifest for the next build.
    overwrite_file(main_object, "this is not a KRO object");
    const host::ProjectBuildResult garbage = builder.build(temp.text(), options);
    CHECK(garbage.ok);
    if (!garbage.ok) {
        return;
    }
    CHECK(garbage.cache.corrupt);
    CHECK(garbage.cache.manifest_found);
    CHECK(garbage.cache.invalidated);
    CHECK_EQ(garbage.cache.reused, 0U);
    CHECK_EQ(garbage.cache.compiled, 2U);
    CHECK_EQ(garbage.commands.size(), 3U);  // full rebuild
    std::error_code code;
    CHECK(fs::file_size(main_object, code) > 15U);
    CHECK(!code);
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK(!warm.cache.corrupt);
        CHECK_EQ(warm.cache.reused, 2U);
    }

    // An empty object is corruption too.
    overwrite_file(main_object, "");
    const host::ProjectBuildResult empty = builder.build(temp.text(), options);
    CHECK(empty.ok);
    if (empty.ok) {
        CHECK(empty.cache.corrupt);
        CHECK_EQ(empty.cache.reused, 0U);
        CHECK_EQ(empty.cache.compiled, 2U);
    }

    // A missing object is corruption.
    fs::remove(main_object, code);
    CHECK(!code);
    const host::ProjectBuildResult missing = builder.build(temp.text(), options);
    CHECK(missing.ok);
    if (missing.ok) {
        CHECK(missing.cache.corrupt);
        CHECK_EQ(missing.cache.reused, 0U);
        CHECK_EQ(missing.cache.compiled, 2U);
    }

    // A malformed extra line makes the manifest untrustworthy.
    append_file(manifest, "this line is not a record\n");
    const host::ProjectBuildResult malformed = builder.build(temp.text(), options);
    CHECK(malformed.ok);
    if (malformed.ok) {
        CHECK(malformed.cache.corrupt);
        CHECK(!malformed.cache.manifest_valid);
        CHECK_EQ(malformed.cache.reused, 0U);
        CHECK_EQ(malformed.cache.compiled, 2U);
    }

    // So does a wrong header, and the build rewrites a good manifest afterwards.
    overwrite_file(manifest, "not the object cache format\n");
    const host::ProjectBuildResult header = builder.build(temp.text(), options);
    CHECK(header.ok);
    if (header.ok) {
        CHECK(header.cache.corrupt);
        CHECK_EQ(header.cache.reused, 0U);
        CHECK_EQ(header.cache.compiled, 2U);
    }
    const host::ProjectBuildResult recovered = builder.build(temp.text(), options);
    CHECK(recovered.ok);
    if (recovered.ok) {
        CHECK(recovered.cache.manifest_valid);
        CHECK(!recovered.cache.corrupt);
        CHECK_EQ(recovered.cache.reused, 2U);
    }
}

KRDBG_TEST(project_builder_cache_invalidates_on_toolchain_identity) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp);
    // A private sysroot copy: its identity is part of every key, so touching any
    // installed file invalidates the cache even when no compile input changed.
    const fs::path sysroot_copy = temp.path / "sysroot-copy";
    std::error_code copy_code;
    fs::copy(toolchain->sysroot, sysroot_copy,
             fs::copy_options::recursive, copy_code);
    CHECK(!copy_code);
    if (copy_code) {
        return;
    }
    host::ToolchainPaths copied = *toolchain;
    copied.sysroot = sysroot_copy;
    const host::ProjectBuilder builder(copied);
    const host::ProjectBuildOptions options =
        build_options_for("kr32", temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const std::string cold_image = read_text(cold.image);
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK_EQ(warm.cache.reused, 2U);
    }
    // Change a file the kr32 link does not consume. The sysroot tree identity
    // changes, so the conservative key changes and every unit recompiles.
    temp.write("sysroot-copy/kr216/lib/libc.c", "/* changed */\n");
    const host::ProjectBuildResult changed = builder.build(temp.text(), options);
    CHECK(changed.ok);
    if (!changed.ok) {
        return;
    }
    CHECK(changed.cache.invalidated);
    CHECK(!changed.cache.corrupt);
    CHECK_EQ(changed.cache.reused, 0U);
    CHECK_EQ(changed.cache.compiled, 2U);
    CHECK_EQ(read_text(changed.image), cold_image);
    const host::ProjectBuildResult settled =
        builder.build(temp.text(), options);
    CHECK(settled.ok);
    if (settled.ok) {
        CHECK_EQ(settled.cache.reused, 2U);
    }
}

KRDBG_TEST(project_builder_cache_discards_after_kr232_full_runtime_retry) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "void* malloc(unsigned long size);\n"
               "int main(void) { void* p = malloc(16); return p ? 0 : 1; }\n");
    write_project_document(
        temp, R"json({
  "format": "krproj",
  "version": 1,
  "name": "retry",
  "sources": ["main.c"],
  "targets": {"kr232": {}}
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for("kr232", temp.text());
    const host::ProjectBuildResult first = builder.build(temp.text(), options);
    CHECK(first.ok);
    if (!first.ok) {
        return;
    }
    const fs::path manifest = first.plan.build_directory / "cache" /
                              "objects.txt";
    std::error_code code;
    // The package-only link leaves malloc unresolved, so the build retried with
    // the staged full runtime. That retry recompiled the planned unit with wide
    // calls, so the manifest it had written describes the wrong bytes and must be
    // gone: the next build is a full rebuild, never a stale-object link.
    CHECK(first.cache.manifest_discarded);
    CHECK(!fs::exists(manifest, code));
    CHECK(!code);
    CHECK(fs::is_regular_file(
        first.plan.build_directory / "runtime" / "debug-libc_full.kro", code));
    CHECK(!code);

    const host::ProjectBuildResult second = builder.build(temp.text(), options);
    CHECK(second.ok);
    if (!second.ok) {
        return;
    }
    CHECK(second.cache.manifest_discarded);
    CHECK_EQ(second.cache.reused, 0U);
    CHECK_EQ(second.cache.compiled, second.cache.units);
    CHECK(!fs::exists(manifest, code));
    CHECK(!code);
}

KRDBG_TEST(project_builder_cache_artifact_layout_is_target_scoped) {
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
    const fs::path kr32_directory =
        temp.path / ".krdbg" / "build" / "kr32" / "debug";
    CHECK_EQ(kr32.plan.build_directory, kr32_directory);
    std::error_code code;
    for (const char* name : {"obj/main.kro", "obj/main.lst", "obj/util.kro",
                             "obj/util.lst", "cache/objects.txt"}) {
        CHECK(fs::is_regular_file(kr32_directory / fs::path(name), code));
        CHECK(!code);
    }
    CHECK(fs::is_directory(kr32_directory / "runtime", code));
    CHECK(!code);
    CHECK_EQ(kr32.image, kr32_directory / "multi.kr32");
    CHECK_EQ(kr32.plan.map, kr32.image.generic_string() + ".map");
    CHECK(fs::is_regular_file(kr32.image, code));
    CHECK(!code);
    // Every manifest record names an object inside this target/config directory.
    const std::string manifest_text = read_text(kr32_directory / "cache" /
                                                "objects.txt");
    CHECK(manifest_text.rfind("krdbg-object-cache-1", 0) == 0U);
    std::size_t line_start = manifest_text.find('\n');
    CHECK(line_start != std::string::npos);
    const auto record_count = [&] {
        std::size_t count = 0;
        std::size_t position = line_start == std::string::npos ? 0 : line_start + 1;
        while (position < manifest_text.size()) {
            const std::size_t end = manifest_text.find('\n', position);
            const std::string line =
                manifest_text.substr(position, end == std::string::npos
                                                  ? std::string::npos
                                                  : end - position);
            if (!line.empty()) {
                const std::size_t first_tab = line.find('\t');
                const std::size_t second_tab =
                    first_tab == std::string::npos
                        ? std::string::npos
                        : line.find('\t', first_tab + 1);
                if (first_tab != std::string::npos &&
                    second_tab != std::string::npos) {
                    ++count;
                    const std::string object =
                        line.substr(first_tab + 1, second_tab - first_tab - 1);
                    CHECK(object.rfind("obj/", 0) == 0U);
                    CHECK(fs::is_regular_file(kr32_directory / fs::path(object),
                                              code));
                    CHECK(!code);
                }
            }
            if (end == std::string::npos) {
                break;
            }
            position = end + 1;
        }
        return count;
    }();
    CHECK_EQ(record_count, 2U);

    // The other target has its own directory and manifest; building it does not
    // invalidate the kr32 manifest, so a later kr32 build is still a full hit.
    const host::ProjectBuildResult kr216 =
        builder.build(temp.text(), build_options_for("kr216", temp.text()));
    CHECK(kr216.ok);
    if (kr216.ok) {
        CHECK(kr216.plan.build_directory ==
              temp.path / ".krdbg" / "build" / "kr216" / "debug");
        CHECK(fs::is_regular_file(kr216.plan.build_directory / "cache" /
                                      "objects.txt",
                                  code));
        CHECK(!code);
        CHECK(kr216.plan.build_directory != kr32.plan.build_directory);
    }
    const host::ProjectBuildResult again =
        builder.build(temp.text(), build_options_for("kr32", temp.text()));
    CHECK(again.ok);
    if (again.ok) {
        CHECK_EQ(again.cache.reused, 2U);
        CHECK_EQ(again.cache.compiled, 0U);
    }
}

KRDBG_TEST(project_object_cache_key_covers_every_input) {
    host::ProjectObjectCacheKey base;
    base.target = "kr32";
    base.config = "debug";
    base.compile_argv = {"krc",      "--target=kr32", "-O2", "-DFEATURE=1",
                         "-Iinclude", "-c",          "main.c", "-o",
                         "main.kro"};
    base.source_digest = std::string(32, 'a');
    base.include_digest = std::string(32, 'b');
    base.runtime_digest = std::string(32, 'c');
    base.toolchain_digest = std::string(32, 'd');
    const std::string expected = host::project_object_cache_key(base);
    CHECK_EQ(expected.size(), 32U);
    CHECK_EQ(host::project_object_cache_key(base), expected);  // deterministic

    const auto changed_key = [&](const auto& mutate) {
        host::ProjectObjectCacheKey changed = base;
        mutate(changed);
        return host::project_object_cache_key(changed);
    };
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.target = "kr216";
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.config = "release";
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.compile_argv[2] = "-O1";  // optimization
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.compile_argv[3] = "-DFEATURE=2";  // define
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.compile_argv[4] = "-Igenerated";  // include path
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.compile_argv[6] = "other.c";  // source path
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.compile_argv.push_back("--far-calls");  // compiler flag
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.source_digest = std::string(32, '0');
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.include_digest = std::string(32, '0');
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.runtime_digest = std::string(32, '0');
          }) != expected);
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              key.toolchain_digest = std::string(32, '0');
          }) != expected);
    // Fields are length-prefixed: moving the same text between fields changes the
    // key, so two inputs can never truncate into one another.
    CHECK(changed_key([](host::ProjectObjectCacheKey& key) {
              std::swap(key.source_digest, key.runtime_digest);
          }) != expected);
}

KRDBG_TEST(project_builder_clean_removes_only_the_target_config_directory) {
    TempDir temp;
    write_multi_unit_project(temp);
    // Clean is a filesystem action: no toolchain is discovered or needed.
    const host::ProjectBuilder builder(host::ToolchainPaths{});
    const pm::ProjectLocation location = fake_location(temp);
    pm::Project project = simple_project();
    project.targets["kr216"] = pm::TargetProfile{};
    const fs::path build = temp.path / ".krdbg" / "build";
    temp.write(".krdbg/build/kr32/debug/obj/main.kro", "object");
    temp.write(".krdbg/build/kr32/debug/cache/objects.txt", "manifest");
    temp.write(".krdbg/build/kr32/debug/multi.kr32", "image");
    temp.write(".krdbg/build/kr32/release/keep.txt", "other config");
    temp.write(".krdbg/build/kr216/debug/keep.txt", "other target");
    temp.write(".krdbg/build/keep.txt", "build root");

    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectCleanResult cleaned =
        builder.clean(project, location, options);
    CHECK(cleaned.ok);
    CHECK(cleaned.removed);
    CHECK_EQ(cleaned.error, std::string{});
    CHECK_EQ(cleaned.build_directory, build / "kr32" / "debug");
    std::error_code code;
    CHECK(!fs::exists(build / "kr32" / "debug", code));
    CHECK(!code);
    // Nothing else was touched: other configs, other targets, the build root, the
    // sources and the project file all survive.
    for (const char* survivor :
         {".krdbg/build/kr32/release/keep.txt", ".krdbg/build/kr216/debug/keep.txt",
          ".krdbg/build/keep.txt", "main.c", "util.c", "project.krproj"}) {
        CHECK(fs::is_regular_file(temp.path / fs::path(survivor), code));
        CHECK(!code);
    }
    CHECK(fs::is_directory(temp.path / ".krdbg" / "build" / "kr32", code));
    CHECK(!code);

    // A second clean of the same target is a successful no-op.
    const host::ProjectCleanResult again =
        builder.clean(project, location, options);
    CHECK(again.ok);
    CHECK(!again.removed);
    // A different config is a different directory and can be cleaned on its own.
    options.config = "release";
    const host::ProjectCleanResult release =
        builder.clean(project, location, options);
    CHECK(release.ok);
    CHECK(release.removed);
    CHECK(!fs::exists(build / "kr32" / "release", code));
    CHECK(!code);
    CHECK(fs::is_regular_file(build / "kr216" / "debug" / "keep.txt", code));
    CHECK(!code);

    // Unknown targets and unsafe configs are refused, not resolved into paths.
    options.config = "debug";
    options.target = "kr16";
    const host::ProjectCleanResult unknown =
        builder.clean(project, location, options);
    CHECK(!unknown.ok);
    CHECK(unknown.error.find("unknown target") != std::string::npos);
    options.target = "kr32";
    options.config = "../escape";
    const host::ProjectCleanResult unsafe =
        builder.clean(project, location, options);
    CHECK(!unsafe.ok);
    CHECK(unsafe.error.find("config") != std::string::npos);
    CHECK(fs::is_directory(build / "kr216" / "debug", code));
    CHECK(!code);

    // The string overload discovers the project file and cleans the same row.
    options.config = "debug";
    const host::ProjectCleanResult from_path =
        builder.clean(temp.text(), options);
    CHECK(from_path.ok);
    CHECK(!from_path.removed);  // the first clean already removed it
    CHECK_EQ(from_path.build_directory, build / "kr32" / "debug");
}

KRDBG_TEST(project_builder_clean_refuses_a_build_root_outside_the_project) {
    TempDir temp;
    write_multi_unit_project(temp);
    const host::ProjectBuilder builder(host::ToolchainPaths{});
    const pm::ProjectLocation location = fake_location(temp);
    pm::Project project = simple_project();
    project.build_root = "../team-project-cache-escape";
    host::ProjectBuildOptions options;
    options.target = "kr32";
    const host::ProjectCleanResult refused =
        builder.clean(project, location, options);
    CHECK(!refused.ok);
    CHECK(refused.error.find("outside the project root") != std::string::npos);
    // The escaping directory was never created or removed.
    std::error_code code;
    CHECK(!fs::exists(temp.path.parent_path() / "team-project-cache-escape",
                      code));
    CHECK(!code);
    CHECK(fs::is_regular_file(temp.path / "main.c", code));
    CHECK(!code);
}

// ---------------------------------------------------------------------------
// The startrekng pilot project (docs/project-manager-plan.md §7)
// ---------------------------------------------------------------------------
//
// The checked-in `vm/kr232/examples/stng/project.krproj` is the phase-1 pilot and
// the phase-4C native-parity project: the eleven shared program units, the kr232
// target profile that describes build.cmake's recipe natively (far-calls, entry
// _start, base 0x200, automatic runtime and libraries) and the external
// build.cmake command for the phase-1 pilot. These rows prove the manifest the
// tree ships is the one the plan describes and that the model/build engine accept
// the same source list for the other target profiles without touching the example
// sources. The executed rows (a real build, image load and multi-unit
// breakpoints, native and external) live in test_kr232_scenarios.cpp where the
// kr232 adapter is linked.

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
    // The committed project carries the native kr232 target and the added kr32
    // target for the shared KR32 experiment; both must load and validate.
    CHECK_EQ(folder.project.targets.size(), 2U);
    CHECK(folder.project.targets.count("kr232") == 1U);
    CHECK(folder.project.targets.count("kr32") == 1U);
    const auto profile = folder.project.targets.find("kr232");
    if (profile != folder.project.targets.end()) {
        CHECK_EQ(profile->second.optimization, std::string("-O2"));
        CHECK(profile->second.far_calls);
        CHECK_EQ(profile->second.entry, std::string("_start"));
        CHECK_EQ(profile->second.base, std::string("0x200"));
        CHECK_EQ(profile->second.output,
                 std::string(".krdbg/build/kr232/debug/stng.kr232"));
        // The native recipe build.cmake follows: the standard runtime and the
        // installed packages, not a manual list.
        CHECK(profile->second.runtime == pm::AutoMode::Auto);
        CHECK(profile->second.libraries == pm::AutoMode::Auto);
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
    // The target's declared artifact is the image the native build writes under
    // the build root; the external pilot's image is a separate path on the build
    // section, so the two build paths never overwrite each other.
    CHECK_EQ(pm::resolve_output(folder.project, "kr232", folder.location.root),
             std::string(".krdbg/build/kr232/debug/stng.kr232"));
    CHECK_EQ(folder.project.build->image, std::string("build/stng.kr232"));
    CHECK(pm::resolve_output(folder.project, "kr232", folder.location.root) !=
          folder.project.build->image);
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

KRDBG_TEST(project_stng_native_plan_follows_the_build_cmake_recipe) {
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
    // Native mode ignores the document's external command: this is the path the
    // project manager's BUILD action takes.
    const host::ProjectBuildPlan plan = builder.plan(
        loaded.project, loaded.location, options, host::ProjectBuildMode::Native);
    CHECK(plan.ok);
    if (!plan.ok) {
        CHECK_EQ(plan.error, std::string{});
        return;
    }
    CHECK(!plan.external);
    CHECK(!plan.requires_confirmation);
    CHECK_EQ(plan.target, std::string("kr232"));
    // The eleven program units in build.cmake's link order, plus the one crt0
    // runtime compile the automatic kr232 runtime adds (the staged full runtime is
    // a link-time fallback, not part of the plan).
    CHECK(plan.units == stng_units());
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), stng_units().size() + 1U);
    // Every compile is the build.cmake recipe: the target sysroot, and --far-calls
    // because game.cpp's text is beyond the 16-bit branch range.
    for (const host::ProjectCommand* compile : compiles) {
        CHECK(has_token(compile->argv, "--target=kr232"));
        CHECK(has_token(compile->argv, "--sysroot=" + paths.sysroot.generic_string()));
        CHECK(has_token(compile->argv, "--far-calls"));
    }
    // The runtime group is the compiled startup; the library group is the
    // installed packages the automatic kr232 runtime links.
    CHECK_EQ(plan.runtime_inputs.size(), 1U);
    if (plan.runtime_inputs.size() == 1U) {
        CHECK(plan.runtime_inputs.front().find("runtime-crt0.kro") !=
              std::string::npos);
    }
    CHECK(!plan.library_inputs.empty());
    // The image is the target's declared artifact under the build root, isolated
    // from the external pilot's `build/stng.kr232`.
    CHECK_EQ(plan.image,
             fs::path(loaded.location.root) / ".krdbg" / "build" / "kr232" /
                 "debug" / "stng.kr232");
    CHECK_EQ(plan.build_directory,
             fs::path(loaded.location.root) / ".krdbg" / "build" / "kr232" /
                 "debug");
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv, "--target=kr232"));
        CHECK(has_token(link->argv, "--entry=_start"));
        CHECK(has_token(link->argv, "--base=0x200"));
        CHECK(has_token(link->argv,
                        "--source-root=" + loaded.location.root));
    }
    // The document's external command is still planned by the external mode: the
    // phase-1 pilot remains available beside the native path.
    const host::ProjectBuildPlan external =
        builder.plan(loaded.project, loaded.location, options,
                     host::ProjectBuildMode::External);
    CHECK(external.ok);
    CHECK(external.external);
    CHECK(external.image == fs::path(loaded.location.root) / "build" /
                               "stng.kr232");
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
