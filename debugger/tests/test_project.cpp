#include "test_framework.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "tool_settings.h"

namespace pm = krdbg::project;

namespace {

constexpr std::string_view kMinimalDocument = R"json({
  "format": "krproj",
  "version": 1,
  "name": "hello",
  "sources": ["main.cpp"],
  "targets": {"kr32": {}}
})json";

bool has_code(const pm::Diagnostics& diagnostics, pm::DiagnosticCode code) {
    return diagnostics.contains(code);
}

const pm::Diagnostic* find_code(const pm::Diagnostics& diagnostics,
                                pm::DiagnosticCode code) {
    for (const pm::Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.code == code) {
            return &diagnostic;
        }
    }
    return nullptr;
}

std::size_t warning_count(const pm::Diagnostics& diagnostics) {
    std::size_t count = 0;
    for (const pm::Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.severity == pm::DiagnosticSeverity::Warning) {
            ++count;
        }
    }
    return count;
}

// The test tree writes into the build directory rather than the system temp
// directory: CI and the developer sandbox both guarantee the build tree is
// writable, and a stray directory is cleaned up by the test itself.
std::filesystem::path test_work_root() {
#if defined(KRDBG_TEST_TEMP_DIR)
    return std::filesystem::path(KRDBG_TEST_TEMP_DIR);
#else
    return std::filesystem::temp_directory_path();
#endif
}

struct TempDir {
    std::filesystem::path path;

    TempDir() {
        static unsigned counter = 0;
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path = test_work_root() /
               ("krdbg-project-" + std::to_string(stamp) + "-" +
                std::to_string(counter++));
        std::error_code code;
        std::filesystem::create_directories(path, code);
        CHECK(!code);
    }
    ~TempDir() {
        std::error_code code;
        std::filesystem::remove_all(path, code);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] std::string text() const { return path.generic_string(); }
    [[nodiscard]] std::string child(std::string_view relative) const {
        return (path / std::filesystem::path(std::string(relative)))
            .generic_string();
    }
    void write(std::string_view relative, std::string_view content) const {
        const std::filesystem::path file = path / std::filesystem::path(
                                                       std::string(relative));
        std::error_code code;
        std::filesystem::create_directories(file.parent_path(), code);
        std::ofstream output(file, std::ios::binary);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
};

pm::Project parse_ok(std::string_view json, pm::Diagnostics& diagnostics) {
    pm::Project project;
    const bool ok = pm::project_from_json(json, project, diagnostics);
    CHECK(ok);
    return project;
}

pm::Project minimal_project() {
    pm::Project project;
    project.name = "demo";
    project.description = "test project";
    project.sources = {"main.cpp", "device.cpp"};
    project.targets["kr32"] = pm::TargetProfile{};
    project.targets["kr232"] = pm::TargetProfile{};
    return project;
}

} // namespace

// ---------------------------------------------------------------------------
// Targets, defaults and stable diagnostics
// ---------------------------------------------------------------------------

KRDBG_TEST(project_target_ids_match_the_host_targets) {
    CHECK(pm::target_ids() == krdbg::supported_targets());
    CHECK_EQ(pm::target_ids().size(), static_cast<std::size_t>(3));
    CHECK(pm::is_target_id("kr32"));
    CHECK(pm::is_target_id("kr216"));
    CHECK(pm::is_target_id("kr232"));
    CHECK(!pm::is_target_id("kr16"));
    CHECK(!pm::is_target_id("kr64"));
    CHECK(!pm::is_target_id("KR32"));
    CHECK(!pm::is_target_id(""));
    CHECK_EQ(pm::target_ids_text(), std::string("kr32, kr216 or kr232"));
    CHECK(pm::optimization_levels() ==
          std::vector<std::string>({"-O0", "-O1", "-O2"}));
    CHECK(pm::is_optimization_level("-O2"));
    CHECK(!pm::is_optimization_level("-O3"));
    CHECK(!pm::is_optimization_level("-Os"));
}

KRDBG_TEST(project_defaults_are_the_simple_path) {
    pm::Project project;
    CHECK_EQ(project.version, 1u);
    CHECK_EQ(project.build_root, std::string(".krdbg/build"));
    CHECK(project.name.empty());
    CHECK(project.sources.empty());
    CHECK(project.targets.empty());
    CHECK(!project.build.has_value());

    const pm::TargetProfile profile = pm::default_target_profile("kr232");
    CHECK(profile == pm::TargetProfile{});
    CHECK_EQ(profile.optimization, std::string("-O2"));
    CHECK(profile.libraries == pm::AutoMode::Auto);
    CHECK(profile.runtime == pm::AutoMode::Auto);
    CHECK(profile.sources.add.empty());
    CHECK(profile.sources.exclude.empty());
    CHECK(!profile.far_calls);
}

KRDBG_TEST(project_diagnostics_have_stable_names) {
    const pm::Diagnostic diagnostic{pm::DiagnosticSeverity::Error,
                                    pm::DiagnosticCode::PathEscapesRoot,
                                    "sources[0]",
                                    "\"../x.c\" escapes the project root"};
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::PathEscapesRoot),
             std::string_view("path_escapes_root"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::InvalidTarget),
             std::string_view("invalid_target"));
    CHECK_EQ(pm::format_diagnostic(diagnostic),
             std::string("sources[0]: \"../x.c\" escapes the project root"));
    pm::Diagnostics diagnostics;
    diagnostics.add_error(pm::DiagnosticCode::InvalidValue, "base", "bad");
    diagnostics.add_warning(pm::DiagnosticCode::ExternalPathUsed, "sources[0]",
                            "external");
    CHECK(diagnostics.has_errors());
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(1));
    CHECK(diagnostics.contains(pm::DiagnosticCode::ExternalPathUsed));
    CHECK(diagnostics.contains(pm::DiagnosticCode::InvalidValue));
    CHECK(!diagnostics.contains(pm::DiagnosticCode::InvalidPath));
    CHECK(!diagnostics.empty());
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

KRDBG_TEST(project_parses_the_minimal_document) {
    pm::Diagnostics diagnostics;
    const pm::Project project = parse_ok(kMinimalDocument, diagnostics);
    CHECK(diagnostics.empty());
    CHECK_EQ(project.version, 1u);
    CHECK_EQ(project.name, std::string("hello"));
    CHECK(project.sources == std::vector<std::string>({"main.cpp"}));
    CHECK_EQ(project.targets.size(), static_cast<std::size_t>(1));
    CHECK(project.targets.count("kr32") == 1);
    CHECK_EQ(project.targets.at("kr32").optimization, std::string("-O2"));
    CHECK(project.targets.at("kr32").output.empty());
    CHECK(project.build_root == std::string(".krdbg/build"));
    CHECK(project.external.empty());
    CHECK(!project.build.has_value());
}

KRDBG_TEST(project_parses_the_plan_example) {
    constexpr std::string_view document = R"json({
      "format": "krproj",
      "version": 1,
      "name": "startrekng",
      "description": "KR232 StartrekNG sample",
      "sources": [
        "device.cpp", "galaxy.cpp", "game.cpp", "klingon.cpp",
        "kr232_display.cpp", "kr232_input.cpp", "library_computer.cpp",
        "main.cpp", "quadrant.cpp", "random.cpp", "ship.cpp"
      ],
      "targets": {
        "kr232": {
          "output": ".krdbg/build/kr232/debug/stng.kr232",
          "optimization": "-O2",
          "far_calls": true,
          "entry": "_start",
          "base": "0x200",
          "libraries": "auto"
        }
      },
      "external": []
    })json";
    pm::Diagnostics diagnostics;
    const pm::Project project = parse_ok(document, diagnostics);
    CHECK(diagnostics.empty());
    CHECK_EQ(project.name, std::string("startrekng"));
    CHECK_EQ(project.description, std::string("KR232 StartrekNG sample"));
    CHECK_EQ(project.sources.size(), static_cast<std::size_t>(11));
    CHECK_EQ(project.sources.front(), std::string("device.cpp"));
    CHECK_EQ(project.sources.back(), std::string("ship.cpp"));
    CHECK_EQ(project.targets.size(), static_cast<std::size_t>(1));
    const pm::TargetProfile& profile = project.targets.at("kr232");
    CHECK_EQ(profile.output,
             std::string(".krdbg/build/kr232/debug/stng.kr232"));
    CHECK_EQ(profile.optimization, std::string("-O2"));
    CHECK(profile.far_calls);
    CHECK_EQ(profile.entry, std::string("_start"));
    CHECK_EQ(profile.base, std::string("0x200"));
    CHECK(profile.libraries == pm::AutoMode::Auto);
    CHECK_EQ(pm::resolve_output(project, "kr232"),
             std::string(".krdbg/build/kr232/debug/stng.kr232"));
}

KRDBG_TEST(project_parses_the_full_schema) {
    constexpr std::string_view document = R"json({
      "format": "krproj",
      "version": 1,
      "name": "multi",
      "description": "every field",
      "build_root": "out/build",
      "sources": ["main.cpp", "shared.cpp"],
      "targets": {
        "kr32": {
          "sources": {
            "add": ["input_kr32.cpp"],
            "exclude": ["input_kr232.cpp"]
          },
          "optimization": "-O1",
          "include_paths": ["include", "vendor/include"],
          "defines": ["KR32=1", "DEBUG"],
          "libraries": ["runtime/start32.kro"],
          "runtime": ["runtime/entry32.kro"]
        },
        "kr216": {"output": "artifacts/game.kr216"},
        "kr232": {
          "sources": ["input_kr232.cpp"],
          "far_calls": true,
          "entry": "_start",
          "base": "512"
        }
      },
      "external": [
        {"path": "../shared", "reason": "shared math library"}
      ],
      "build": {
        "kind": "external",
        "command": ["cmake", "-DKRC=<krc>", "-DKRLD=<krld>", "-P", "build.cmake"],
        "image": "out/build/game.kr232"
      }
    })json";
    pm::Diagnostics diagnostics;
    const pm::Project project = parse_ok(document, diagnostics);
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK_EQ(project.description, std::string("every field"));
    CHECK_EQ(project.build_root, std::string("out/build"));
    CHECK_EQ(project.targets.size(), static_cast<std::size_t>(3));

    const pm::TargetProfile& kr32 = project.targets.at("kr32");
    CHECK(kr32.sources.add == std::vector<std::string>({"input_kr32.cpp"}));
    CHECK(kr32.sources.exclude ==
          std::vector<std::string>({"input_kr232.cpp"}));
    CHECK_EQ(kr32.optimization, std::string("-O1"));
    CHECK(kr32.include_paths ==
          std::vector<std::string>({"include", "vendor/include"}));
    CHECK(kr32.defines == std::vector<std::string>({"KR32=1", "DEBUG"}));
    CHECK(kr32.libraries == pm::AutoMode::Manual);
    CHECK(kr32.library_objects ==
          std::vector<std::string>({"runtime/start32.kro"}));
    CHECK(kr32.runtime == pm::AutoMode::Manual);
    CHECK(kr32.runtime_units ==
          std::vector<std::string>({"runtime/entry32.kro"}));

    const pm::TargetProfile& kr216 = project.targets.at("kr216");
    CHECK_EQ(kr216.output, std::string("artifacts/game.kr216"));
    CHECK(kr216.libraries == pm::AutoMode::Auto);

    const pm::TargetProfile& kr232 = project.targets.at("kr232");
    CHECK(kr232.sources.add ==
          std::vector<std::string>({"input_kr232.cpp"}));
    CHECK(kr232.far_calls);
    CHECK_EQ(kr232.entry, std::string("_start"));
    CHECK_EQ(kr232.base, std::string("512"));

    CHECK_EQ(project.external.size(), static_cast<std::size_t>(1));
    CHECK_EQ(project.external.front().path, std::string("../shared"));
    CHECK_EQ(project.external.front().reason,
             std::string("shared math library"));

    CHECK(project.build.has_value());
    CHECK_EQ(project.build->kind, std::string("external"));
    CHECK(project.build->command ==
          std::vector<std::string>({"cmake", "-DKRC=<krc>", "-DKRLD=<krld>",
                                    "-P", "build.cmake"}));
    CHECK_EQ(project.build->image, std::string("out/build/game.kr232"));
}

KRDBG_TEST(project_round_trips_through_canonical_json) {
    pm::Project project;
    project.name = "round trip";
    project.description = "quotes \" and \\ and a tab\t";
    project.build_root = "artifacts";
    project.sources = {"src/main.cpp", "src/with space/ünïcode.c"};
    pm::TargetProfile kr216;
    kr216.sources.add = {"src/extra.cpp"};
    kr216.sources.exclude = {"src/kr232_only.cpp"};
    kr216.output = "artifacts/kr216/debug/game.kr216";
    kr216.optimization = "-O1";
    kr216.entry = "_start";
    kr216.base = "0x100";
    kr216.include_paths = {"include"};
    kr216.defines = {"KR216=1", "SHARED"};
    kr216.libraries = pm::AutoMode::Manual;
    kr216.library_objects = {"runtime/start216.kro"};
    kr216.runtime = pm::AutoMode::Manual;
    kr216.runtime_units = {"runtime/entry216.kro"};
    project.targets["kr216"] = kr216;
    project.targets["kr32"] = pm::TargetProfile{};
    project.external.push_back({"../shared", "shared math"});
    pm::ExternalBuild build;
    build.command = {"cmake", "-P", "build.cmake"};
    build.image = "artifacts/game.kr32";
    project.build = build;

    const std::string json = pm::project_to_json(project);
    CHECK(json.find("\"format\": \"krproj\"") != std::string::npos);
    CHECK(json.find("\"version\": 1") != std::string::npos);
    // Targets are written in canonical order, not map order.
    const std::size_t kr32_at = json.find("\"kr32\"");
    const std::size_t kr216_at = json.find("\"kr216\"");
    CHECK(kr32_at != std::string::npos);
    CHECK(kr216_at != std::string::npos);
    CHECK(kr32_at < kr216_at);

    pm::Diagnostics diagnostics;
    pm::Project parsed;
    CHECK(pm::project_from_json(json, parsed, diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK(parsed == project);
    CHECK_EQ(pm::project_to_json(parsed), json);
}

// ---------------------------------------------------------------------------
// Document-shape rejection
// ---------------------------------------------------------------------------

KRDBG_TEST(project_rejects_unknown_fields) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj",
      "version": 1,
      "mystery": 3,
      "sources": [],
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    const pm::Diagnostic* diagnostic =
        find_code(diagnostics, pm::DiagnosticCode::UnknownField);
    CHECK(diagnostic != nullptr);
    if (diagnostic != nullptr) {
        CHECK_EQ(diagnostic->field, std::string("mystery"));
    }

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj",
      "version": 1,
      "targets": {"kr32": {"frobnicate": true}}
    })json",
                                 project, diagnostics));
    diagnostic = find_code(diagnostics, pm::DiagnosticCode::UnknownField);
    CHECK(diagnostic != nullptr);
    if (diagnostic != nullptr) {
        CHECK_EQ(diagnostic->field, std::string("targets.kr32.frobnicate"));
    }
}

KRDBG_TEST(project_rejects_bad_format_and_version) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj2", "version": 1, "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedFormat));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 2, "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": "1", "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::WrongType));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MissingField));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "version": 1, "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MissingField));

    diagnostics = {};
    CHECK(!pm::project_from_json("not json at all", project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::JsonInvalid));

    diagnostics = {};
    CHECK(!pm::project_from_json("[1, 2]", project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::RootNotObject));
}

KRDBG_TEST(project_rejects_invalid_and_duplicate_targets) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1, "targets": {"kr64": {}}
    })json",
                                 project, diagnostics));
    const pm::Diagnostic* diagnostic =
        find_code(diagnostics, pm::DiagnosticCode::InvalidTarget);
    CHECK(diagnostic != nullptr);
    if (diagnostic != nullptr) {
        CHECK_EQ(diagnostic->field, std::string("targets.kr64"));
        CHECK(diagnostic->message.find("kr32") != std::string::npos);
        CHECK(diagnostic->message.find("kr216") != std::string::npos);
        CHECK(diagnostic->message.find("kr232") != std::string::npos);
    }

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1, "targets": {"KR32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidTarget));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1, "targets": {"kr32": {}, "KR32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicateTarget));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1, "targets": {}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::NoTargets));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MissingField));

    // The JSON parser rejects an exactly repeated object key before the model
    // ever sees it.
    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {}, "kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::JsonInvalid));
}

KRDBG_TEST(project_rejects_wrong_value_types) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj",
      "version": 1,
      "name": 3,
      "sources": "main.cpp",
      "targets": {"kr32": {"far_calls": "yes"}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::WrongType));
    CHECK_EQ(diagnostics.error_count() >= 2, true);

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj",
      "version": 1,
      "targets": {"kr32": {"libraries": 42}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::WrongType));
}

// ---------------------------------------------------------------------------
// Path rules
// ---------------------------------------------------------------------------

KRDBG_TEST(project_path_helpers_normalize_portable_paths) {
    CHECK(pm::is_absolute_path("/etc/passwd"));
    CHECK(pm::is_absolute_path("\\server\\share\\file.c"));
    CHECK(pm::is_absolute_path("C:\\project\\main.cpp"));
    CHECK(pm::is_absolute_path("C:/project/main.cpp"));
    CHECK(pm::is_absolute_path("C:relative"));
    CHECK(!pm::is_absolute_path("src/main.cpp"));
    CHECK(!pm::is_absolute_path("./main.cpp"));
    CHECK(!pm::is_absolute_path(""));

    CHECK_EQ(pm::normalize_relative_path("src/main.cpp"),
             std::string("src/main.cpp"));
    CHECK_EQ(pm::normalize_relative_path("./src\\main.cpp"),
             std::string("src/main.cpp"));
    CHECK_EQ(pm::normalize_relative_path("src/./sub//main.cpp"),
             std::string("src/sub/main.cpp"));
    CHECK_EQ(pm::normalize_relative_path("src/sub/../other.cpp"),
             std::string("src/other.cpp"));
    CHECK_EQ(pm::normalize_relative_path("../shared/../src/a.c"),
             std::string("../src/a.c"));
    CHECK_EQ(pm::normalize_relative_path("."), std::string());
    CHECK_EQ(pm::normalize_relative_path(""), std::string());

    CHECK(pm::path_is_inside_root("/repo/project", "src/main.cpp"));
    CHECK(pm::path_is_inside_root("/repo/project", "src/../main.cpp"));
    CHECK(!pm::path_is_inside_root("/repo/project", "../shared/main.cpp"));
    CHECK(!pm::path_is_inside_root("/repo/project", ".."));
    CHECK(pm::path_is_inside_root("/repo/project", "/repo/project/src/a.c"));
    CHECK(!pm::path_is_inside_root("/repo/project", "/repo/other/a.c"));
    CHECK_EQ(pm::resolve_relative_path("/repo/project", "src/main.cpp"),
             std::string("/repo/project/src/main.cpp"));
    CHECK_EQ(pm::resolve_relative_path("/repo/project", "src/../main.cpp"),
             std::string("/repo/project/main.cpp"));
}

KRDBG_TEST(project_accepts_portable_source_paths) {
    constexpr std::string_view document = R"json({
      "format": "krproj",
      "version": 1,
      "sources": [
        "./src\\main.cpp",
        "src/sub/../other.cpp",
        "assets/my file.png",
        "ünïcode/файл.c"
      ],
      "targets": {"kr32": {}}
    })json";
    pm::Diagnostics diagnostics;
    const pm::Project project = parse_ok(document, diagnostics);
    // The model preserves the spelling for round-tripping and KDBG resolution.
    CHECK_EQ(project.sources.front(), std::string("./src\\main.cpp"));
    CHECK_EQ(project.sources.back(), std::string("ünïcode/файл.c"));
    // The non-source extension is a warning, not a rejection.
    CHECK(warning_count(diagnostics) >= 1);
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedSourceExtension));
    CHECK_EQ(pm::normalize_relative_path(project.sources[1]),
             std::string("src/other.cpp"));
}

KRDBG_TEST(project_rejects_absolute_and_escaping_sources) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["/etc/main.c"],
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::AbsolutePath));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["C:\\repo\\main.c"],
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::AbsolutePath));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["../shared/a.c"],
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    const pm::Diagnostic* diagnostic =
        find_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot);
    CHECK(diagnostic != nullptr);
    if (diagnostic != nullptr) {
        CHECK_EQ(diagnostic->field, std::string("sources[0]"));
        CHECK(diagnostic->message.find("external") != std::string::npos);
    }
}

KRDBG_TEST(project_allows_escapes_declared_external) {
    constexpr std::string_view document = R"json({
      "format": "krproj",
      "version": 1,
      "sources": ["../shared/a.c", "main.c"],
      "targets": {"kr32": {"include_paths": ["../shared/include"]}},
      "external": [
        {"path": "../shared", "reason": "the shared math library"}
      ]
    })json";
    pm::Diagnostics diagnostics;
    const pm::Project project = parse_ok(document, diagnostics);
    CHECK_EQ(project.external.size(), static_cast<std::size_t>(1));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalPathUsed));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK(warning_count(diagnostics) >= 2);  // source and include both escape
}

KRDBG_TEST(project_external_entries_are_validated) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["../shared/a.c"],
      "targets": {"kr32": {}},
      "external": [{"path": "../shared"}]
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalReasonMissing));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {}},
      "external": [
        {"path": "../shared", "reason": "one"},
        {"path": "../shared/", "reason": "two"}
      ]
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicatePath));

    diagnostics = {};
    const pm::Project inside = parse_ok(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {}},
      "external": [{"path": "vendor", "reason": "vendored but listed"}]
    })json",
                                        diagnostics);
    CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalInsideRoot));
    CHECK_EQ(inside.external.size(), static_cast<std::size_t>(1));
}

KRDBG_TEST(project_absolute_external_entry_covers_escape_with_a_root) {
    TempDir temp;
    const std::string project_root = temp.child("proj");
    const std::string shared_root = temp.child("shared");
    std::error_code code;
    std::filesystem::create_directories(project_root, code);
    std::filesystem::create_directories(shared_root, code);
    CHECK(!code);

    pm::Project project;
    project.name = "external";
    project.sources = {"../shared/a.c"};
    project.targets["kr32"] = pm::TargetProfile{};
    project.external.push_back({shared_root, "shared library"});

    pm::Diagnostics diagnostics;
    CHECK(pm::save_project_file(temp.child("proj/project.krproj"), project,
                                diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));

    pm::LoadResult loaded = pm::load_project(project_root);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.location.root,
             std::filesystem::path(project_root).generic_string());
    CHECK(loaded.diagnostics.contains(pm::DiagnosticCode::ExternalPathUsed));
    CHECK(loaded.project.sources == std::vector<std::string>({"../shared/a.c"}));

    // Without the declaration the same document is rejected.
    pm::Project undeclared = project;
    undeclared.external.clear();
    diagnostics = {};
    CHECK(!pm::save_project_file(temp.child("proj/project.krproj"), undeclared,
                                 diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
}

KRDBG_TEST(project_rejects_duplicate_and_conflicting_sources) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["a.c", "b.c", "a.c"],
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicatePath));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["a.c", "./a.c"],
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicatePath));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["a.c"],
      "targets": {"kr32": {"sources": {"add": ["a.c"]}}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::Conflict));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "sources": ["a.c"],
      "targets": {"kr32": {
        "sources": {"add": ["extra.c"], "exclude": ["extra.c"]}
      }}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::Conflict));
}

// ---------------------------------------------------------------------------
// Profile values
// ---------------------------------------------------------------------------

KRDBG_TEST(project_validates_optimization_entry_and_base) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"optimization": "-O3"}}
    })json",
                                 project, diagnostics));
    const pm::Diagnostic* diagnostic =
        find_code(diagnostics, pm::DiagnosticCode::InvalidOptimization);
    CHECK(diagnostic != nullptr);
    if (diagnostic != nullptr) {
        CHECK_EQ(diagnostic->field, std::string("targets.kr32.optimization"));
        CHECK(diagnostic->message.find("-O0") != std::string::npos);
    }

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"base": "0xzz"}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidValue));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"entry": "has space"}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidValue));

    diagnostics = {};
    const pm::Project valid = parse_ok(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"base": "0x10000", "entry": "_start"},
                  "kr232": {"base": "512"}}
    })json",
                                       diagnostics);
    CHECK_EQ(valid.targets.at("kr32").base, std::string("0x10000"));
    CHECK_EQ(valid.targets.at("kr232").base, std::string("512"));
}

KRDBG_TEST(project_validates_defines_and_manual_lists) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"defines": ["1BAD"]}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidDefine));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"defines": [""]}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidDefine));

    diagnostics = {};
    const pm::Project valid = parse_ok(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {
        "defines": ["NAME", "VALUE=1+2"],
        "libraries": "auto",
        "runtime": "auto"
      }}
    })json",
                                       diagnostics);
    CHECK(valid.targets.at("kr32").defines ==
          std::vector<std::string>({"NAME", "VALUE=1+2"}));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"libraries": "manual"}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidValue));

    // A programmatically inconsistent profile is caught by validate_project.
    pm::Project inconsistent;
    inconsistent.targets["kr32"] = pm::TargetProfile{};
    inconsistent.targets["kr32"].libraries = pm::AutoMode::Auto;
    inconsistent.targets["kr32"].library_objects = {"runtime/start.kro"};
    diagnostics = pm::validate_project(inconsistent, {});
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidValue));
}

KRDBG_TEST(project_validates_build_root_and_output_paths) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "build_root": "../out",
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "build_root": "/tmp/out",
      "targets": {"kr32": {}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::AbsolutePath));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr32": {"output": "../escape.kr32"}}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));

    diagnostics = {};
    const pm::Project valid = parse_ok(R"json({
      "format": "krproj", "version": 1,
      "build_root": "out/build",
      "targets": {"kr32": {"output": "out/build/demo.kr32"}}
    })json",
                                       diagnostics);
    CHECK_EQ(valid.build_root, std::string("out/build"));
    CHECK_EQ(valid.targets.at("kr32").output,
             std::string("out/build/demo.kr32"));
}

// ---------------------------------------------------------------------------
// Artifact paths
// ---------------------------------------------------------------------------

KRDBG_TEST(project_resolves_default_artifacts) {
    pm::Project project;
    project.name = "stng";
    project.targets["kr232"] = pm::TargetProfile{};
    pm::TargetProfile kr32;
    kr32.output = "custom/demo.kr32";
    project.targets["kr32"] = kr32;

    CHECK_EQ(pm::resolve_build_root(project),
             std::string(".krdbg/build"));
    CHECK_EQ(pm::resolve_output(project, "kr232"),
             std::string(".krdbg/build/kr232/debug/stng.kr232"));
    CHECK_EQ(pm::resolve_output(project, "kr32"),
             std::string("custom/demo.kr32"));
    CHECK(pm::resolve_output(project, "kr216").empty());

    project.build_root = "artifacts";
    CHECK_EQ(pm::resolve_output(project, "kr232"),
             std::string("artifacts/kr232/debug/stng.kr232"));

    pm::Project unnamed;
    unnamed.targets["kr32"] = pm::TargetProfile{};
    CHECK_EQ(pm::resolve_name(unnamed, "/repo/game"),
             std::string("game"));
    CHECK_EQ(pm::resolve_name(unnamed, ""), std::string("project"));
    CHECK_EQ(pm::resolve_output(unnamed, "kr32", "/repo/game"),
             std::string(".krdbg/build/kr32/debug/game.kr32"));
}

// ---------------------------------------------------------------------------
// External build command
// ---------------------------------------------------------------------------

KRDBG_TEST(project_validates_external_build_command) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr232": {}},
      "build": {"kind": "cmake", "command": ["cmake"], "image": "out.kr232"}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidBuildKind));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr232": {}},
      "build": {"command": [], "image": "out.kr232"}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidBuildCommand));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr232": {}},
      "build": {"command": ["cmake", ""], "image": "out.kr232"}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidBuildCommand));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr232": {}},
      "build": {"command": ["cmake", "<nope>"], "image": "out.kr232"}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnknownPlaceholder));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 1,
      "targets": {"kr232": {}},
      "build": {"command": ["cmake"], "image": "../out.kr232"}
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
}

KRDBG_TEST(project_expands_external_build_placeholders) {
    const pm::BuildToolchain toolchain{"C:/tc/bin/krc.exe", "C:/tc/bin/krld.exe",
                                       "C:/tc/sysroot"};
    const pm::CommandResult result = pm::expand_build_command(
        {"cmake", "-DKRC=<krc>", "-DKRLD=<krld>", "--sysroot=<sysroot>", "-P",
         "build.cmake"},
        toolchain);
    CHECK(result.ok);
    CHECK(result.diagnostics.empty());
    CHECK(result.argv ==
          std::vector<std::string>({"cmake", "-DKRC=C:/tc/bin/krc.exe",
                                    "-DKRLD=C:/tc/bin/krld.exe",
                                    "--sysroot=C:/tc/sysroot", "-P",
                                    "build.cmake"}));

    const pm::CommandResult empty = pm::expand_build_command({}, toolchain);
    CHECK(!empty.ok);
    CHECK(empty.diagnostics.contains(
        pm::DiagnosticCode::InvalidBuildCommand));

    const pm::CommandResult unknown =
        pm::expand_build_command({"<bogus>"}, toolchain);
    CHECK(!unknown.ok);
    CHECK(unknown.diagnostics.contains(
        pm::DiagnosticCode::UnknownPlaceholder));
}

// ---------------------------------------------------------------------------
// Discovery
// ---------------------------------------------------------------------------

KRDBG_TEST(project_discovers_one_project_per_root) {
    TempDir temp;
    temp.write("project.krproj", kMinimalDocument);
    const pm::DiscoveryResult discovery = pm::discover_project(temp.text());
    CHECK(discovery.ok);
    CHECK_EQ(discovery.location.root,
             std::filesystem::path(temp.text()).generic_string());
    CHECK_EQ(discovery.location.file,
             std::filesystem::path(temp.child("project.krproj"))
                 .generic_string());

    // A named document is accepted only when it is the single one.
    TempDir named;
    named.write("game.krproj", kMinimalDocument);
    const pm::DiscoveryResult single = pm::discover_project(named.text());
    CHECK(single.ok);
    CHECK_EQ(single.location.file,
             std::filesystem::path(named.child("game.krproj"))
                 .generic_string());

    named.write("other.krproj", kMinimalDocument);
    const pm::DiscoveryResult multiple = pm::discover_project(named.text());
    CHECK(!multiple.ok);
    CHECK(multiple.diagnostics.contains(
        pm::DiagnosticCode::MultipleProjectFiles));

    // project.krproj does not hide a second document.
    TempDir hidden;
    hidden.write("project.krproj", kMinimalDocument);
    hidden.write("second.krproj", kMinimalDocument);
    CHECK(!pm::discover_project(hidden.text()).ok);

    TempDir empty;
    const pm::DiscoveryResult missing = pm::discover_project(empty.text());
    CHECK(!missing.ok);
    CHECK(missing.diagnostics.contains(
        pm::DiagnosticCode::ProjectFileNotFound));

    const pm::DiscoveryResult absent =
        pm::discover_project(empty.child("nowhere"));
    CHECK(!absent.ok);
    CHECK(absent.diagnostics.contains(pm::DiagnosticCode::RootNotFound));

    const pm::DiscoveryResult not_a_project =
        pm::discover_project(temp.child("main.cpp"));
    // The file does not exist yet: that is a missing root, not an extension
    // problem. Create it to exercise the extension rejection.
    CHECK(!not_a_project.ok);
    temp.write("main.cpp", "int main() { return 0; }");
    const pm::DiscoveryResult wrong_extension =
        pm::discover_project(temp.child("main.cpp"));
    CHECK(!wrong_extension.ok);
    CHECK(wrong_extension.diagnostics.contains(
        pm::DiagnosticCode::NotAProjectFile));
}

KRDBG_TEST(project_discovers_from_a_project_file_path) {
    TempDir temp;
    temp.write("game.krproj", kMinimalDocument);
    const pm::DiscoveryResult discovery =
        pm::discover_project(temp.child("game.krproj"));
    CHECK(discovery.ok);
    CHECK_EQ(discovery.location.root,
             std::filesystem::path(temp.text()).generic_string());
}

// ---------------------------------------------------------------------------
// Load and save
// ---------------------------------------------------------------------------

KRDBG_TEST(project_loads_and_reports_document_errors) {
    TempDir syntax;
    syntax.write("project.krproj", "{ this is not json");
    const pm::LoadResult broken = pm::load_project(syntax.text());
    CHECK(!broken.ok);
    CHECK(broken.diagnostics.contains(pm::DiagnosticCode::JsonInvalid));

    TempDir version;
    version.write("project.krproj", R"json({
      "format": "krproj", "version": 2, "targets": {"kr32": {}}
    })json");
    const pm::LoadResult stale = pm::load_project(version.text());
    CHECK(!stale.ok);
    CHECK(stale.diagnostics.contains(pm::DiagnosticCode::UnsupportedVersion));

    TempDir target;
    target.write("project.krproj", R"json({
      "format": "krproj", "version": 1, "targets": {"kr16": {}}
    })json");
    const pm::LoadResult invalid = pm::load_project(target.text());
    CHECK(!invalid.ok);
    CHECK(invalid.diagnostics.contains(pm::DiagnosticCode::InvalidTarget));
    CHECK(invalid.location.root ==
          std::filesystem::path(target.text()).generic_string());
}

KRDBG_TEST(project_loads_a_utf8_bom_and_crlf_document) {
    TempDir temp;
    std::string content("\xEF\xBB\xBF");
    content += "{\r\n";
    content += "  \"format\": \"krproj\",\r\n";
    content += "  \"version\": 1,\r\n";
    content += "  \"targets\": {\"kr32\": {}}\r\n";
    content += "}\r\n";
    temp.write("project.krproj", content);
    const pm::LoadResult loaded = pm::load_project(temp.text());
    CHECK(loaded.ok);
    CHECK_EQ(loaded.project.targets.size(), static_cast<std::size_t>(1));
}

KRDBG_TEST(project_saves_and_reloads) {
    TempDir temp;
    const pm::Project project = minimal_project();
    pm::Diagnostics diagnostics;
    CHECK(pm::save_project_file(temp.child("project.krproj"), project,
                                diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK(std::filesystem::is_regular_file(temp.child("project.krproj")));

    const pm::LoadResult loaded = pm::load_project(temp.text());
    CHECK(loaded.ok);
    CHECK(loaded.project == project);
    CHECK_EQ(pm::project_to_json(loaded.project),
             pm::project_to_json(project));

    // Save creates a missing directory under an existing root.
    const pm::Project nested = minimal_project();
    diagnostics = {};
    CHECK(pm::save_project_file(temp.child("nested/project.krproj"), nested,
                                diagnostics));
    CHECK(std::filesystem::is_regular_file(temp.child("nested/project.krproj")));
}

KRDBG_TEST(project_save_rejects_invalid_documents) {
    TempDir temp;
    pm::Project project = minimal_project();
    project.sources = {"../outside.c"};
    pm::Diagnostics diagnostics;
    CHECK(!pm::save_project_file(temp.child("project.krproj"), project,
                                 diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
    CHECK(!std::filesystem::exists(temp.child("project.krproj")));

    diagnostics = {};
    CHECK(!pm::save_project_file(temp.child("settings.json"), project,
                                 diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::NotAProjectFile));

    // One project per root is enforced on write as well as on discovery.
    TempDir occupied;
    occupied.write("game.krproj", kMinimalDocument);
    diagnostics = {};
    CHECK(!pm::save_project_file(occupied.child("project.krproj"),
                                 minimal_project(), diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MultipleProjectFiles));
}

KRDBG_TEST(project_load_round_trips_the_save_canonical_text) {
    TempDir temp;
    pm::Project project = minimal_project();
    project.targets["kr232"].far_calls = true;
    project.external.push_back({"../shared", "shared"});
    pm::Diagnostics diagnostics;
    CHECK(pm::save_project_file(temp.child("project.krproj"), project,
                                diagnostics));
    const pm::LoadResult first = pm::load_project(temp.text());
    CHECK(first.ok);
    CHECK(first.project == project);

    // Saving the loaded model is byte-stable.
    std::ifstream input(temp.child("project.krproj"), std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    CHECK_EQ(saved, pm::project_to_json(first.project) + "\n");
}
