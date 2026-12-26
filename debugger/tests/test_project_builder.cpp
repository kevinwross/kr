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
#include "krdbg/target_catalog.h"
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

// A fake installed toolchain: the executable paths plus the share/krc layout the
// builder reads. The files are never executed by plan tests; the catalog assets
// are staged where the installed catalog expects them.
host::ToolchainPaths write_fake_toolchain(const TempDir& temp) {
    host::ToolchainPaths paths;
    paths.prefix = temp.path / "toolchain";
    paths.krc = paths.prefix / "bin" / "krc";
    paths.krld = paths.prefix / "bin" / "krld";
    paths.sysroot = paths.prefix / "share" / "krc" / "sysroot";
    temp.write("toolchain/bin/krc", "fake krc\n");
    temp.write("toolchain/bin/krld", "fake krld\n");
    std::error_code code;
    fs::create_directories(paths.sysroot, code);
    CHECK(!code);
    return paths;
}

// Copies the checked-in target catalogs and every catalog-relative asset into
// the fake prefix's installed layout. Returns false when this checkout has no
// krc/targets (a component-only debugger checkout), so the plan rows can skip.
bool stage_checked_in_targets(host::ToolchainPaths& paths) {
    const fs::path source =
        fs::path(KRDBG_SOURCE_ROOT).parent_path() / "krc" / "targets";
    std::error_code code;
    if (!fs::is_directory(source, code) || code) {
        return false;
    }
    for (const char* target : {"kr32", "kr216", "kr232"}) {
        const fs::path directory = source / target;
        if (!fs::is_regular_file(directory / "catalog.json", code) || code) {
            return false;
        }
        code.clear();
        fs::copy(directory,
                 paths.prefix / "share" / "krc" / "targets" / target,
                 fs::copy_options::recursive |
                     fs::copy_options::overwrite_existing,
                 code);
        if (code) {
            return false;
        }
    }
    return true;
}

host::ToolchainPaths write_real_catalog_toolchain(const TempDir& temp,
                                                  bool& ok) {
    host::ToolchainPaths paths = write_fake_toolchain(temp);
    ok = stage_checked_in_targets(paths);
    return paths;
}

void write_fixture_catalog(
    const TempDir& temp, std::string_view target, std::string_view catalog,
    std::initializer_list<std::string_view> assets) {
    temp.write("toolchain/share/krc/targets/" + std::string(target) +
                   "/catalog.json",
               catalog);
    for (const std::string_view asset : assets) {
        temp.write("toolchain/share/krc/targets/" + std::string(target) + "/" +
                       std::string(asset),
                   "");
    }
}

// The catalog-relative asset's installed absolute path, as the builder resolves
// it.
std::string catalog_asset(const host::ToolchainPaths& paths,
                          std::string_view target,
                          std::string_view relative) {
    return (paths.prefix / "share" / "krc" / "targets" /
            std::string(target) / fs::path(std::string(relative)))
        .generic_string();
}

fs::path build_directory(const TempDir& temp, std::string_view target,
                         std::string_view config = "debug") {
    return temp.path / ".krdbg" / "build" / std::string(target) /
           std::string(config);
}

pm::Project simple_project(std::string target = "kr32") {
    pm::Project project;
    project.target = std::move(target);
    project.name = "demo";
    project.sources = {"main.c", "util.c"};
    return project;
}

pm::ProjectLocation fake_location(const TempDir& temp,
                                  std::string_view target = "kr32") {
    pm::ProjectLocation location;
    location.root = temp.text();
    location.file = temp.child("project." + std::string(target) + "proj");
    return location;
}

// Writes a minimal valid v2 document for `target` as the folder's active project
// file (`project.<target>proj`).
void write_project_document(const TempDir& temp, std::string_view target,
                            std::string_view json) {
    temp.write("project." + std::string(target) + "proj", json);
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

bool has_artifact(const host::ProjectBuildPlan& plan, std::string_view kind,
                  std::string_view path) {
    for (const host::ProjectArtifact& artifact : plan.artifacts) {
        if (artifact.kind == kind && artifact.path == path) {
            return true;
        }
    }
    return false;
}

std::string read_text(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

// The focused catalog fixture: an exclusive runtime group whose alternative item
// sets far-calls/entry/base and per-unit compile flags/object units, and a
// many-library group whose selection order differs from catalog order.
constexpr std::string_view kFlagsCatalog = R"json({
  "format": "krdbg-target-catalog", "version": 1,
  "target": "kr232", "display_name": "KR232",
  "project_extension": ".kr232proj",
  "optimization_levels": ["-O0", "-O1", "-O2", "-Os"],
  "default_optimization": "-O2",
  "supports_listings": true,
  "source_extensions": [".c", ".cpp", ".s"],
  "memory": { "regions": [
    { "id": "ram", "label": "RAM", "start": "0x0", "size": "0x100000", "kind": "ram" },
    { "id": "user", "label": "User RAM", "start": "0x08000000", "size": "0x08000000", "kind": "user" }
  ] },
  "groups": [
    {
      "id": "runtime", "label": "Runtime", "section": "libraries",
      "selection": "one", "required": true,
      "items": [
        {
          "id": "standard", "label": "Standard", "default": true,
          "units": [ { "path": "runtime/crt0.s", "kind": "source" } ]
        },
        {
          "id": "wide", "label": "Wide alternative",
          "far_calls": true, "entry": "alt_entry", "base": "0x400",
          "units": [
            { "path": "runtime/crt0.s", "kind": "source" },
            { "path": "runtime/extra.c", "kind": "source",
              "compile_flags": ["-DEXTRA_UNIT=1"] },
            { "path": "runtime/prebuilt.kro", "kind": "object" }
          ]
        }
      ]
    },
    {
      "id": "libraries", "label": "Optional libraries", "section": "libraries",
      "selection": "many", "required": false,
      "items": [
        {
          "id": "first", "label": "First", "default": true,
          "units": [ { "path": "runtime/first.c", "kind": "source" } ]
        },
        {
          "id": "second", "label": "Second",
          "units": [
            { "path": "runtime/second.c", "kind": "source" },
            { "path": "runtime/second.s", "kind": "source" }
          ]
        },
        {
          "id": "third", "label": "Third", "default": true,
          "units": [ { "path": "runtime/third.kro", "kind": "object" } ]
        }
      ]
    }
  ],
  "examples": []
})json";

// The focused kernel fixture: a C kernel source with a unit compile flag plus an
// object unit, an item entry/base override and far-calls. The project's own
// entry/base must not leak into the kernel link.
constexpr std::string_view kKernelCatalog = R"json({
  "format": "krdbg-target-catalog", "version": 1,
  "target": "kr232", "display_name": "KR232",
  "project_extension": ".kr232proj",
  "optimization_levels": ["-O0", "-O1", "-O2", "-Os"],
  "default_optimization": "-O2",
  "supports_listings": true,
  "source_extensions": [".c", ".cpp", ".s"],
  "memory": { "regions": [
    { "id": "ram", "label": "RAM", "start": "0x0", "size": "0x100000", "kind": "ram" },
    { "id": "user", "label": "User RAM", "start": "0x08000000", "size": "0x08000000", "kind": "user" }
  ] },
  "groups": [
    {
      "id": "runtime", "label": "Runtime", "section": "libraries",
      "selection": "one", "required": true,
      "items": [
        {
          "id": "standard", "label": "Standard", "default": true,
          "units": [ { "path": "runtime/crt0.s", "kind": "source" } ]
        }
      ]
    },
    {
      "id": "kernel", "label": "Kernel", "section": "boot",
      "selection": "one", "required": false, "allow_none": true,
      "items": [
        {
          "id": "boot", "label": "Boot kernel",
          "entry": "_boot", "base": "0x80", "far_calls": true,
          "units": [
            { "path": "kernel/boot.c", "kind": "source",
              "compile_flags": ["-DBOOT_UNIT=1"] },
            { "path": "kernel/helper.kro", "kind": "object" }
          ]
        }
      ]
    }
  ],
  "examples": []
})json";

host::ToolchainPaths flags_toolchain(const TempDir& temp) {
    write_fixture_catalog(
        temp, "kr232", kFlagsCatalog,
        {"runtime/crt0.s", "runtime/extra.c", "runtime/prebuilt.kro",
         "runtime/first.c", "runtime/second.c", "runtime/second.s",
         "runtime/third.kro"});
    return write_fake_toolchain(temp);
}

host::ToolchainPaths kernel_toolchain(const TempDir& temp) {
    write_fixture_catalog(temp, "kr232", kKernelCatalog,
                          {"runtime/crt0.s", "kernel/boot.c",
                           "kernel/helper.kro"});
    return write_fake_toolchain(temp);
}

} // namespace

// ---------------------------------------------------------------------------
// Planning: catalog resolution, link order and artifact layout
// ---------------------------------------------------------------------------

KRDBG_TEST(project_plan_resolves_the_checked_in_catalogs) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;  // no krc/targets in this checkout
    }
    const host::ProjectBuilder builder(paths);

    // kr32: standard runtime. The assembly runtime units are direct krld inputs
    // (krc -c refuses assembly for kr32); display.c and libc.c compile, in
    // catalog unit order, into runtime/.
    {
        const pm::Project project = simple_project("kr32");
        const pm::ProjectLocation location = fake_location(temp, "kr32");
        host::ProjectBuildOptions options;
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(plan.ok);
        if (!plan.ok) {
            return;
        }
        CHECK_EQ(plan.target, std::string("kr32"));
        CHECK_EQ(plan.runtime_item, std::string("standard"));
        CHECK(plan.library_items.empty());
        std::vector<std::string> expected = {
            catalog_asset(paths, "kr32", "runtime/crt0.s"),
            catalog_asset(paths, "kr32", "runtime/fileio.s"),
            catalog_asset(paths, "kr32", "runtime/eh.s"),
            (build_directory(temp, "kr32") / "runtime" / "runtime-display.kro")
                .generic_string(),
            catalog_asset(paths, "kr32", "runtime/display_call.s"),
            (build_directory(temp, "kr32") / "runtime" / "runtime-libc.kro")
                .generic_string(),
        };
        CHECK(plan.runtime_inputs == expected);
        CHECK(plan.library_inputs.empty());
        CHECK(plan.custom_object_inputs.empty());
        CHECK(plan.units ==
              std::vector<std::string>({"main.c", "util.c"}));
        const auto compiles = commands_of_kind(plan, "compile");
        CHECK_EQ(compiles.size(), 4U);
        if (compiles.size() == 4U) {
            CHECK_EQ(compiles[0]->unit, std::string("runtime/display.c"));
            CHECK_EQ(compiles[1]->unit, std::string("runtime/libc.c"));
            CHECK_EQ(compiles[2]->unit, std::string("main.c"));
            CHECK_EQ(compiles[3]->unit, std::string("util.c"));
            for (const host::ProjectCommand* compile : compiles) {
                CHECK(has_token(compile->argv, "--target=kr32"));
                CHECK(!has_token(compile->argv, "--far-calls"));
                CHECK(has_token(compile->argv,
                                "--sysroot=" + paths.sysroot.generic_string()));
            }
        }
        const host::ProjectCommand* link = command_of_kind(plan, "link");
        CHECK(link != nullptr);
        if (link != nullptr) {
            CHECK(has_token(link->argv, "--entry=_start"));
            CHECK(!has_token(link->argv, "--base=0x200"));
            CHECK(!has_token(link->argv, "--gc-sections"));
            CHECK(has_token(link->argv, "--map=" + plan.map.generic_string()));
        }
        CHECK(!plan.has_kernel());
        CHECK(plan.kernel.empty());
    }

    // kr216: the assembly runtime units are direct inputs; libc.c and display.c
    // compile, and the required printf group's standard default compiles its
    // formatter as a library item. GC stays on by default.
    {
        const pm::Project project = simple_project("kr216");
        const pm::ProjectLocation location = fake_location(temp, "kr216");
        host::ProjectBuildOptions options;
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(plan.ok);
        if (!plan.ok) {
            return;
        }
        CHECK_EQ(plan.runtime_item, std::string("standard"));
        CHECK_EQ(plan.runtime_inputs.size(), 5U);
        CHECK(plan.library_items ==
              std::vector<std::string>({"printf-standard"}));
        CHECK(plan.library_inputs ==
              std::vector<std::string>(
                  {(build_directory(temp, "kr216") / "runtime" /
                    "runtime-printf_standard.kro")
                       .generic_string()}));
        if (plan.runtime_inputs.size() == 5U) {
            CHECK_EQ(plan.runtime_inputs[0],
                     catalog_asset(paths, "kr216", "runtime/crt0.s"));
            CHECK_EQ(plan.runtime_inputs[1],
                     catalog_asset(paths, "kr216", "runtime/syscalls.s"));
            CHECK_EQ(plan.runtime_inputs[2],
                     catalog_asset(paths, "kr216", "runtime/eh.s"));
            CHECK_EQ(plan.runtime_inputs[3],
                     (build_directory(temp, "kr216") / "runtime" /
                      "runtime-libc.kro")
                         .generic_string());
            CHECK_EQ(plan.runtime_inputs[4],
                     (build_directory(temp, "kr216") / "runtime" /
                      "runtime-display.kro")
                         .generic_string());
        }
        const auto compiles = commands_of_kind(plan, "compile");
        CHECK_EQ(compiles.size(), 5U);
        if (compiles.size() == 5U) {
            CHECK_EQ(compiles[0]->unit, std::string("runtime/libc.c"));
            CHECK_EQ(compiles[1]->unit, std::string("runtime/display.c"));
            CHECK_EQ(compiles[2]->unit, std::string("main.c"));
            CHECK_EQ(compiles[3]->unit, std::string("util.c"));
            CHECK_EQ(compiles[4]->unit,
                     std::string("runtime/printf_standard.c"));
        }
        const host::ProjectCommand* link = command_of_kind(plan, "link");
        CHECK(link != nullptr);
        if (link != nullptr) {
            CHECK(has_token(link->argv, "--gc-sections"));
        }
    }

    // kr232: standard runtime is the crt0.s source; the default library items
    // compile their C sources and link their `.s` and object units in catalog
    // selection (here: default) order.
    {
        const pm::Project project = simple_project("kr232");
        const pm::ProjectLocation location = fake_location(temp, "kr232");
        host::ProjectBuildOptions options;
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(plan.ok);
        if (!plan.ok) {
            return;
        }
        CHECK_EQ(plan.runtime_item, std::string("standard"));
        CHECK(plan.runtime_inputs ==
              std::vector<std::string>(
                  {catalog_asset(paths, "kr232", "runtime/crt0.s")}));
        CHECK(plan.library_items ==
              std::vector<std::string>({"cons", "display", "fb", "gfx",
                                        "input", "syscall6"}));
        std::vector<std::string> expected_libraries = {
            (build_directory(temp, "kr232") / "runtime" /
             "runtime-cons_user.kro")
                .generic_string(),
            (build_directory(temp, "kr232") / "runtime" / "runtime-display.kro")
                .generic_string(),
            catalog_asset(paths, "kr232", "runtime/display_call.s"),
            (build_directory(temp, "kr232") / "runtime" / "runtime-fb_user.kro")
                .generic_string(),
            (build_directory(temp, "kr232") / "runtime" /
             "runtime-gfx_user.kro")
                .generic_string(),
            (build_directory(temp, "kr232") / "runtime" /
             "runtime-input_user.kro")
                .generic_string(),
            catalog_asset(paths, "kr232", "runtime/syscall6.s"),
        };
        CHECK(plan.library_inputs == expected_libraries);
        const auto compiles = commands_of_kind(plan, "compile");
        CHECK_EQ(compiles.size(), 7U);  // 2 user + 5 C library units
        if (compiles.size() == 7U) {
            CHECK_EQ(compiles[0]->unit, std::string("main.c"));
            CHECK_EQ(compiles[1]->unit, std::string("util.c"));
            CHECK_EQ(compiles[2]->unit, std::string("runtime/cons_user.c"));
            CHECK_EQ(compiles[3]->unit, std::string("runtime/display.c"));
            CHECK_EQ(compiles[4]->unit, std::string("runtime/fb_user.c"));
            CHECK_EQ(compiles[5]->unit, std::string("runtime/gfx_user.c"));
            CHECK_EQ(compiles[6]->unit, std::string("runtime/input_user.c"));
        }
        const host::ProjectCommand* link = command_of_kind(plan, "link");
        CHECK(link != nullptr);
        if (link != nullptr) {
            CHECK(has_token(link->argv, "--gc-sections"));
        }
    }
}

KRDBG_TEST(project_plan_selects_the_kr216_printf_minimal_item) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr216");
    project.selections.set_single("printf", "printf-minimal");
    const pm::ProjectLocation location = fake_location(temp, "kr216");
    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    // The runtime item is unchanged; the printf group's selected unit is a
    // library input compiled after the user sources.
    CHECK_EQ(plan.runtime_item, std::string("standard"));
    CHECK_EQ(plan.runtime_inputs.size(), 5U);
    CHECK(plan.library_items ==
          std::vector<std::string>({"printf-minimal"}));
    CHECK(plan.library_inputs ==
          std::vector<std::string>(
              {(build_directory(temp, "kr216") / "runtime" /
                "runtime-printf_minimal.kro")
                   .generic_string()}));
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), 5U);
    if (compiles.size() == 5U) {
        CHECK_EQ(compiles[0]->unit, std::string("runtime/libc.c"));
        CHECK_EQ(compiles[1]->unit, std::string("runtime/display.c"));
        CHECK_EQ(compiles[2]->unit, std::string("main.c"));
        CHECK_EQ(compiles[3]->unit, std::string("util.c"));
        CHECK_EQ(compiles[4]->unit,
                 std::string("runtime/printf_minimal.c"));
    }
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv,
                        (build_directory(temp, "kr216") / "runtime" /
                         "runtime-printf_minimal.kro")
                            .generic_string()));
        CHECK(!has_token(link->argv,
                         (build_directory(temp, "kr216") / "runtime" /
                          "runtime-printf_standard.kro")
                             .generic_string()));
    }
}

KRDBG_TEST(project_plan_alt_runtime_item_honours_flags_entry_base_and_order) {
    TempDir temp;
    const host::ToolchainPaths paths = flags_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    project.entry = "project_entry";
    project.base = "0x100";
    project.selections.set_single("runtime", "wide");
    project.selections.set("libraries", {"second", "first"});
    project.custom_objects = {"vendor/extra.kro"};
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        for (const pm::Diagnostic& diagnostic : plan.diagnostics.items) {
            std::cerr << pm::format_diagnostic(diagnostic) << "\n";
        }
        return;
    }
    CHECK_EQ(plan.runtime_item, std::string("wide"));
    CHECK(plan.library_items ==
          std::vector<std::string>({"second", "first"}));

    const fs::path directory = build_directory(temp, "kr232");
    CHECK(plan.runtime_inputs ==
          std::vector<std::string>({
              (directory / "runtime" / "runtime-crt0.kro").generic_string(),
              (directory / "runtime" / "runtime-extra.kro").generic_string(),
              catalog_asset(paths, "kr232", "runtime/prebuilt.kro"),
          }));
    CHECK(plan.unit_inputs ==
          std::vector<std::string>(
              {(directory / "obj" / "main.kro").generic_string()}));
    CHECK(plan.library_inputs ==
          std::vector<std::string>({
              (directory / "runtime" / "runtime-second.kro").generic_string(),
              catalog_asset(paths, "kr232", "runtime/second.s"),
              (directory / "runtime" / "runtime-first.kro").generic_string(),
          }));
    CHECK(plan.custom_object_inputs ==
          std::vector<std::string>({temp.child("vendor/extra.kro")}));

    // Runtime item units compile in item order with the item's far-calls and the
    // unit's compile flags; object units link directly. The library units follow
    // the user unit and preserve selection order.
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), 5U);
    if (compiles.size() == 5U) {
        CHECK_EQ(compiles[0]->unit, std::string("runtime/crt0.s"));
        CHECK_EQ(compiles[1]->unit, std::string("runtime/extra.c"));
        CHECK_EQ(compiles[2]->unit, std::string("main.c"));
        CHECK_EQ(compiles[3]->unit, std::string("runtime/second.c"));
        CHECK_EQ(compiles[4]->unit, std::string("runtime/first.c"));
        // The item is far-calls, so even its `.s` unit compiles through krc.
        CHECK(has_token(compiles[0]->argv, "--far-calls"));
        CHECK(has_token(compiles[1]->argv, "--far-calls"));
        CHECK(has_token(compiles[1]->argv, "-DEXTRA_UNIT=1"));
        // Project-level far-calls is off, so the user unit stays narrow.
        CHECK(!has_token(compiles[2]->argv, "--far-calls"));
        CHECK(!has_token(compiles[3]->argv, "--far-calls"));
        CHECK(has_token(compiles[0]->argv,
                        catalog_asset(paths, "kr232", "runtime/crt0.s")));
        CHECK(has_token(compiles[1]->argv,
                        catalog_asset(paths, "kr232", "runtime/extra.c")));
        // Only compiled source units carry listings by default off.
    }
    for (const host::ProjectArtifact& artifact : plan.artifacts) {
        CHECK(artifact.kind != "listing");
    }

    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        // The runtime item's entry/base overrides the project's.
        CHECK(has_token(link->argv, "--entry=alt_entry"));
        CHECK(has_token(link->argv, "--base=0x400"));
        CHECK(!has_token(link->argv, "--entry=project_entry"));
        CHECK(!has_token(link->argv, "--base=0x100"));
        // Link order: runtime, user, libraries, custom objects.
        const std::size_t runtime_index = index_of(
            link->argv,
            (directory / "runtime" / "runtime-crt0.kro").generic_string());
        const std::size_t user_index = index_of(
            link->argv, (directory / "obj" / "main.kro").generic_string());
        const std::size_t library_index = index_of(
            link->argv,
            (directory / "runtime" / "runtime-second.kro").generic_string());
        const std::size_t custom_index =
            index_of(link->argv, temp.child("vendor/extra.kro"));
        CHECK(runtime_index != std::string::npos);
        CHECK(user_index != std::string::npos);
        CHECK(library_index != std::string::npos);
        CHECK(custom_index != std::string::npos);
        if (runtime_index != std::string::npos &&
            user_index != std::string::npos &&
            library_index != std::string::npos &&
            custom_index != std::string::npos) {
            CHECK(runtime_index < user_index);
            CHECK(user_index < library_index);
            CHECK(library_index < custom_index);
        }
        // The object runtime unit and the directly assembled library unit are
        // link inputs, not compile inputs.
        CHECK(has_token(link->argv,
                        catalog_asset(paths, "kr232", "runtime/prebuilt.kro")));
        CHECK(has_token(link->argv,
                        catalog_asset(paths, "kr232", "runtime/second.s")));
    }
}

KRDBG_TEST(project_plan_listings_and_optimization_come_from_the_project) {
    TempDir temp;
    const host::ToolchainPaths paths = flags_toolchain(temp);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    project.selections.set("libraries", {"first"});
    project.listings = true;
    project.optimization = "-O1";
    const pm::ProjectLocation location = fake_location(temp, "kr232");
    const host::ProjectBuilder builder(paths);

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    // Standard runtime crt0.s is assembled by krld directly; main.c and
    // runtime/first.c compile with -O1 and a listing.
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), 2U);
    if (compiles.size() == 2U) {
        CHECK_EQ(compiles[0]->unit, std::string("main.c"));
        CHECK_EQ(compiles[1]->unit, std::string("runtime/first.c"));
        for (const host::ProjectCommand* compile : compiles) {
            CHECK(has_token(compile->argv, "-O1"));
            bool saw_listing = false;
            for (const std::string& argument : compile->argv) {
                saw_listing =
                    saw_listing || argument.rfind("--listing=", 0) == 0;
            }
            CHECK(saw_listing);
        }
    }
    CHECK(has_artifact(plan, "listing",
                       (build_directory(temp, "kr232") / "obj" / "main.lst")
                           .generic_string()));
    CHECK(has_artifact(
        plan, "listing",
        (build_directory(temp, "kr232") / "runtime" / "runtime-first.lst")
            .generic_string()));
    // No listing for the assembly runtime unit (it is not compiled).
    for (const host::ProjectArtifact& artifact : plan.artifacts) {
        CHECK(artifact.unit != "runtime/crt0.s" || artifact.kind != "listing");
    }

    // The caller may override the project's listings switch for an unsaved
    // draft; the optimizer level still comes from the project.
    options.listings = false;
    const host::ProjectBuildPlan no_listings =
        builder.plan(project, location, options);
    CHECK(no_listings.ok);
    if (no_listings.ok) {
        for (const host::ProjectArtifact& artifact : no_listings.artifacts) {
            CHECK(artifact.kind != "listing");
        }
        for (const host::ProjectCommand* compile :
             commands_of_kind(no_listings, "compile")) {
            CHECK(has_token(compile->argv, "-O1"));
        }
    }

    // -Os and -O0 are accepted through the catalog; -O2 stays the compiler
    // default and is not spelled on the command line.
    project.optimization = "-Os";
    options.listings.reset();
    const host::ProjectBuildPlan os_plan =
        builder.plan(project, location, options);
    CHECK(os_plan.ok);
    if (os_plan.ok) {
        const auto os_compiles = commands_of_kind(os_plan, "compile");
        CHECK(!os_compiles.empty());
        if (!os_compiles.empty()) {
            CHECK(has_token(os_compiles.front()->argv, "-Os"));
        }
    }
    project.optimization = "-O2";
    const host::ProjectBuildPlan default_plan =
        builder.plan(project, location, options);
    CHECK(default_plan.ok);
    if (default_plan.ok) {
        const auto default_compiles = commands_of_kind(default_plan, "compile");
        CHECK(!default_compiles.empty());
        if (!default_compiles.empty()) {
            CHECK(!has_token(default_compiles.front()->argv, "-O2"));
        }
    }
}

KRDBG_TEST(project_plan_builds_a_selected_kernel_item_under_kernel) {
    TempDir temp;
    const host::ToolchainPaths paths = kernel_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    project.entry = "project_entry";
    project.base = "0x200";
    project.selections.set_single("kernel", "boot");
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        for (const pm::Diagnostic& diagnostic : plan.diagnostics.items) {
            std::cerr << pm::format_diagnostic(diagnostic) << "\n";
        }
        return;
    }
    const fs::path directory = build_directory(temp, "kr232");
    const fs::path kernel_image = directory / "kernel" / "boot.kr232";
    CHECK(plan.has_kernel());
    CHECK_EQ(plan.kernel_group, std::string("kernel"));
    CHECK_EQ(plan.kernel_item, std::string("boot"));
    CHECK_EQ(plan.kernel, kernel_image);
    CHECK_EQ(plan.kernel_map.generic_string(),
             kernel_image.generic_string() + ".map");
    CHECK(has_artifact(plan, "kernel", kernel_image.generic_string()));
    CHECK(has_artifact(plan, "kernel-map",
                       plan.kernel_map.generic_string()));
    CHECK(has_artifact(plan, "image", plan.image.generic_string()));
    CHECK(has_artifact(plan, "map", plan.map.generic_string()));

    // Kernel item: boot.c compiles with the item's far-calls and the unit's
    // compile flag into kernel/obj; the object unit links directly.
    CHECK(plan.kernel_inputs ==
          std::vector<std::string>({
              (directory / "kernel" / "obj" / "kernel-boot.kro")
                  .generic_string(),
              catalog_asset(paths, "kr232", "kernel/helper.kro"),
          }));
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), 2U);
    if (compiles.size() == 2U) {
        CHECK_EQ(compiles[0]->unit, std::string("main.c"));
        CHECK_EQ(compiles[1]->unit, std::string("kernel/boot.c"));
        CHECK(has_token(compiles[1]->argv, "--far-calls"));
        CHECK(has_token(compiles[1]->argv, "-DBOOT_UNIT=1"));
        CHECK(has_token(compiles[1]->argv,
                        catalog_asset(paths, "kr232", "kernel/boot.c")));
        CHECK(has_token(compiles[1]->argv,
                        (directory / "kernel" / "obj" / "kernel-boot.kro")
                            .generic_string()));
    }
    auto kinds = [&plan] {
        std::vector<std::string> result;
        for (const host::ProjectCommand& command : plan.commands) {
            result.push_back(command.kind);
        }
        return result;
    }();
    CHECK(kinds ==
          std::vector<std::string>({"compile", "compile", "kernel-link",
                                    "link"}));

    const host::ProjectCommand* kernel_link =
        command_of_kind(plan, "kernel-link");
    CHECK(kernel_link != nullptr);
    if (kernel_link != nullptr) {
        CHECK(has_token(kernel_link->argv, "--target=kr232"));
        CHECK(has_token(kernel_link->argv, "--entry=_boot"));
        CHECK(has_token(kernel_link->argv, "--base=0x80"));
        // The project's user base/entry must not leak into the kernel link.
        CHECK(!has_token(kernel_link->argv, "--base=0x200"));
        CHECK(!has_token(kernel_link->argv, "--entry=project_entry"));
        CHECK(has_token(kernel_link->argv, "--gc-sections"));
        CHECK(has_token(kernel_link->argv,
                        "--map=" + plan.kernel_map.generic_string()));
        CHECK(has_token(kernel_link->argv,
                        "--source-root=" + temp.text()));
        CHECK(has_token(kernel_link->argv,
                        (directory / "kernel" / "obj" / "kernel-boot.kro")
                            .generic_string()));
        CHECK(has_token(kernel_link->argv,
                        catalog_asset(paths, "kr232", "kernel/helper.kro")));
        CHECK(!has_token(kernel_link->argv,
                         (directory / "obj" / "main.kro").generic_string()));
        CHECK(!has_token(kernel_link->argv,
                         catalog_asset(paths, "kr232", "runtime/crt0.s")));
    }
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv, "--entry=project_entry"));
        CHECK(has_token(link->argv, "--base=0x200"));
        CHECK(has_token(link->argv,
                        catalog_asset(paths, "kr232", "runtime/crt0.s")));
        CHECK(!has_token(link->argv,
                         (directory / "kernel" / "obj" / "kernel-boot.kro")
                             .generic_string()));
        CHECK(!has_token(link->argv, "--entry=_boot"));
    }

    // An explicit "none" boot selection builds no kernel image or link.
    project.selections.set("kernel", {});
    const host::ProjectBuildPlan no_kernel =
        builder.plan(project, location, options);
    CHECK(no_kernel.ok);
    if (no_kernel.ok) {
        CHECK(!no_kernel.has_kernel());
        CHECK(no_kernel.kernel.empty());
        CHECK(no_kernel.kernel_map.empty());
        CHECK(no_kernel.kernel_inputs.empty());
        CHECK(command_of_kind(no_kernel, "kernel-link") == nullptr);
        for (const host::ProjectArtifact& artifact : no_kernel.artifacts) {
            CHECK(artifact.kind != "kernel");
            CHECK(artifact.kind != "kernel-map");
        }
    }

    // map off: no kernel or program map command/artifact.
    project.selections.set_single("kernel", "boot");
    options.map = false;
    const host::ProjectBuildPlan no_map =
        builder.plan(project, location, options);
    CHECK(no_map.ok);
    if (no_map.ok) {
        CHECK(no_map.map.empty());
        CHECK(no_map.kernel_map.empty());
        const host::ProjectCommand* map_kernel_link =
            command_of_kind(no_map, "kernel-link");
        CHECK(map_kernel_link != nullptr);
        if (map_kernel_link != nullptr) {
            CHECK(!has_token(map_kernel_link->argv, "--map=" +
                                                         no_map.kernel_map
                                                             .generic_string()));
            for (const std::string& argument : map_kernel_link->argv) {
                CHECK(argument.rfind("--map=", 0) != 0);
            }
        }
        for (const host::ProjectArtifact& artifact : no_map.artifacts) {
            CHECK(artifact.kind != "map");
            CHECK(artifact.kind != "kernel-map");
        }
    }
}

KRDBG_TEST(project_plan_defaults_the_user_base_for_a_kernel_pair) {
    TempDir temp;
    const host::ToolchainPaths paths = kernel_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    // No explicit base and no explicit entry: a kernel pair's user image is based
    // at the catalog's user memory region start; the kernel keeps its own base.
    project.selections.set_single("kernel", "boot");
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    const host::ProjectCommand* kernel_link =
        command_of_kind(plan, "kernel-link");
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(kernel_link != nullptr);
    CHECK(link != nullptr);
    if (kernel_link != nullptr) {
        CHECK(has_token(kernel_link->argv, "--base=0x80"));
        CHECK(!has_token(kernel_link->argv, "--base=0x08000000"));
        CHECK(has_token(kernel_link->argv, "--entry=_boot"));
    }
    if (link != nullptr) {
        CHECK(has_token(link->argv, "--base=0x08000000"));
        CHECK(has_token(link->argv, "--entry=_start"));
    }

    // An explicit project base still wins over the catalog default.
    project.base = "0x09000000";
    const host::ProjectBuildPlan explicit_plan =
        builder.plan(project, location, options);
    CHECK(explicit_plan.ok);
    if (explicit_plan.ok) {
        const host::ProjectCommand* explicit_link =
            command_of_kind(explicit_plan, "link");
        CHECK(explicit_link != nullptr);
        if (explicit_link != nullptr) {
            CHECK(has_token(explicit_link->argv, "--base=0x09000000"));
            CHECK(!has_token(explicit_link->argv, "--base=0x08000000"));
        }
        const host::ProjectCommand* explicit_kernel =
            command_of_kind(explicit_plan, "kernel-link");
        CHECK(explicit_kernel != nullptr);
        if (explicit_kernel != nullptr) {
            CHECK(has_token(explicit_kernel->argv, "--base=0x80"));
            CHECK(!has_token(explicit_kernel->argv, "--base=0x09000000"));
        }
    }
}

KRDBG_TEST(project_plan_passes_custom_objects_last_in_document_order) {
    TempDir temp;
    const host::ToolchainPaths paths = flags_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    project.selections.set("libraries", {"first"});
    project.custom_objects = {"vendor/b.kro", "vendor/a.kro"};
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK(plan.custom_object_inputs ==
          std::vector<std::string>({temp.child("vendor/b.kro"),
                                    temp.child("vendor/a.kro")}));
    const host::ProjectCommand* link = command_of_kind(plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        const std::size_t library_index = index_of(
            link->argv,
            (build_directory(temp, "kr232") / "runtime" / "runtime-first.kro")
                .generic_string());
        const std::size_t first_custom =
            index_of(link->argv, temp.child("vendor/b.kro"));
        const std::size_t second_custom =
            index_of(link->argv, temp.child("vendor/a.kro"));
        CHECK(library_index != std::string::npos);
        CHECK(first_custom != std::string::npos);
        CHECK(second_custom != std::string::npos);
        if (library_index != std::string::npos &&
            first_custom != std::string::npos &&
            second_custom != std::string::npos) {
            CHECK(library_index < first_custom);
            CHECK(first_custom < second_custom);
        }
    }
    // Custom objects are link inputs only, never compiled.
    for (const host::ProjectCommand* compile :
         commands_of_kind(plan, "compile")) {
        CHECK(compile->unit != "vendor/b.kro");
        CHECK(compile->unit != "vendor/a.kro");
    }
}

KRDBG_TEST(project_plan_keeps_external_relative_inputs_portable_for_debug) {
    TempDir temp;
    const host::ToolchainPaths paths = flags_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c", "../shared/ext.c"};
    project.include_paths = {"../shared/include"};
    project.external = {
        {"../shared/ext.c", "Selected from outside the project folder"},
        {"../shared/include", "Selected from outside the project folder"}};
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    const host::ProjectCommand* external = nullptr;
    for (const host::ProjectCommand* compile :
         commands_of_kind(plan, "compile")) {
        if (compile->unit == "../shared/ext.c") {
            external = compile;
            break;
        }
    }
    CHECK(external != nullptr);
    if (external != nullptr) {
        const std::size_t flag = index_of(external->argv, "-c");
        CHECK(flag != std::string::npos);
        if (flag != std::string::npos && flag + 1 < external->argv.size()) {
            CHECK_EQ(external->argv[flag + 1],
                     std::string("../shared/ext.c"));
        }
        CHECK(has_token(external->argv, "-I../shared/include"));
        CHECK(has_token(external->argv, "--record-absolute-paths"));
    }
    // An in-root unit keeps the absolute compiler input that --source-root
    // rewrites to its project-relative debug name.
    const host::ProjectCommand* root_unit = nullptr;
    for (const host::ProjectCommand* compile :
         commands_of_kind(plan, "compile")) {
        if (compile->unit == "main.c") {
            root_unit = compile;
            break;
        }
    }
    CHECK(root_unit != nullptr);
    if (root_unit != nullptr) {
        CHECK(has_token(root_unit->argv, temp.child("main.c")));
        CHECK(!has_token(root_unit->argv, "../shared/ext.c"));
    }
    // An absolute include on another drive is preserved and the fallback flag
    // lets krc record it rather than refusing an unmapped host path.
    project.include_paths = {"D:/shared/include"};
    project.external.push_back(
        {"D:/shared/include", "Selected from outside the project folder"});
    const host::ProjectBuildPlan absolute =
        builder.plan(project, location, options);
    CHECK(absolute.ok);
    if (absolute.ok) {
        bool include_seen = false;
        for (const host::ProjectCommand* compile :
             commands_of_kind(absolute, "compile")) {
            include_seen =
                include_seen || has_token(compile->argv, "-ID:/shared/include");
        }
        CHECK(include_seen);
    }
}

KRDBG_TEST(project_plan_separates_user_runtime_and_uses_user_units) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const pm::ProjectLocation location = fake_location(temp, "kr232");
    host::ProjectBuildOptions options;
    const auto plan_units = [](const host::ProjectBuildPlan& plan) {
        std::set<std::string> units;
        for (const host::ProjectCommand* compile :
             commands_of_kind(plan, "compile")) {
            units.insert(compile->unit);
        }
        return units;
    };

    pm::Project standard = simple_project("kr232");
    standard.sources = {"main.c"};
    standard.selections.set("runtime", {"standard"});
    standard.selections.set("kernel", {"minimal"});
    standard.selections.set("user_runtime", {"user"});
    const host::ProjectBuildPlan standard_plan =
        builder.plan(standard, location, options);
    CHECK(standard_plan.ok);
    if (standard_plan.ok) {
        CHECK_EQ(standard_plan.runtime_item, std::string("standard"));
        const std::set<std::string> units = plan_units(standard_plan);
        CHECK(units.count("runtime/crt0_user.s") == 1U);
        CHECK(units.count("runtime/libc_user.c") == 1U);
        CHECK(units.count("runtime/syscall.s") == 1U);
        CHECK(units.count("runtime/crt0.s") == 0U);
        // The display library also swaps to its SYSCALL trampoline.
        bool user_display = false;
        bool kernel_display = false;
        for (const std::string& input : standard_plan.library_inputs) {
            user_display =
                user_display || input.find("display_call_user.s") != std::string::npos;
            kernel_display =
                kernel_display || input.find("display_call.s") != std::string::npos;
        }
        CHECK(user_display);
        CHECK(!kernel_display);
    }

    pm::Project full = simple_project("kr232");
    full.sources = {"main.c"};
    full.selections.set("runtime", {"full"});
    full.selections.set("kernel", {"minimal"});
    full.selections.set("user_runtime", {"user"});
    const host::ProjectBuildPlan full_plan =
        builder.plan(full, location, options);
    CHECK(full_plan.ok);
    if (full_plan.ok) {
        CHECK_EQ(full_plan.runtime_item, std::string("full"));
        const std::set<std::string> units = plan_units(full_plan);
        CHECK(units.count("runtime/crt0_user.s") == 1U);
        CHECK(units.count("runtime/libc_full.c") == 1U);
        CHECK(units.count("runtime/fileio_user.s") == 1U);
        CHECK(units.count("runtime/eh_user.s") == 1U);
        CHECK(units.count("runtime/syscall.s") == 1U);
        CHECK(units.count("runtime/libc_user.c") == 0U);
        CHECK(units.count("runtime/fileio_full.s") == 0U);
        CHECK(units.count("runtime/eh.s") == 0U);
        CHECK(units.count("runtime/crt0.s") == 0U);
        bool user_display = false;
        bool kernel_display = false;
        for (const std::string& input : full_plan.library_inputs) {
            user_display =
                user_display || input.find("display_call_user.s") != std::string::npos;
            kernel_display =
                kernel_display || input.find("display_call.s") != std::string::npos;
        }
        CHECK(user_display);
        CHECK(!kernel_display);
        for (const host::ProjectCommand* compile :
             commands_of_kind(full_plan, "compile")) {
            if (compile->unit == "runtime/libc_full.c") {
                CHECK(has_token(compile->argv, "--far-calls"));
            }
        }
        CHECK(full_plan.has_kernel());
    }

    // Old projects spelling the user mode as runtime:user keep the small
    // user-mode runtime through the in-memory migration.
    pm::Project legacy = simple_project("kr232");
    legacy.sources = {"main.c"};
    legacy.selections.set("runtime", {"user"});
    legacy.selections.set("kernel", {"minimal"});
    const host::ProjectBuildPlan legacy_plan =
        builder.plan(legacy, location, options);
    CHECK(legacy_plan.ok);
    if (legacy_plan.ok) {
        CHECK_EQ(legacy_plan.runtime_item, std::string("standard"));
        const std::set<std::string> units = plan_units(legacy_plan);
        CHECK(units.count("runtime/crt0_user.s") == 1U);
        CHECK(units.count("runtime/libc_user.c") == 1U);
        CHECK(units.count("runtime/crt0.s") == 0U);
    }
}

KRDBG_TEST(project_plan_defaults_omitted_selections_from_the_catalog) {
    TempDir temp;
    const host::ToolchainPaths paths = flags_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    // No selections at all: runtime standard, libraries first + third (the
    // default-marked items), in catalog order.
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK_EQ(plan.runtime_item, std::string("standard"));
    CHECK(plan.library_items == std::vector<std::string>({"first", "third"}));
    CHECK(plan.library_inputs ==
          std::vector<std::string>({
              (build_directory(temp, "kr232") / "runtime" / "runtime-first.kro")
                  .generic_string(),
              catalog_asset(paths, "kr232", "runtime/third.kro"),
          }));
}

KRDBG_TEST(project_plan_gc_sections_defaults_and_opt_out) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const auto link_has_gc = [&builder, &temp](const std::string& target,
                                               std::optional<bool> gc_sections) {
        const pm::Project project = simple_project(target);
        const pm::ProjectLocation location = fake_location(temp, target);
        host::ProjectBuildOptions options;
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
    CHECK(!link_has_gc("kr32", std::nullopt));
    CHECK(!link_has_gc("kr32", false));
    CHECK(link_has_gc("kr32", true));
    CHECK(link_has_gc("kr216", std::nullopt));
    CHECK(!link_has_gc("kr216", false));
    CHECK(link_has_gc("kr216", true));
    CHECK(link_has_gc("kr232", std::nullopt));
    CHECK(!link_has_gc("kr232", false));
    CHECK(link_has_gc("kr232", true));
}

KRDBG_TEST(project_plan_explicit_full_runtime_compiles_wide) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.sources = {"main.c"};
    project.selections.set_single("runtime", "full");
    const pm::ProjectLocation location = fake_location(temp, "kr232");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK_EQ(plan.runtime_item, std::string("full"));
    // full has four source units: crt0.s, libc_full.c, fileio_full.s, eh.s.
    // The item is far-calls, so every unit (assembly included) compiles wide.
    const fs::path runtime_directory =
        build_directory(temp, "kr232") / "runtime";
    CHECK(plan.runtime_inputs ==
          std::vector<std::string>({
              (runtime_directory / "runtime-crt0.kro").generic_string(),
              (runtime_directory / "runtime-libc_full.kro").generic_string(),
              (runtime_directory / "runtime-fileio_full.kro").generic_string(),
              (runtime_directory / "runtime-eh.kro").generic_string(),
          }));
    const auto compiles = commands_of_kind(plan, "compile");
    CHECK_EQ(compiles.size(), 11U);  // 4 full + 5 C libraries + 2 user
    for (const host::ProjectCommand* compile : compiles) {
        if (compile->unit.rfind("runtime/", 0) == 0 &&
            (compile->unit == "runtime/crt0.s" ||
             compile->unit == "runtime/libc_full.c" ||
             compile->unit == "runtime/fileio_full.s" ||
             compile->unit == "runtime/eh.s")) {
            CHECK(has_token(compile->argv, "--far-calls"));
        }
    }
}

// ---------------------------------------------------------------------------
// Planning: diagnostics
// ---------------------------------------------------------------------------

KRDBG_TEST(project_plan_diagnoses_a_missing_catalog) {
    TempDir temp;
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    const pm::Project project = simple_project("kr32");
    const pm::ProjectLocation location = fake_location(temp, "kr32");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(!plan.ok);
    CHECK(plan.diagnostics.contains(pm::DiagnosticCode::UnreadableFile));
    CHECK(plan.commands.empty());
    CHECK(plan.error.find("target catalog") != std::string::npos);
    CHECK(plan.error.find("new v2 projects for this target are unavailable") !=
          std::string::npos);
    const std::string expected_catalog =
        temp.child("toolchain/share/krc/targets/kr32/catalog.json");
    CHECK(plan.error.find(expected_catalog) != std::string::npos);
    bool catalog_field = false;
    for (const pm::Diagnostic& diagnostic : plan.diagnostics.items) {
        if (diagnostic.code == pm::DiagnosticCode::UnreadableFile) {
            catalog_field = diagnostic.field == "catalog";
        }
    }
    CHECK(catalog_field);

    // The same diagnostic through the string overload and through build().
    write_project_document(temp, "kr32",
                           R"json({"format":"krproj","version":2,
                                   "target":"kr32","sources":["main.c"]})json");
    const host::ProjectBuildResult built =
        builder.build(temp.text(), options);
    CHECK(!built.ok);
    CHECK(built.commands.empty());
    CHECK(built.plan.diagnostics.contains(
        pm::DiagnosticCode::UnreadableFile));
    CHECK(built.error.find("target catalog") != std::string::npos);

    // load_project validates against the catalog and reports it; the structural
    // free loader still parses the document.
    const host::ProjectLoad catalog_load = builder.load_project(temp.text());
    CHECK(!catalog_load.ok);
    CHECK(catalog_load.diagnostics.contains(
        pm::DiagnosticCode::UnreadableFile));
    const host::ProjectLoad structural_load = host::load_project(temp.text());
    CHECK(structural_load.ok);
    if (structural_load.ok) {
        CHECK_EQ(structural_load.project.target, std::string("kr32"));
    }
}

KRDBG_TEST(project_plan_diagnoses_invalid_selections) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const pm::ProjectLocation location = fake_location(temp, "kr232");
    host::ProjectBuildOptions options;

    // Unknown runtime item.
    {
        pm::Project project = simple_project("kr232");
        project.sources = {"main.c"};
        project.selections.set_single("runtime", "bogus");
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(!plan.ok);
        CHECK(plan.diagnostics.contains(
            pm::DiagnosticCode::UnknownSelection));
        CHECK(plan.commands.empty());
        CHECK(plan.error.find("not valid") != std::string::npos);
    }
    // Explicit empty selection where the group does not allow none.
    {
        pm::Project project = simple_project("kr232");
        project.sources = {"main.c"};
        project.selections.set("runtime", {});
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(!plan.ok);
        CHECK(plan.diagnostics.contains(
            pm::DiagnosticCode::SelectionNotAllowed));
        CHECK(plan.commands.empty());
    }
    // Unknown kernel item.
    {
        pm::Project project = simple_project("kr232");
        project.sources = {"main.c"};
        project.selections.set_single("kernel", "missing");
        const host::ProjectBuildPlan plan =
            builder.plan(project, location, options);
        CHECK(!plan.ok);
        CHECK(plan.diagnostics.contains(
            pm::DiagnosticCode::UnknownSelection));
        CHECK(plan.commands.empty());
    }
    // A group the target's catalog does not declare.
    {
        pm::Project project = simple_project("kr32");
        project.sources = {"main.c"};
        project.selections.set("libraries", {"cons"});
        const host::ProjectBuildPlan plan =
            builder.plan(project, fake_location(temp, "kr32"), options);
        CHECK(!plan.ok);
        CHECK(plan.diagnostics.contains(
            pm::DiagnosticCode::UnknownSelection));
    }
    // build() returns the same selection diagnostics and runs nothing.
    {
        pm::Project project = simple_project("kr232");
        project.sources = {"main.c"};
        project.selections.set_single("runtime", "bogus");
        write_project_document(
            temp, "kr232",
            R"json({"format":"krproj","version":2,"target":"kr232",
                    "sources":["main.c"],
                    "selections":{"runtime":"bogus"}})json");
        const host::ProjectBuildResult built =
            builder.build(project, location, options);
        CHECK(!built.ok);
        CHECK(built.commands.empty());
        CHECK(built.plan.diagnostics.contains(
            pm::DiagnosticCode::UnknownSelection));
    }
}

KRDBG_TEST(project_plan_diagnoses_a_target_that_differs_from_the_project) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const pm::Project project = simple_project("kr32");
    const pm::ProjectLocation location = fake_location(temp, "kr32");

    // Empty options.target uses the document's target.
    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan defaulted =
        builder.plan(project, location, options);
    CHECK(defaulted.ok);
    if (defaulted.ok) {
        CHECK_EQ(defaulted.target, std::string("kr32"));
    }

    options.target = "kr216";
    const host::ProjectBuildPlan mismatch =
        builder.plan(project, location, options);
    CHECK(!mismatch.ok);
    CHECK(mismatch.commands.empty());
    CHECK(mismatch.diagnostics.contains(pm::DiagnosticCode::TargetMismatch));
    CHECK(mismatch.error.find("kr32") != std::string::npos);
    CHECK(mismatch.error.find("kr216") != std::string::npos);
}

// ---------------------------------------------------------------------------
// External command argv and trust
// ---------------------------------------------------------------------------

KRDBG_TEST(project_plan_expands_external_command_placeholders_without_a_shell) {
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    pm::Project project;
    project.target = "kr32";
    project.name = "external";
    pm::ExternalBuild build;
    build.command = {"cmake",
                     "-DKRC=<krc>",
                     "-DKRLD=<krld>",
                     "-DSYSROOT=<sysroot>",
                     "-P",
                     "build.cmake"};
    build.image = "build/stng.kr32";
    project.build = build;
    const pm::ProjectLocation location = fake_location(temp, "kr32");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan =
        builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK(plan.external);
    CHECK(plan.requires_confirmation);
    CHECK(!plan.has_kernel());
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
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    pm::Project project;
    project.target = "kr32";
    project.name = "external";
    pm::ExternalBuild build;
    // A command that would create a marker; the refusal must leave it absent.
    build.command = {"cmake", "-E", "touch", "ran.txt"};
    build.image = "ran.kr32";
    project.build = build;
    const pm::ProjectLocation location = fake_location(temp, "kr32");

    host::ProjectBuildOptions options;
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
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr32");
    project.sources = {"main.c"};
    pm::ExternalBuild build;
    build.command = {"cmake", "-P", "build.cmake"};
    build.image = "build/app.kr32";
    project.build = build;
    const pm::ProjectLocation location = fake_location(temp, "kr32");

    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan external = builder.plan(
        project, location, options, host::ProjectBuildMode::External);
    CHECK(external.ok);
    CHECK(external.external);
    const host::ProjectBuildPlan native = builder.plan(
        project, location, options, host::ProjectBuildMode::Native);
    CHECK(native.ok);
    CHECK(!native.external);
    // Auto prefers the document's command.
    const host::ProjectBuildPlan automatic =
        builder.plan(project, location, options);
    CHECK(automatic.ok);
    CHECK(automatic.external);
}

// ---------------------------------------------------------------------------
// Discovery and loading
// ---------------------------------------------------------------------------

KRDBG_TEST(project_load_discovers_a_folder_a_file_and_the_working_directory) {
    TempDir temp;
    write_project_document(
        temp, "kr32", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr32",
  "name": "discovered",
  "sources": ["main.c"]
})json");
    const host::ProjectLoad folder = host::load_project(temp.text());
    CHECK(folder.ok);
    if (folder.ok) {
        CHECK(!folder.legacy);
        CHECK_EQ(folder.location.root, temp.text());
        CHECK_EQ(folder.location.file, temp.child("project.kr32proj"));
        CHECK_EQ(folder.project.name, std::string("discovered"));
        CHECK_EQ(folder.project.target, std::string("kr32"));
    }
    const host::ProjectLoad file =
        host::load_project(temp.child("project.kr32proj"));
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

    // ProjectBuilder::load_project resolves the target catalog from the sysroot,
    // applies catalog defaults and validates the model against it.
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (have_catalogs) {
        const host::ProjectBuilder builder(paths);
        const host::ProjectLoad validated = builder.load_project(temp.text());
        CHECK(validated.ok);
        if (validated.ok) {
            CHECK_EQ(validated.project.selections.single("runtime"),
                     std::string("standard"));
            CHECK_EQ(validated.project.optimization, std::string("-O2"));
            CHECK(!validated.project.listings);
        }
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
        temp, "kr32", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr32",
  "name": "load-only",
  "sources": ["main.c"]
})json");
    const host::ProjectLoad loaded =
        host::load_project("", fs::path(temp.text()));
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    const std::string image = pm::resolve_relative_path(
        loaded.location.root,
        pm::resolve_output(loaded.project, loaded.location.root));
    CHECK_EQ(image, temp.child(".krdbg/build/kr32/debug/load-only.kr32"));
}

KRDBG_TEST(project_load_returns_a_v1_document_read_only_without_a_catalog) {
    TempDir temp;
    write_project_document(
        temp, "kr32", R"json({
  "format": "krproj",
  "version": 1,
  "name": "legacy",
  "sources": ["main.c"],
  "targets": {"kr32": {}}
})json");
    // A legacy file is the `.krproj` sibling, not the v2 target-extension file.
    fs::remove(temp.path / "project.kr32proj");
    temp.write("project.krproj", R"json({
  "format": "krproj",
  "version": 1,
  "name": "legacy",
  "sources": ["main.c"],
  "targets": {"kr32": {}}
})json");
    const host::ToolchainPaths paths = write_fake_toolchain(temp);
    const host::ProjectBuilder builder(paths);
    const host::ProjectLoad loaded = builder.load_project(temp.text());
    CHECK(loaded.ok);
    CHECK(loaded.legacy);
    if (loaded.ok) {
        CHECK_EQ(loaded.legacy_project.name, std::string("legacy"));
        CHECK(loaded.project.target.empty());
    }
    // The migration choice list names the legacy target.
    CHECK(pm::legacy_target_choices(loaded.legacy_project) ==
          std::vector<std::string>({"kr32"}));
}

// The checked-in StartrekNG v2 projects are the real multi-unit fixture: a
// kr232 native project with the external build.cmake pilot beside it.

namespace {

fs::path stng_project_root() {
    return fs::path(KRDBG_SOURCE_ROOT).parent_path() / "vm" / "kr232" /
           "examples" / "stng";
}

bool have_stng_project() {
    std::error_code code;
    return fs::is_regular_file(stng_project_root() / "startrekng.kr232proj",
                               code) &&
           !code;
}

} // namespace

KRDBG_TEST(project_stng_v2_manifest_loads_with_catalog_defaults) {
    if (!have_stng_project()) {
        return;
    }
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const host::ProjectLoad loaded =
        builder.load_project(stng_project_root().generic_string());
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    CHECK(!loaded.legacy);
    CHECK_EQ(loaded.project.target, std::string("kr232"));
    CHECK_EQ(loaded.project.name, std::string("startrekng"));
    CHECK_EQ(loaded.project.sources.size(), 11U);
    CHECK_EQ(loaded.project.optimization, std::string("-O2"));
    CHECK(!loaded.project.listings);
    CHECK(loaded.project.far_calls);
    CHECK_EQ(loaded.project.entry, std::string("_start"));
    CHECK_EQ(loaded.project.base, std::string("0x200"));
    // Catalog defaults fill the omitted runtime and library groups; the document
    // selects no kernel.
    CHECK_EQ(loaded.project.selections.for_group("runtime"),
             std::vector<std::string>({"standard"}));
    CHECK(loaded.project.selections.for_group("libraries") ==
          std::vector<std::string>({"cons", "display", "fb", "gfx", "input",
                                    "syscall6"}));
    CHECK(loaded.project.selections.for_group("kernel").empty());
    CHECK(loaded.project.build.has_value());
    if (loaded.project.build.has_value()) {
        CHECK_EQ(loaded.project.build->image, std::string("build/stng.kr232"));
    }
}

KRDBG_TEST(project_stng_v2_external_and_native_plans_agree_on_inputs) {
    if (!have_stng_project()) {
        return;
    }
    TempDir temp;
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const host::ProjectLoad loaded =
        builder.load_project(stng_project_root().generic_string());
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    host::ProjectBuildOptions options;
    // Auto prefers the document's build.cmake pilot; it still asks for trust.
    const host::ProjectBuildPlan external =
        builder.plan(loaded.project, loaded.location, options);
    CHECK(external.ok);
    if (external.ok) {
        CHECK(external.external);
        CHECK(external.requires_confirmation);
        CHECK(external.image ==
              fs::path(loaded.location.root) / "build" / "stng.kr232");
        CHECK(command_of_kind(external, "external") != nullptr);
        CHECK(command_of_kind(external, "link") == nullptr);
    }

    // Native mode plans the eleven units plus the catalog runtime/library units;
    // the project's far-calls setting reaches every program compile.
    const host::ProjectBuildPlan native = builder.plan(
        loaded.project, loaded.location, options, host::ProjectBuildMode::Native);
    CHECK(native.ok);
    if (!native.ok) {
        return;
    }
    CHECK(!native.external);
    CHECK(!native.requires_confirmation);
    CHECK_EQ(native.target, std::string("kr232"));
    CHECK_EQ(native.units.size(), 11U);
    CHECK_EQ(native.runtime_item, std::string("standard"));
    CHECK(native.library_items ==
          std::vector<std::string>({"cons", "display", "fb", "gfx", "input",
                                    "syscall6"}));
    CHECK(!native.has_kernel());
    CHECK_EQ(native.image,
             fs::path(loaded.location.root) / ".krdbg" / "build" / "kr232" /
                 "debug" / "stng.kr232");
    CHECK_EQ(native.build_directory,
             fs::path(loaded.location.root) / ".krdbg" / "build" / "kr232" /
                 "debug");
    const auto compiles = commands_of_kind(native, "compile");
    // 11 program units + the standard runtime crt0.s + all 7 default library
    // units. project.far_calls makes every catalog source unit, assembly
    // included (crt0.s, display_call.s, syscall6.s), compile through krc with
    // --far-calls rather than linking the .s directly.
    CHECK_EQ(compiles.size(), 19U);
    for (const host::ProjectCommand* compile : compiles) {
        CHECK(has_token(compile->argv, "--target=kr232"));
        CHECK(has_token(compile->argv,
                        "--sysroot=" + paths.sysroot.generic_string()));
        CHECK(has_token(compile->argv, "--far-calls"));
    }
    for (const std::string& unit : native.units) {
        bool found = false;
        for (const host::ProjectCommand* compile : compiles) {
            found = found || compile->unit == unit;
        }
        CHECK(found);
    }
    const host::ProjectCommand* link = command_of_kind(native, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv, "--target=kr232"));
        CHECK(has_token(link->argv, "--entry=_start"));
        CHECK(has_token(link->argv, "--base=0x200"));
        CHECK(has_token(link->argv, "--gc-sections"));
        CHECK(has_token(link->argv,
                        "--source-root=" + loaded.location.root));
        CHECK(has_token(link->argv, "--map=" +
                                         native.map.generic_string()));
    }
}

// ---------------------------------------------------------------------------
// Executed builds (need an installed toolchain with catalogs)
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
    // The builder resolves the target catalog from the installed prefix; an
    // older prefix without catalogs cannot run these rows.
    std::error_code code;
    if (!fs::is_directory(paths.prefix / "share" / "krc" / "targets", code) ||
        code) {
        return std::nullopt;
    }
    return paths;
}

void write_multi_unit_project(const TempDir& temp, std::string_view target) {
    temp.write("main.c",
               "int util(void);\n"
               "int main(void) { return util(); }\n");
    temp.write("util.c", "int util(void) { return 7; }\n");
    temp.write(std::string("project.") + std::string(target) + "proj",
               std::string(R"json({
  "format": "krproj",
  "version": 2,
  "target": ")json") +
                   std::string(target) + R"json(",
  "name": "multi",
  "sources": ["main.c", "util.c"],
  "listings": true
})json");
}

host::ProjectBuildOptions build_options_for(std::string_view root) {
    host::ProjectBuildOptions options;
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
        return;  // no installed prefix with catalogs in this configure
    }
    TempDir temp;
    write_multi_unit_project(temp, "kr32");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult built =
        builder.build(temp.text(), build_options_for(temp.text()));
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
        if (artifact.kind == "image" || artifact.kind == "map" ||
            artifact.kind == "kernel" || artifact.kind == "kernel-map") {
            CHECK(fs::file_size(artifact.path, code) > 0U);
            CHECK(!code);
        }
    }
    std::error_code image_code;
    CHECK(fs::file_size(built.image, image_code) > 0U);
    CHECK(!image_code);
    // Four compiles: two runtime C units and the two program units, then link.
    CHECK_EQ(built.commands.size(), 5U);
    if (built.commands.size() == 5U) {
        CHECK(has_token(built.commands[0], "-c"));
        CHECK(has_token(built.commands[0],
                        catalog_asset(*toolchain, "kr32",
                                      "runtime/display.c")));
        CHECK(has_token(built.commands[1],
                        catalog_asset(*toolchain, "kr32",
                                      "runtime/libc.c")));
        CHECK(has_token(built.commands[2], temp.child("main.c")));
        CHECK(has_token(built.commands[3], temp.child("util.c")));
        CHECK(has_token(built.commands[4], "--target=kr32"));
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
    TempDir kr32_temp;
    TempDir kr216_temp;
    TempDir kr232_temp;
    write_multi_unit_project(kr32_temp, "kr32");
    write_multi_unit_project(kr216_temp, "kr216");
    write_multi_unit_project(kr232_temp, "kr232");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult kr32 =
        builder.build(kr32_temp.text(), build_options_for(kr32_temp.text()));
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    const std::string kr32_bytes = read_text(kr32.image);
    CHECK(kr32.image.extension() == ".kr32");
    CHECK(fs::exists(kr32.image));
    // The other machines build the same source tree into their own directory
    // and image, leaving the kr32 image byte-identical.
    const host::ProjectBuildResult kr216 =
        builder.build(kr216_temp.text(), build_options_for(kr216_temp.text()));
    CHECK(kr216.ok);
    if (kr216.ok) {
        CHECK(kr216.image.extension() == ".kr216");
        CHECK(kr216.image != kr32.image);
        CHECK(kr216.plan.build_directory != kr32.plan.build_directory);
        CHECK_EQ(read_text(kr32.image), kr32_bytes);
        std::error_code code;
        CHECK(fs::exists(kr216_temp.path / ".krdbg" / "build" / "kr216" /
                             "debug" / "obj" / "main.kro",
                         code));
        CHECK(!code);
    }
    const host::ProjectBuildResult kr232 =
        builder.build(kr232_temp.text(), build_options_for(kr232_temp.text()));
    CHECK(kr232.ok);
    if (kr232.ok) {
        CHECK(kr232.image.extension() == ".kr232");
        CHECK(kr232.plan.build_directory ==
              kr232_temp.path / ".krdbg" / "build" / "kr232" / "debug");
        CHECK_EQ(read_text(kr32.image), kr32_bytes);
        std::error_code code;
        CHECK(fs::exists(kr232.image, code));
        CHECK(!code);
    }
}

// The KR216 printf catalog group both selects the formatter source unit and
// changes the linked image: an omitted printf selection defaults to Standard,
// an explicit printf-minimal selection links the compact unit, and the same
// printf-using program is smaller with Minimal.
KRDBG_TEST(project_builder_kr216_printf_minimal_links_a_smaller_image) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir standard_temp;
    TempDir minimal_temp;
    const char* const source =
        "#include <stdio.h>\n"
        "int main(void) {\n"
        "    printf(\"m=%d,%s\\n\", 7, \"ok\");\n"
        "    printf(\"[%05d]\\n\", 7);\n"
        "    return 0;\n"
        "}\n";
    standard_temp.write("main.c", source);
    standard_temp.write("project.kr216proj", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr216",
  "name": "printf-standard-profile",
  "sources": ["main.c"]
})json");
    minimal_temp.write("main.c", source);
    minimal_temp.write("project.kr216proj", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr216",
  "name": "printf-minimal-profile",
  "sources": ["main.c"],
  "selections": {"runtime": "standard", "printf": "printf-minimal"}
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult standard = builder.build(
        standard_temp.text(), build_options_for(standard_temp.text()));
    const host::ProjectBuildResult minimal = builder.build(
        minimal_temp.text(), build_options_for(minimal_temp.text()));
    CHECK(standard.ok);
    CHECK(minimal.ok);
    if (!standard.ok || !minimal.ok) {
        std::fprintf(stderr, "standard: %s\n%s\nminimal: %s\n%s\n",
                     standard.error.c_str(), standard.log.c_str(),
                     minimal.error.c_str(), minimal.log.c_str());
        return;
    }
    CHECK(standard.plan.library_items ==
          std::vector<std::string>({"printf-standard"}));
    CHECK(minimal.plan.library_items ==
          std::vector<std::string>({"printf-minimal"}));
    std::error_code standard_error;
    std::error_code minimal_error;
    const auto standard_size = fs::file_size(standard.image, standard_error);
    const auto minimal_size = fs::file_size(minimal.image, minimal_error);
    CHECK(!standard_error);
    CHECK(!minimal_error);
    if (!standard_error && !minimal_error) {
        CHECK(minimal_size < standard_size);
    }
}

// A kr232 standard-runtime program that needs malloc leaves the package-only
// link unresolved; the catalog's fallback item ("full") replaces the runtime
// units, recompiles the selected library and program units wide, and links the
// image. The failed probe is not left in the visible log.
KRDBG_TEST(project_builder_kr232_standard_falls_back_to_full_runtime) {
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
        temp, "kr232", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "name": "runtime-retry",
  "sources": ["main.c"]
})json");
    const host::ProjectBuilder builder(*toolchain);
    host::ProjectBuildOptions options = build_options_for(temp.text());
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
    CHECK_EQ(built.plan.runtime_item, std::string("standard"));
    std::error_code code;
    CHECK(fs::exists(built.image, code));
    CHECK(!code);
    CHECK(fs::file_size(built.image, code) > 0U);
    CHECK(!code);
    CHECK(built.log.find("undefined symbol") == std::string::npos);
    // The retry compiled the full runtime item's units wide, overwriting the
    // planned pattern objects and recompiling the program unit wide as well.
    CHECK(fs::is_regular_file(
        built.plan.build_directory / "runtime" / "runtime-libc_full.kro",
        code));
    CHECK(!code);
    CHECK(fs::is_regular_file(
        built.plan.build_directory / "runtime" / "runtime-fileio_full.kro",
        code));
    CHECK(!code);
    bool saw_libc_full = false;
    bool saw_far_calls = false;
    bool saw_krld = false;
    bool all_links_gc = true;
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_libc_full =
                saw_libc_full ||
                argument.find("runtime-libc_full.kro") != std::string::npos;
        }
        if (has_token(command, "--far-calls")) {
            saw_far_calls = true;
        }
        if (command.empty() ||
            command.front().find("krld") == std::string::npos) {
            continue;
        }
        saw_krld = true;
        all_links_gc =
            all_links_gc && has_token(command, "--gc-sections");
    }
    CHECK(saw_libc_full);
    CHECK(saw_far_calls);
    CHECK(saw_krld);
    CHECK(all_links_gc);
    CHECK(built.cache.manifest_discarded);
}

// putchar lives in the full runtime item (fileio_full.s); the fallback links the
// complete catalog fallback item, so libc_full is compiled and linked too.
KRDBG_TEST(project_builder_kr232_putchar_falls_back_to_the_full_item) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "int putchar(int ch);\n"
               "int main(void) { putchar('A'); return 7; }\n");
    write_project_document(
        temp, "kr232", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "name": "putchar-retry",
  "sources": ["main.c"]
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult built =
        builder.build(temp.text(), build_options_for(temp.text()));
    CHECK(built.ok);
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    std::error_code code;
    CHECK(fs::exists(built.image, code));
    CHECK(!code);
    CHECK(fs::is_regular_file(
        built.plan.build_directory / "runtime" / "runtime-fileio_full.kro",
        code));
    CHECK(!code);
    CHECK(fs::is_regular_file(
        built.plan.build_directory / "runtime" / "runtime-libc_full.kro",
        code));
    CHECK(!code);
    // The failed standard probe and the retry are internal; the visible log
    // must not carry the probe's unresolved-symbol failure.
    CHECK(built.log.find("undefined symbol") == std::string::npos);
    CHECK(built.cache.manifest_discarded);
    bool saw_fileio = false;
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_fileio =
                saw_fileio ||
                argument.find("runtime-fileio_full.kro") != std::string::npos;
        }
    }
    CHECK(saw_fileio);
}

KRDBG_TEST(project_builder_kr232_runtime_fallback_honours_gc_opt_out) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir default_temp;
    TempDir opt_out_temp;
    for (TempDir* temp : {&default_temp, &opt_out_temp}) {
        temp->write(
            "main.c",
            "extern char *strcpy(char *destination, const char *source);\n"
            "static char buffer[32];\n"
            "int main(void) { strcpy(buffer, \"startrek\"); return buffer[0]; }\n");
        write_project_document(
            *temp, "kr232", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "name": "runtime-retry-opt-out",
  "sources": ["main.c"]
})json");
    }
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult defaulted = builder.build(
        default_temp.text(), build_options_for(default_temp.text()));
    CHECK(defaulted.ok);
    if (!defaulted.ok) {
        return;
    }
    host::ProjectBuildOptions opted_out =
        build_options_for(opt_out_temp.text());
    opted_out.gc_sections = false;
    const host::ProjectBuildResult no_gc =
        builder.build(opt_out_temp.text(), opted_out);
    CHECK(no_gc.ok);
    if (!no_gc.ok) {
        return;
    }
    const auto links = [](const host::ProjectBuildResult& result,
                          bool& saw_link, bool& all_gc) {
        saw_link = false;
        all_gc = true;
        for (const std::vector<std::string>& command : result.commands) {
            if (command.empty() ||
                command.front().find("krld") == std::string::npos) {
                continue;
            }
            saw_link = true;
            all_gc = all_gc && has_token(command, "--gc-sections");
        }
    };
    bool default_link = false;
    bool default_gc = false;
    links(defaulted, default_link, default_gc);
    CHECK(default_link);
    CHECK(default_gc);
    bool opt_out_link = false;
    bool opt_out_gc = false;
    links(no_gc, opt_out_link, opt_out_gc);
    CHECK(opt_out_link);
    CHECK(!opt_out_gc);
    CHECK(no_gc.log.find("undefined symbol") == std::string::npos);
    std::error_code size_error;
    const auto default_size =
        fs::file_size(defaulted.image, size_error);
    CHECK(!size_error);
    size_error.clear();
    const auto opt_out_size = fs::file_size(no_gc.image, size_error);
    CHECK(!size_error);
    CHECK(opt_out_size > default_size);
}

KRDBG_TEST(project_builder_kr216_gc_opt_out_is_executed) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c", "int main(void) { return 0; }\n");
    write_project_document(
        temp, "kr216", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr216",
  "name": "kr216-gc-opt-out",
  "sources": ["main.c"]
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options = build_options_for(temp.text());
    const host::ProjectBuildResult defaulted =
        builder.build(temp.text(), options);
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
    const auto default_size = fs::file_size(defaulted.image, size_error);
    CHECK(!size_error);

    host::ProjectBuildOptions opted_out = options;
    opted_out.gc_sections = false;
    const host::ProjectBuildResult no_gc =
        builder.build(temp.text(), opted_out);
    CHECK(no_gc.ok);
    if (!no_gc.ok) {
        return;
    }
    CHECK(!link_has_gc(no_gc));
    size_error.clear();
    const auto no_gc_size = fs::file_size(no_gc.image, size_error);
    CHECK(!size_error);
    CHECK(no_gc_size > default_size);
}

// A kr232 project with the catalog's minimal boot kernel builds a kernel image
// and map under <build>/kernel alongside the program image.
KRDBG_TEST(project_builder_kr232_builds_the_catalog_kernel_pair) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c", "int main(void) { return 0; }\n");
    write_project_document(
        temp, "kr232", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "name": "kernel-pair",
  "sources": ["main.c"],
  "selections": {"kernel": "minimal"}
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult built =
        builder.build(temp.text(), build_options_for(temp.text()));
    CHECK(built.ok);
    if (!built.ok) {
        CHECK_EQ(built.error, std::string{});
        return;
    }
    const fs::path kernel_directory =
        built.plan.build_directory / "kernel";
    CHECK(built.plan.has_kernel());
    CHECK_EQ(built.plan.kernel_item, std::string("minimal"));
    CHECK_EQ(built.kernel, kernel_directory / "minimal.kr232");
    CHECK_EQ(built.kernel_map.generic_string(),
             built.kernel.generic_string() + ".map");
    std::error_code code;
    CHECK(fs::is_regular_file(built.image, code));
    CHECK(!code);
    CHECK(fs::is_regular_file(built.kernel, code));
    CHECK(!code);
    CHECK(fs::is_regular_file(built.kernel_map, code));
    CHECK(!code);
    CHECK(fs::file_size(built.kernel, code) > 0U);
    CHECK(!code);
    CHECK(has_artifact(built.plan, "kernel",
                       built.kernel.generic_string()));
    CHECK(has_artifact(built.plan, "kernel-map",
                       built.kernel_map.generic_string()));
    // The kernel link stays separate from the program link.
    const host::ProjectCommand* kernel_link =
        command_of_kind(built.plan, "kernel-link");
    CHECK(kernel_link != nullptr);
    if (kernel_link != nullptr) {
        CHECK(has_token(kernel_link->argv, "--entry=_start"));
        CHECK(has_token(kernel_link->argv,
                        "--map=" + built.kernel_map.generic_string()));
        CHECK(!has_token(kernel_link->argv, "--base="));
        for (const std::string& argument : kernel_link->argv) {
            CHECK(argument.find("/obj/main.kro") == std::string::npos);
            CHECK(argument.find("runtime-") == std::string::npos);
        }
    }
    const host::ProjectCommand* link = command_of_kind(built.plan, "link");
    CHECK(link != nullptr);
    if (link != nullptr) {
        // With the project's base empty, the kernel pair's user image is based at
        // the catalog's user RAM region (0x08000000); the loader requires it.
        CHECK(has_token(link->argv, "--base=0x08000000"));
        for (const std::string& argument : link->argv) {
            CHECK(argument.find("kernel/obj/") == std::string::npos);
            CHECK(argument.find("kernel/minimal.kr232") == std::string::npos);
        }
    }
}

KRDBG_TEST(project_builder_runs_a_confirmed_external_command_with_placeholders) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c", "int main(void) { return 0; }\n");
    // The recipe is an argv array with toolchain placeholders, run with the
    // project root as working directory. It compiles the program and the kr32
    // catalog runtime (libc.c/display.c) and links the runtime sources in the
    // catalog's order, producing the declared image.
    temp.write("build.cmake", R"cmake(
file(MAKE_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build")
set(RUNTIME "${SYSROOT}/../targets/kr32/runtime")
execute_process(
    COMMAND "${KRC}" -c --target=kr32 --sysroot=${SYSROOT}
            "${RUNTIME}/display.c" -o "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/display.kro"
    RESULT_VARIABLE compiled)
if(NOT compiled EQUAL 0)
    message(FATAL_ERROR "krc failed on display.c")
endif()
execute_process(
    COMMAND "${KRC}" -c --target=kr32 --sysroot=${SYSROOT}
            "${RUNTIME}/libc.c" -o "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/libc.kro"
    RESULT_VARIABLE compiled)
if(NOT compiled EQUAL 0)
    message(FATAL_ERROR "krc failed on libc.c")
endif()
execute_process(
    COMMAND "${KRC}" -c --target=kr32 --sysroot=${SYSROOT}
            "${CMAKE_CURRENT_LIST_DIR}/main.c" -o "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/main.kro"
    RESULT_VARIABLE compiled)
if(NOT compiled EQUAL 0)
    message(FATAL_ERROR "krc failed on main.c")
endif()
execute_process(
    COMMAND "${KRLD}" --target=kr32
            "${RUNTIME}/crt0.s" "${RUNTIME}/fileio.s" "${RUNTIME}/eh.s"
            "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/display.kro"
            "${RUNTIME}/display_call.s"
            "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/libc.kro"
            "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/main.kro"
            -o "${CMAKE_CURRENT_LIST_DIR}/.krdbg/build/external.kr32"
            --entry=_start
    RESULT_VARIABLE linked)
if(NOT linked EQUAL 0)
    message(FATAL_ERROR "krld failed")
endif()
)cmake");
    write_project_document(
        temp, "kr32", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr32",
  "name": "external",
  "sources": [],
  "build": {
    "kind": "external",
    "command": ["cmake", "-DKRC=<krc>", "-DKRLD=<krld>",
                "-DSYSROOT=<sysroot>", "-DLEVEL=-O2", "-P", "build.cmake"],
    "image": ".krdbg/build/external.kr32"
  }
})json");
    const host::ProjectBuilder builder(*toolchain);
    host::ProjectBuildOptions options = build_options_for(temp.text());
    options.external_command_confirmed = true;
    const host::ProjectBuildResult built = builder.build(
        temp.text(), options, host::ProjectBuildMode::External);
    CHECK(built.ok);
    if (!built.ok) {
        std::cerr << built.error << "\n" << built.log << "\n";
        CHECK_EQ(built.error, std::string{});
        return;
    }
    CHECK_EQ(built.commands.size(), 1U);
    if (!built.commands.empty()) {
        const std::vector<std::string>& argv = built.commands.front();
        CHECK_EQ(argv.front(), std::string("cmake"));
        CHECK(has_token(argv, "-DKRC=" + toolchain->krc.generic_string()));
        CHECK(has_token(argv, "-DKRLD=" + toolchain->krld.generic_string()));
        CHECK(has_token(argv,
                        "-DSYSROOT=" + toolchain->sysroot.generic_string()));
        for (const std::string& argument : argv) {
            CHECK(argument.find('<') == std::string::npos);
        }
    }
    CHECK(fs::exists(built.image));
    CHECK(built.image == temp.path / ".krdbg" / "build" / "external.kr32");
    CHECK(!built.plan.has_kernel());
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
// Object cache and clean
// ---------------------------------------------------------------------------
//
// The executed rows need the installed toolchain; like the other host rows they
// return early without KRDBG_KRC_PREFIX. The key coverage and clean rows need no
// toolchain.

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

std::string keys_text(const host::ProjectBuildResult& result) {
    std::string text;
    for (const auto& [unit, key] : sorted_cache_keys(result)) {
        text += unit + "=" + key + ";";
    }
    return text;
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
    write_multi_unit_project(temp, "kr32");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());

    const auto cold_start = std::chrono::steady_clock::now();
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    const auto cold_end = std::chrono::steady_clock::now();
    CHECK(cold.ok);
    if (!cold.ok) {
        CHECK_EQ(cold.error, std::string{});
        return;
    }
    // A cold build has no manifest: every compile runs and every key is recorded.
    // The plan has four compiles: two runtime C units and the two program units.
    CHECK(cold.cache.enabled);
    CHECK(!cold.cache.manifest_found);
    CHECK(!cold.cache.manifest_valid);
    CHECK(!cold.cache.corrupt);
    CHECK(!cold.cache.invalidated);
    CHECK_EQ(cold.cache.units, 4U);
    CHECK_EQ(cold.cache.reused, 0U);
    CHECK_EQ(cold.cache.compiled, 4U);
    CHECK_EQ(cold.commands.size(), 5U);  // four compiles and the link
    CHECK_EQ(cold.cache.entries.size(), 4U);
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
    const std::string cold_keys = keys_text(cold);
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
                  << " ms (4 compiles + link), warm build "
                  << elapsed_milliseconds(cold_end, warm_end)
                  << " ms (link only)\n";
    }
    // A warm build reuses every unchanged object: only the link runs.
    CHECK(warm.cache.manifest_found);
    CHECK(warm.cache.manifest_valid);
    CHECK(!warm.cache.corrupt);
    CHECK(!warm.cache.invalidated);
    CHECK_EQ(warm.cache.reused, 4U);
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
    CHECK_EQ(keys_text(warm), cold_keys);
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
        CHECK_EQ(rebuilt.commands.size(), 5U);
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
    write_multi_unit_project(temp, "kr32");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());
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

    // A changed source recompiles only that unit: the other objects are reused.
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
    CHECK_EQ(source_changed.cache.reused, 3U);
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
    project.defines = {"FEATURE=1"};
    const host::ProjectBuildResult defines_changed =
        builder.build(project, loaded.location, options);
    CHECK(defines_changed.ok);
    if (defines_changed.ok) {
        CHECK(defines_changed.cache.invalidated);
        CHECK(!defines_changed.cache.corrupt);
        CHECK_EQ(defines_changed.cache.reused, 0U);
        CHECK_EQ(defines_changed.cache.compiled, 4U);
    }

    // A changed optimization does the same.
    project.defines.clear();
    project.optimization = "-O1";
    const host::ProjectBuildResult level_changed =
        builder.build(project, loaded.location, options);
    CHECK(level_changed.ok);
    if (level_changed.ok) {
        CHECK(level_changed.cache.invalidated);
        CHECK_EQ(level_changed.cache.reused, 0U);
        CHECK_EQ(level_changed.cache.compiled, 4U);
    }

    // Back to the recorded -O2 build with the original source: the manifest from
    // the -O1 build does not match, so the next -O2 build is cold again; the one
    // after it is a hit.
    project.optimization = "-O2";
    temp.write("main.c",
               "int util(void);\n"
               "int main(void) { return util(); }\n");
    const host::ProjectBuildResult rebuilt =
        builder.build(project, loaded.location, options);
    CHECK(rebuilt.ok);
    if (rebuilt.ok) {
        CHECK_EQ(rebuilt.cache.reused, 0U);
        CHECK_EQ(rebuilt.cache.compiled, 4U);
    }
    const host::ProjectBuildResult hit =
        builder.build(project, loaded.location, options);
    CHECK(hit.ok);
    if (hit.ok) {
        CHECK_EQ(hit.cache.reused, 4U);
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
        temp, "kr32", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr32",
  "name": "with-include",
  "sources": ["main.c", "util.c"],
  "include_paths": ["include"]
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK_EQ(warm.cache.reused, 4U);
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
        CHECK_EQ(header_changed.cache.compiled, 4U);
    }
}

KRDBG_TEST(project_builder_cache_falls_back_on_corrupt_objects_and_manifest) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp, "kr32");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());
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
    CHECK_EQ(garbage.cache.compiled, 4U);
    CHECK_EQ(garbage.commands.size(), 5U);  // full rebuild
    std::error_code code;
    CHECK(fs::file_size(main_object, code) > 15U);
    CHECK(!code);
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK(!warm.cache.corrupt);
        CHECK_EQ(warm.cache.reused, 4U);
    }

    // An empty object is corruption too.
    overwrite_file(main_object, "");
    const host::ProjectBuildResult empty = builder.build(temp.text(), options);
    CHECK(empty.ok);
    if (empty.ok) {
        CHECK(empty.cache.corrupt);
        CHECK_EQ(empty.cache.reused, 0U);
        CHECK_EQ(empty.cache.compiled, 4U);
    }

    // A missing object is corruption.
    fs::remove(main_object, code);
    CHECK(!code);
    const host::ProjectBuildResult missing = builder.build(temp.text(), options);
    CHECK(missing.ok);
    if (missing.ok) {
        CHECK(missing.cache.corrupt);
        CHECK_EQ(missing.cache.reused, 0U);
        CHECK_EQ(missing.cache.compiled, 4U);
    }

    // A malformed extra line makes the manifest untrustworthy.
    append_file(manifest, "this line is not a record\n");
    const host::ProjectBuildResult malformed = builder.build(temp.text(), options);
    CHECK(malformed.ok);
    if (malformed.ok) {
        CHECK(malformed.cache.corrupt);
        CHECK(!malformed.cache.manifest_valid);
        CHECK_EQ(malformed.cache.reused, 0U);
        CHECK_EQ(malformed.cache.compiled, 4U);
    }

    // So does a wrong header, and the build rewrites a good manifest afterwards.
    overwrite_file(manifest, "not the object cache format\n");
    const host::ProjectBuildResult header = builder.build(temp.text(), options);
    CHECK(header.ok);
    if (header.ok) {
        CHECK(header.cache.corrupt);
        CHECK_EQ(header.cache.reused, 0U);
        CHECK_EQ(header.cache.compiled, 4U);
    }
    const host::ProjectBuildResult recovered = builder.build(temp.text(), options);
    CHECK(recovered.ok);
    if (recovered.ok) {
        CHECK(recovered.cache.manifest_valid);
        CHECK(!recovered.cache.corrupt);
        CHECK_EQ(recovered.cache.reused, 4U);
    }
}

KRDBG_TEST(project_builder_cache_invalidates_on_toolchain_identity) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp, "kr32");
    // A private prefix copy: the toolchain identity (binaries, sysroot tree and
    // the target catalogs beside it) is part of every key, so touching an
    // installed file invalidates the cache even when no compile input changed.
    const fs::path prefix_copy = temp.path / "prefix-copy";
    std::error_code copy_code;
    fs::copy(toolchain->prefix, prefix_copy,
             fs::copy_options::recursive, copy_code);
    CHECK(!copy_code);
    if (copy_code) {
        return;
    }
    host::ToolchainPaths copied = *toolchain;
    copied.prefix = prefix_copy;
    copied.krc =
        prefix_copy / toolchain->krc.lexically_relative(toolchain->prefix);
    copied.krld =
        prefix_copy / toolchain->krld.lexically_relative(toolchain->prefix);
    copied.sysroot = prefix_copy / "share" / "krc" / "sysroot";
    const host::ProjectBuilder builder(copied);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const std::string cold_image = read_text(cold.image);
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK_EQ(warm.cache.reused, 4U);
    }
    // Change a file the kr32 link does not consume. The sysroot tree identity
    // changes, so the conservative key changes and every unit recompiles.
    temp.write("prefix-copy/share/krc/sysroot/kr216/lib/probe.txt", "changed\n");
    const host::ProjectBuildResult changed = builder.build(temp.text(), options);
    CHECK(changed.ok);
    if (!changed.ok) {
        return;
    }
    CHECK(changed.cache.invalidated);
    CHECK(!changed.cache.corrupt);
    CHECK_EQ(changed.cache.reused, 0U);
    CHECK_EQ(changed.cache.compiled, 4U);
    CHECK_EQ(read_text(changed.image), cold_image);
    const host::ProjectBuildResult settled =
        builder.build(temp.text(), options);
    CHECK(settled.ok);
    if (settled.ok) {
        CHECK_EQ(settled.cache.reused, 4U);
    }
}

KRDBG_TEST(project_builder_cache_invalidates_on_catalog_change) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    write_multi_unit_project(temp, "kr32");
    // Work on a private prefix copy so the shared installed prefix is untouched.
    const fs::path prefix_copy = temp.path / "prefix-copy";
    std::error_code copy_code;
    fs::copy(toolchain->prefix, prefix_copy,
             fs::copy_options::recursive, copy_code);
    CHECK(!copy_code);
    if (copy_code) {
        return;
    }
    host::ToolchainPaths copied = *toolchain;
    copied.prefix = prefix_copy;
    copied.krc =
        prefix_copy / toolchain->krc.lexically_relative(toolchain->prefix);
    copied.krld =
        prefix_copy / toolchain->krld.lexically_relative(toolchain->prefix);
    copied.sysroot = prefix_copy / "share" / "krc" / "sysroot";
    const host::ProjectBuilder builder(copied);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());
    const host::ProjectBuildResult cold = builder.build(temp.text(), options);
    CHECK(cold.ok);
    if (!cold.ok) {
        return;
    }
    const std::string cold_image = read_text(cold.image);
    const host::ProjectBuildResult warm = builder.build(temp.text(), options);
    CHECK(warm.ok);
    if (warm.ok) {
        CHECK_EQ(warm.cache.reused, 4U);
    }
    // The catalog file and every asset beside it participate in the toolchain
    // identity: a changed catalog entry invalidates cached objects even though
    // the source text and sysroot tree are unchanged.
    append_file(prefix_copy / "share" / "krc" / "targets" / "kr32" /
                    "catalog.json",
                "\n");
    const host::ProjectBuildResult changed = builder.build(temp.text(), options);
    CHECK(changed.ok);
    if (!changed.ok) {
        return;
    }
    CHECK(changed.cache.invalidated);
    CHECK(!changed.cache.corrupt);
    CHECK_EQ(changed.cache.reused, 0U);
    CHECK_EQ(changed.cache.compiled, 4U);
    CHECK_EQ(read_text(changed.image), cold_image);
    const host::ProjectBuildResult settled =
        builder.build(temp.text(), options);
    CHECK(settled.ok);
    if (settled.ok) {
        CHECK_EQ(settled.cache.reused, 4U);
    }
}

KRDBG_TEST(project_builder_cache_discards_after_runtime_fallback) {
    const auto toolchain = installed_toolchain();
    if (!toolchain.has_value()) {
        return;
    }
    TempDir temp;
    temp.write("main.c",
               "void* malloc(unsigned long size);\n"
               "int main(void) { void* p = malloc(16); return p ? 0 : 1; }\n");
    write_project_document(
        temp, "kr232", R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "name": "retry",
  "sources": ["main.c"]
})json");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildOptions options =
        build_options_for(temp.text());
    const host::ProjectBuildResult first = builder.build(temp.text(), options);
    CHECK(first.ok);
    if (!first.ok) {
        return;
    }
    const fs::path manifest = first.plan.build_directory / "cache" /
                              "objects.txt";
    std::error_code code;
    // The standard-runtime link leaves malloc unresolved, so the build retried
    // with the catalog's full runtime item. That retry recompiled the program
    // and library units with wide calls, so the manifest it had written
    // describes the wrong bytes and must be gone: the next build is a full
    // rebuild, never a stale-object link.
    CHECK(first.cache.manifest_discarded);
    CHECK(!fs::exists(manifest, code));
    CHECK(!code);
    CHECK(fs::is_regular_file(
        first.plan.build_directory / "runtime" / "runtime-libc_full.kro", code));
    CHECK(!code);
    CHECK(fs::is_regular_file(
        first.plan.build_directory / "runtime" / "runtime-fileio_full.kro",
        code));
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
    write_multi_unit_project(temp, "kr32");
    const host::ProjectBuilder builder(*toolchain);
    const host::ProjectBuildResult kr32 =
        builder.build(temp.text(), build_options_for(temp.text()));
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    const fs::path kr32_directory =
        temp.path / ".krdbg" / "build" / "kr32" / "debug";
    CHECK_EQ(kr32.plan.build_directory, kr32_directory);
    std::error_code code;
    for (const char* name : {"obj/main.kro", "obj/main.lst", "obj/util.kro",
                             "obj/util.lst", "runtime/runtime-display.kro",
                             "runtime/runtime-display.lst",
                             "runtime/runtime-libc.kro",
                             "runtime/runtime-libc.lst",
                             "cache/objects.txt"}) {
        CHECK(fs::is_regular_file(kr32_directory / fs::path(name), code));
        CHECK(!code);
    }
    CHECK(fs::is_directory(kr32_directory / "runtime", code));
    CHECK(!code);
    CHECK_EQ(kr32.image, kr32_directory / "multi.kr32");
    CHECK_EQ(kr32.plan.map, kr32.image.generic_string() + ".map");
    CHECK(fs::is_regular_file(kr32.image, code));
    CHECK(!code);
    // Every manifest record names an object inside this target/config directory,
    // either a program object (obj/) or a compiled catalog unit (runtime/).
    const std::string manifest_text =
        read_text(kr32_directory / "cache" / "objects.txt");
    CHECK(manifest_text.rfind("krdbg-object-cache-1", 0) == 0U);
    std::size_t line_start = manifest_text.find('\n');
    CHECK(line_start != std::string::npos);
    const auto record_count = [&] {
        std::size_t count = 0;
        std::size_t position =
            line_start == std::string::npos ? 0 : line_start + 1;
        while (position < manifest_text.size()) {
            const std::size_t end = manifest_text.find('\n', position);
            const std::string line = manifest_text.substr(
                position, end == std::string::npos ? std::string::npos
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
                    CHECK(object.rfind("obj/", 0) == 0U ||
                          object.rfind("runtime/", 0) == 0U);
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
    CHECK_EQ(record_count, 4U);  // 2 runtime C units + 2 program units

    // Another target's project has its own directory and manifest; building it
    // does not invalidate the kr32 manifest, so a later kr32 build is still a
    // full hit.
    TempDir other;
    write_multi_unit_project(other, "kr216");
    const host::ProjectBuildResult kr216 =
        builder.build(other.text(), build_options_for(other.text()));
    CHECK(kr216.ok);
    if (kr216.ok) {
        CHECK(kr216.plan.build_directory ==
              other.path / ".krdbg" / "build" / "kr216" / "debug");
        CHECK(fs::is_regular_file(kr216.plan.build_directory / "cache" /
                                      "objects.txt",
                                  code));
        CHECK(!code);
        CHECK(fs::is_directory(kr216.plan.build_directory / "runtime", code));
        CHECK(!code);
    }
    const host::ProjectBuildResult again =
        builder.build(temp.text(), build_options_for(temp.text()));
    CHECK(again.ok);
    if (again.ok) {
        CHECK_EQ(again.cache.reused, 4U);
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
    write_multi_unit_project(temp, "kr32");
    // Clean is a filesystem action: no toolchain or catalog is needed.
    const host::ProjectBuilder builder(host::ToolchainPaths{});
    const pm::ProjectLocation location = fake_location(temp, "kr32");
    const pm::Project project = simple_project("kr32");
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
          ".krdbg/build/keep.txt", "main.c", "util.c", "project.kr32proj"}) {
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
    // An empty options.target uses the project's target.
    host::ProjectBuildOptions defaulted;
    const host::ProjectCleanResult default_clean =
        builder.clean(project, location, defaulted);
    CHECK(default_clean.ok);
    CHECK_EQ(default_clean.target, std::string("kr32"));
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

    // Unknown targets, target mismatches and unsafe configs are refused, not
    // resolved into paths.
    options.config = "debug";
    options.target = "kr16";
    const host::ProjectCleanResult unknown =
        builder.clean(project, location, options);
    CHECK(!unknown.ok);
    CHECK(unknown.error.find("unknown target") != std::string::npos);
    options.target = "kr216";
    const host::ProjectCleanResult mismatch =
        builder.clean(project, location, options);
    CHECK(!mismatch.ok);
    CHECK(mismatch.error.find("does not match") != std::string::npos);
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
    write_multi_unit_project(temp, "kr32");
    const host::ProjectBuilder builder(host::ToolchainPaths{});
    const pm::ProjectLocation location = fake_location(temp, "kr32");
    pm::Project project = simple_project("kr32");
    project.build_root = "../team-project-cache-escape";
    host::ProjectBuildOptions options;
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

// G-263(d): the project builder reads the layered catalog. User-overlay assets
// resolve under the user overlay's directory and project-overlay assets resolve
// under the project root; selection ids come from the merged catalog.
KRDBG_TEST(project_plan_layers_user_and_project_catalog_overlays) {
    TempDir temp;
    host::ToolchainPaths paths = flags_toolchain(temp);
    paths.user_config_directory = temp.path / "user-config";
    temp.write("user-config/targets/kr232/runtime/userlib.c", "int userlib;\n");
    temp.write("vendor/local.c", "int local_runtime;\n");
    temp.write("vendor/projlib.c", "int projlib;\n");
    temp.write("user-config/targets/kr232/overlay.json",
               R"json({"format":"krdbg-target-catalog-overlay","version":1,"target":"kr232",
                 "groups":[{"id":"libraries","items":[
                   {"id":"userlib","label":"User lib",
                    "units":[{"path":"runtime/userlib.c","kind":"source"}]}]}]})json");
    temp.write(".krdbg/targets/kr232/overlay.json",
               R"json({"format":"krdbg-target-catalog-overlay","version":1,"target":"kr232",
                 "groups":[
                   {"id":"runtime","items":[
                     {"id":"local","label":"Local runtime",
                      "units":[{"path":"vendor/local.c","kind":"source"}]}]},
                   {"id":"libraries","items":[
                     {"id":"projlib","label":"Project lib",
                      "units":[{"path":"vendor/projlib.c","kind":"source"}]}]}
                 ]})json");

    const host::ProjectBuilder builder(paths);
    pm::Project project = simple_project("kr232");
    project.selections.set_single("runtime", "local");
    project.selections.set("libraries", {"userlib", "projlib"});
    const pm::ProjectLocation location = fake_location(temp, "kr232");
    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan = builder.plan(project, location, options);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK_EQ(plan.runtime_item, std::string("local"));
    CHECK(plan.library_items ==
          std::vector<std::string>({"userlib", "projlib"}));
    CHECK_EQ(plan.runtime_inputs.size(), static_cast<std::size_t>(1));
    CHECK_EQ(plan.library_inputs.size(), static_cast<std::size_t>(2));

    const auto compiles = commands_of_kind(plan, "compile");
    const auto compile_for = [&compiles](std::string_view unit)
        -> const host::ProjectCommand* {
        for (const host::ProjectCommand* compile : compiles) {
            if (compile->unit == unit) {
                return compile;
            }
        }
        return nullptr;
    };
    const host::ProjectCommand* local = compile_for("vendor/local.c");
    const host::ProjectCommand* userlib = compile_for("runtime/userlib.c");
    const host::ProjectCommand* projlib = compile_for("vendor/projlib.c");
    CHECK(local != nullptr);
    CHECK(userlib != nullptr);
    CHECK(projlib != nullptr);
    if (local != nullptr) {
        CHECK(has_token(local->argv,
                        (temp.path / "vendor" / "local.c").generic_string()));
    }
    if (userlib != nullptr) {
        CHECK(has_token(
            userlib->argv,
            (temp.path / "user-config" / "targets" / "kr232" / "runtime" /
             "userlib.c")
                .generic_string()));
    }
    if (projlib != nullptr) {
        CHECK(has_token(
            projlib->argv,
            (temp.path / "vendor" / "projlib.c").generic_string()));
    }

    // The merged catalog also validates a project document on load: the
    // selections only exist in the overlays.
    write_project_document(temp, "kr232", pm::project_to_json(project));
    const host::ProjectLoad loaded = builder.load_project(temp.text());
    CHECK(loaded.ok);
    if (loaded.ok) {
        CHECK_EQ(loaded.project.selections.single("runtime"),
                 std::string("local"));
        CHECK_EQ(loaded.project.selections.for_group("libraries").size(),
                 static_cast<std::size_t>(2));
    }
}

KRDBG_TEST(project_builder_reports_the_overlay_file_on_catalog_error) {
    TempDir temp;
    const host::ToolchainPaths paths = flags_toolchain(temp);
    temp.write(".krdbg/targets/kr232/overlay.json",
               R"json({"format":"krdbg-target-catalog-overlay","version":1,"target":"kr232",
                 "groups":[{"id":"libraries","items":[
                   {"id":"broken","label":"Broken",
                    "units":[{"path":"vendor/missing.c","kind":"source"}]}]}]})json");
    const host::ProjectBuilder builder(paths);
    const pm::Project project = simple_project("kr232");
    const pm::ProjectLocation location = fake_location(temp, "kr232");
    host::ProjectBuildOptions options;
    const host::ProjectBuildPlan plan = builder.plan(project, location, options);
    CHECK(!plan.ok);
    const std::string overlay = temp.child(".krdbg/targets/kr232/overlay.json");
    CHECK(plan.error.find(overlay) != std::string::npos);
}

KRDBG_TEST(project_v3_load_selects_the_requested_profile) {
    TempDir temp;
    temp.write("multi.krproj", R"json({
      "format": "krproj", "version": 3, "name": "multi",
      "sources": ["main.c"],
      "targets": {
        "kr32": {"optimization": "-O1"},
        "kr232": {"optimization": "-Os"}
      }
    })json");
    // Structural load without a target chooses the first canonical profile.
    const host::ProjectLoad first = host::load_project(temp.text());
    CHECK(first.ok);
    CHECK(first.multi_target);
    if (first.ok) {
        CHECK_EQ(first.project.target, std::string("kr32"));
        CHECK_EQ(first.project.optimization, std::string("-O1"));
        CHECK_EQ(first.multi_project.targets.size(),
                 static_cast<std::size_t>(2));
    }
    // A requested profile is resolved.
    const host::ProjectLoad requested =
        host::load_project(temp.text(), fs::path{}, "kr232");
    CHECK(requested.ok);
    CHECK(requested.multi_target);
    if (requested.ok) {
        CHECK_EQ(requested.project.target, std::string("kr232"));
        CHECK_EQ(requested.project.optimization, std::string("-Os"));
    }
    // A profile that does not exist is refused; there is no fallback.
    const host::ProjectLoad missing =
        host::load_project(temp.text(), fs::path{}, "kr216");
    CHECK(!missing.ok);
    CHECK(missing.diagnostics.contains(pm::DiagnosticCode::InvalidTarget));

    // ProjectBuilder::load_project applies the chosen profile's catalog defaults.
    bool have_catalogs = false;
    const host::ToolchainPaths paths =
        write_real_catalog_toolchain(temp, have_catalogs);
    if (!have_catalogs) {
        return;
    }
    const host::ProjectBuilder builder(paths);
    const host::ProjectLoad loaded =
        builder.load_project(temp.text(), fs::path{}, "kr232");
    CHECK(loaded.ok);
    CHECK(loaded.multi_target);
    if (loaded.ok) {
        CHECK_EQ(loaded.project.target, std::string("kr232"));
        CHECK_EQ(loaded.project.selections.single("runtime"),
                 std::string("standard"));
        CHECK_EQ(loaded.multi_project.targets.size(),
                 static_cast<std::size_t>(2));
    }
    const host::ProjectLoad defaulted = builder.load_project(temp.text());
    CHECK(defaulted.ok);
    if (defaulted.ok) {
        CHECK_EQ(defaulted.project.target, std::string("kr32"));
        CHECK_EQ(defaulted.project.selections.single("runtime"),
                 std::string("standard"));
    }
}
