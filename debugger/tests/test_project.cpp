#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "krdbg/target_catalog.h"
#include "tool_settings.h"

namespace pm = krdbg::project;
namespace tc = krdbg;

namespace {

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
    return diagnostics.warning_count();
}

std::filesystem::path test_work_root() {
#if defined(KRDBG_TEST_TEMP_DIR)
    return std::filesystem::path(KRDBG_TEST_TEMP_DIR);
#else
    return std::filesystem::temp_directory_path();
#endif
}

std::filesystem::path repo_root() {
#if defined(KRDBG_SOURCE_ROOT)
    return std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path();
#else
    return std::filesystem::current_path();
#endif
}

const tc::TargetCatalog& shipped_catalog(std::string_view target) {
    static std::map<std::string, tc::TargetCatalog> cache;
    const std::string key(target);
    const auto found = cache.find(key);
    if (found != cache.end()) {
        return found->second;
    }
    tc::TargetCatalogLoadResult loaded = tc::load_target_catalog(
        (repo_root() / "krc" / "targets" / key).generic_string());
    CHECK(loaded.ok);
    const auto inserted = cache.emplace(key, std::move(loaded.catalog));
    return inserted.first->second;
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
    [[nodiscard]] std::string read(std::string_view relative) const {
        std::ifstream input(path / std::filesystem::path(std::string(relative)),
                            std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    }
    [[nodiscard]] bool exists(std::string_view relative) const {
        return std::filesystem::exists(path /
                                       std::filesystem::path(std::string(relative)));
    }
    void remove(std::string_view relative) const {
        std::error_code code;
        std::filesystem::remove(path / std::filesystem::path(std::string(relative)),
                                code);
    }
};

constexpr std::string_view kMinimalV2 = R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "sources": ["main.cpp"]
})json";

constexpr std::string_view kLegacyMultiTarget = R"json({
  "format": "krproj",
  "version": 1,
  "name": "multi",
  "description": "every field",
  "build_root": "out/build",
  "sources": ["main.cpp", "shared.cpp", "win32.cpp"],
  "targets": {
    "kr32": {
      "sources": {
        "add": ["input_kr32.cpp"],
        "exclude": ["win32.cpp"]
      },
      "optimization": "-O1",
      "output": "artifacts/game.kr32",
      "entry": "_start",
      "base": "0x200",
      "far_calls": true,
      "include_paths": ["include"],
      "defines": ["KR32=1", "DEBUG"]
    },
    "kr216": {
      "output": "artifacts/game.kr216",
      "optimization": "-O2"
    },
    "kr232": {
      "sources": ["input_kr232.cpp"],
      "optimization": "-Os",
      "include_paths": ["kr232/inc"],
      "defines": ["KR232=1"]
    }
  },
  "external": [
    {"path": "../shared", "reason": "shared math library"}
  ],
  "build": {
    "kind": "external",
    "command": ["cmake", "-DKRC=<krc>", "-DKRLD=<krld>", "-P", "build.cmake"],
    "image": "out/build/game.kr32"
  }
})json";

pm::Project parse_ok(std::string_view json, const tc::TargetCatalog& catalog,
                     pm::Diagnostics& diagnostics) {
    pm::Project project;
    const bool ok = pm::project_from_json(json, catalog, project, diagnostics);
    CHECK(ok);
    return project;
}

pm::Project base_project(std::string_view target = "kr232") {
    pm::Project project;
    project.target = std::string(target);
    project.name = "demo";
    project.description = "test project";
    project.sources = {"main.cpp"};
    return project;
}

// A two-group catalog with cross-group requires/conflicts, used to exercise
// selection constraints that the real catalogs do not use.
struct ConstraintCatalog {
    TempDir temp;
    tc::TargetCatalog catalog;

    ConstraintCatalog() {
        temp.write("runtime/a.c", "int a;\n");
        temp.write("runtime/b.c", "int b;\n");
        temp.write("extras/x.c", "int x;\n");
        temp.write("extras/y.c", "int y;\n");
        const std::string json = R"json({
          "format": "krdbg-target-catalog", "version": 1,
          "target": "kr232", "display_name": "KR232",
          "project_extension": ".kr232proj",
          "optimization_levels": ["-O0", "-O1", "-O2", "-Os"],
          "default_optimization": "-O2",
          "supports_listings": true,
          "source_extensions": [".c", ".cpp", ".s"],
          "groups": [
            { "id": "runtime", "label": "Runtime", "section": "libraries",
              "selection": "one", "required": true,
              "items": [
                { "id": "a", "label": "A", "description": "", "default": true,
                  "units": [ { "path": "runtime/a.c", "kind": "source" } ] },
                { "id": "b", "label": "B", "description": "",
                  "units": [ { "path": "runtime/b.c", "kind": "source" } ] }
              ] },
            { "id": "extras", "label": "Extras", "section": "libraries",
              "selection": "many",
              "items": [
                { "id": "x", "label": "X", "description": "", "default": true,
                  "requires": ["b"],
                  "units": [ { "path": "extras/x.c", "kind": "source" } ] },
                { "id": "y", "label": "Y", "description": "",
                  "conflicts": ["a"],
                  "units": [ { "path": "extras/y.c", "kind": "source" } ] }
              ] }
          ]
        })json";
        temp.write("catalog.json", json);
        tc::TargetCatalogLoadResult loaded = tc::load_target_catalog(
            (temp.path / "catalog.json").generic_string());
        CHECK(loaded.ok);
        catalog = std::move(loaded.catalog);
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Targets, extensions and defaults
// ---------------------------------------------------------------------------

KRDBG_TEST(project_target_ids_and_extensions_match_the_host) {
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

    CHECK_EQ(pm::project_extension_for("kr32"), std::string_view(".kr32proj"));
    CHECK_EQ(pm::project_extension_for("kr216"), std::string_view(".kr216proj"));
    CHECK_EQ(pm::project_extension_for("kr232"), std::string_view(".kr232proj"));
    CHECK(pm::project_extension_for("kr64").empty());
    CHECK_EQ(pm::target_for_project_extension("formtest.kr232proj"),
             std::string_view("kr232"));
    CHECK_EQ(pm::target_for_project_extension(".kr216proj"),
             std::string_view("kr216"));
    CHECK(pm::target_for_project_extension("formtest.kr32.proj").empty());
    CHECK(pm::is_v2_project_file_name("formtest.kr232proj"));
    CHECK(!pm::is_v2_project_file_name(".kr232proj"));
    CHECK(pm::is_legacy_project_file_name("project.krproj"));
    CHECK(pm::is_legacy_project_file_name("old.krproj"));
    CHECK(!pm::is_legacy_project_file_name(".krproj"));
    CHECK(pm::is_project_file_name("formtest.kr232proj"));
    CHECK(pm::is_project_file_name("x.krproj"));
    CHECK(!pm::is_project_file_name("main.cpp"));
    CHECK_EQ(pm::project_file_name("formtest", "kr232"),
             std::string("formtest.kr232proj"));
    CHECK_EQ(pm::project_file_name("", "kr232"),
             std::string("project.kr232proj"));
    CHECK(pm::project_file_name("x", "kr64").empty());

    CHECK(pm::optimization_levels() ==
          std::vector<std::string>({"-O0", "-O1", "-O2", "-Os"}));
    CHECK(pm::is_optimization_level("-O2"));
    CHECK(pm::is_optimization_level("-Os"));
    CHECK(!pm::is_optimization_level("-O3"));
}

KRDBG_TEST(project_v2_defaults_and_artifact_resolution) {
    pm::Project project;
    CHECK_EQ(project.version, 2u);
    CHECK_EQ(project.build_root, std::string(".krdbg/build"));
    CHECK_EQ(project.optimization, std::string("-O2"));
    CHECK(!project.listings);
    CHECK(project.target.empty());
    CHECK(project.name.empty());
    CHECK(project.sources.empty());
    CHECK(project.selections.groups.empty());
    CHECK(project.custom_objects.empty());
    CHECK(!project.build.has_value());

    project.target = "kr232";
    project.name = "formtest";
    project.sources = {"sources/main.cpp"};
    CHECK_EQ(pm::resolve_output(project),
             std::string(".krdbg/build/kr232/debug/formtest.kr232"));
    CHECK_EQ(pm::resolve_output(project, "C:/work/formtest"),
             std::string(".krdbg/build/kr232/debug/formtest.kr232"));
    project.output = "out/game.kr232";
    CHECK_EQ(pm::resolve_output(project), std::string("out/game.kr232"));
    project.target = "kr216";
    project.output.clear();
    CHECK_EQ(pm::resolve_output(project),
             std::string(".krdbg/build/kr216/debug/formtest.kr216"));
    CHECK_EQ(pm::resolve_project_file(project, "C:/work/formtest"),
             std::string("C:/work/formtest/formtest.kr216proj"));
    CHECK_EQ(pm::resolve_project_file("C:/work", "formtest", "kr216"),
             std::string("C:/work/formtest.kr216proj"));
    CHECK(pm::resolve_project_file("C:/work", "formtest", "kr64").empty());

    pm::Project unnamed;
    CHECK_EQ(pm::resolve_name(unnamed, "C:/work/orbits"), std::string("orbits"));
    CHECK_EQ(pm::resolve_name(pm::Project{}, ""), std::string("project"));
    unnamed.build_root = "";
    CHECK_EQ(pm::resolve_build_root(unnamed),
             std::string(".krdbg/build"));
}

KRDBG_TEST(project_diagnostics_have_stable_names) {
    const pm::Diagnostic diagnostic{pm::DiagnosticSeverity::Error,
                                    pm::DiagnosticCode::PathEscapesRoot,
                                    "sources[0]",
                                    "\"../x.c\" escapes the project root"};
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::PathEscapesRoot),
             std::string_view("path_escapes_root"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::TargetMismatch),
             std::string_view("target_mismatch"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::UnknownSelection),
             std::string_view("unknown_selection"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::MissingSelection),
             std::string_view("missing_selection"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::SelectionNotAllowed),
             std::string_view("selection_not_allowed"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::RetargetReset),
             std::string_view("retarget_reset"));
    CHECK_EQ(pm::diagnostic_code_name(pm::DiagnosticCode::LegacyManualObjects),
             std::string_view("legacy_manual_objects"));
    CHECK_EQ(pm::format_diagnostic(diagnostic),
             std::string("sources[0]: \"../x.c\" escapes the project root"));
    pm::Diagnostics diagnostics;
    diagnostics.add_error(pm::DiagnosticCode::InvalidValue, "base", "bad");
    diagnostics.add_warning(pm::DiagnosticCode::ExternalPathUsed, "sources[0]",
                            "external");
    CHECK(diagnostics.has_errors());
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(1));
    CHECK_EQ(diagnostics.warning_count(), static_cast<std::size_t>(1));
    CHECK(diagnostics.contains(pm::DiagnosticCode::ExternalPathUsed));
    CHECK(!diagnostics.contains(pm::DiagnosticCode::InvalidPath));
    CHECK(!diagnostics.empty());
}

// ---------------------------------------------------------------------------
// v2 parsing and canonical writing
// ---------------------------------------------------------------------------

KRDBG_TEST(project_v2_parses_the_minimal_document_and_applies_defaults) {
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");

    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(pm::project_from_json(kMinimalV2, project, diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK_EQ(project.version, 2u);
    CHECK_EQ(project.target, std::string("kr232"));
    CHECK_EQ(project.name, std::string(""));
    CHECK(project.sources == std::vector<std::string>({"main.cpp"}));
    CHECK_EQ(project.optimization, std::string("-O2"));
    CHECK(!project.listings);
    CHECK(project.selections.groups.empty());
    CHECK(!project.build.has_value());

    diagnostics = {};
    project = parse_ok(kMinimalV2, catalog, diagnostics);
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK(!diagnostics.has_errors());
    // Omitted selections take the catalog defaults.
    CHECK_EQ(project.selections.single("runtime"), std::string("standard"));
    CHECK(project.selections.for_group("libraries") ==
          std::vector<std::string>({"cons", "display", "fb", "gfx", "input",
                                    "syscall6"}));
    CHECK(!project.selections.has_group("kernel"));
    CHECK(project.selections.many_groups.count("libraries") == 1);
}

KRDBG_TEST(project_v2_parses_the_contract_schema_example) {
    constexpr std::string_view document = R"json({
      "format": "krproj", "version": 2, "target": "kr232",
      "name": "formtest", "description": "form test", "build_root": ".krdbg/build",
      "sources": ["sources/main.cpp", "sources/formtest.cpp"],
      "optimization": "-O2", "listings": false,
      "selections": {
        "runtime": "standard",
        "libraries": ["display", "input"],
        "kernel": "minimal"
      },
      "output": "", "entry": "", "base": "", "far_calls": true,
      "include_paths": ["include"], "defines": ["KR232=1"],
      "custom_objects": ["custom/extra.kro"],
      "external": [{"path": "../shared", "reason": "shared library"}],
      "build": null
    })json";
    pm::Diagnostics diagnostics;
    const pm::Project project =
        parse_ok(document, shipped_catalog("kr232"), diagnostics);
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK_EQ(project.name, std::string("formtest"));
    CHECK_EQ(project.description, std::string("form test"));
    CHECK(project.sources ==
          std::vector<std::string>({"sources/main.cpp", "sources/formtest.cpp"}));
    CHECK_EQ(project.optimization, std::string("-O2"));
    CHECK(!project.listings);
    CHECK_EQ(project.selections.single("runtime"), std::string("standard"));
    CHECK(project.selections.for_group("libraries") ==
          std::vector<std::string>({"display", "input"}));
    CHECK_EQ(project.selections.single("kernel"), std::string("minimal"));
    CHECK(project.far_calls);
    CHECK(project.include_paths == std::vector<std::string>({"include"}));
    CHECK(project.defines == std::vector<std::string>({"KR232=1"}));
    CHECK(project.custom_objects ==
          std::vector<std::string>({"custom/extra.kro"}));
    CHECK_EQ(project.external.size(), static_cast<std::size_t>(1));
    CHECK_EQ(project.external.front().path, std::string("../shared"));
    CHECK(!project.build.has_value());
}

KRDBG_TEST(project_v2_round_trips_through_canonical_json) {
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");
    pm::Project project;
    project.target = "kr232";
    project.name = "round trip";
    project.description = "quotes \" and \\ and a tab\t";
    project.build_root = "artifacts";
    project.sources = {"src/main.cpp", "src/with space/ünïcode.c"};
    project.optimization = "-Os";
    project.listings = true;
    project.output = "artifacts/kr232/debug/game.kr232";
    project.entry = "_start";
    project.base = "0x100";
    project.far_calls = true;
    project.include_paths = {"include"};
    project.defines = {"KR232=1", "SHARED"};
    project.selections.set_single("runtime", "full");
    project.selections.set("libraries", {"display", "input", "cons"});
    project.selections.set_single("kernel", "minimal");
    project.custom_objects = {"custom/extra.kro"};
    project.external.push_back({"../shared", "shared math"});
    pm::ExternalBuild build;
    build.command = {"cmake", "-P", "build.cmake"};
    build.image = "artifacts/kr232/debug/game.kr232";
    project.build = build;
    pm::Diagnostics defaults;
    defaults = pm::apply_catalog_defaults(project, catalog);
    CHECK_EQ(defaults.error_count(), static_cast<std::size_t>(0));

    const std::string json = pm::project_to_json(project);
    CHECK(json.find("\"format\": \"krproj\"") != std::string::npos);
    CHECK(json.find("\"version\": 2") != std::string::npos);
    CHECK(json.find("\"target\": \"kr232\"") != std::string::npos);
    CHECK(json.find("\"targets\"") == std::string::npos);
    CHECK(json.find("\"runtime\": \"full\"") != std::string::npos);
    CHECK(json.find("\"libraries\": [") != std::string::npos);
    CHECK(json.find("\"kernel\": \"minimal\"") != std::string::npos);
    CHECK(json.find("\"build\": {") != std::string::npos);

    // Fixed field order.
    const std::vector<std::string> order = {
        "\"format\"", "\"version\"", "\"target\"", "\"name\"",
        "\"description\"", "\"build_root\"", "\"sources\"",
        "\"optimization\"", "\"listings\"", "\"selections\"", "\"output\"",
        "\"entry\"", "\"base\"", "\"far_calls\"", "\"include_paths\"",
        "\"defines\"", "\"custom_objects\"", "\"external\"", "\"build\""};
    std::size_t previous = 0;
    for (const std::string& key : order) {
        const std::size_t at = json.find(key);
        CHECK(at != std::string::npos);
        CHECK(at >= previous);
        previous = at;
    }

    pm::Diagnostics diagnostics;
    pm::Project parsed;
    CHECK(pm::project_from_json(json, catalog, parsed, diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK(parsed == project);
    CHECK_EQ(pm::project_to_json(parsed), json);

    // A project with no external build writes an explicit null.
    pm::Project no_build = base_project();
    pm::Diagnostics defaults2 = pm::apply_catalog_defaults(no_build, catalog);
    CHECK(!defaults2.has_errors());
    const std::string no_build_json = pm::project_to_json(no_build);
    CHECK(no_build_json.find("\"build\": null") != std::string::npos);
    pm::Project reparsed;
    pm::Diagnostics parse2;
    CHECK(pm::project_from_json(no_build_json, catalog, reparsed, parse2));
    CHECK(!reparsed.build.has_value());
    CHECK(reparsed == no_build);
}

KRDBG_TEST(project_v2_writes_an_explicit_none_selection) {
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");
    pm::Project project = base_project();
    pm::Diagnostics defaults = pm::apply_catalog_defaults(project, catalog);
    CHECK(!defaults.has_errors());
    project.selections.groups["kernel"] = {};
    pm::Diagnostics validation = pm::validate_project(project, catalog);
    CHECK(!validation.has_errors());
    const std::string json = pm::project_to_json(project);
    CHECK(json.find("\"kernel\": null") != std::string::npos);

    pm::Diagnostics diagnostics;
    pm::Project parsed;
    CHECK(pm::project_from_json(json, catalog, parsed, diagnostics));
    CHECK(parsed.selections.has_group("kernel"));
    CHECK(parsed.selections.for_group("kernel").empty());
    CHECK(!parsed.selections.has_group("libraries") ||
          parsed.selections.for_group("libraries").size() == 6);
}

KRDBG_TEST(project_v2_rejects_unknown_fields_and_bad_shape) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 2, "target": "kr32",
      "sources": [], "mystery": 3
    })json",
                                 project, diagnostics));
    const pm::Diagnostic* diagnostic =
        find_code(diagnostics, pm::DiagnosticCode::UnknownField);
    CHECK(diagnostic != nullptr);
    if (diagnostic != nullptr) {
        CHECK_EQ(diagnostic->field, std::string("mystery"));
    }

    // A v1 document is read-only and is not accepted by the v2 parser.
    diagnostics = {};
    CHECK(!pm::project_from_json(kLegacyMultiTarget, project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({"format": "krproj", "version": 3,
      "target": "kr32", "sources": []})json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({"format": "krproj2", "version": 2,
      "target": "kr32", "sources": []})json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedFormat));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({"format": "krproj", "version": 2,
      "target": "kr64", "sources": []})json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidTarget));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({"format": "krproj", "version": 2,
      "sources": []})json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MissingField));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({"version": 2, "target": "kr32",
      "sources": []})json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MissingField));

    diagnostics = {};
    CHECK(!pm::project_from_json("not json at all", project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::JsonInvalid));

    diagnostics = {};
    CHECK(!pm::project_from_json("[1, 2]", project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::RootNotObject));

    // Duplicate JSON keys are rejected by the parser.
    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({"format": "krproj", "version": 2,
      "target": "kr32", "target": "kr32", "sources": []})json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::JsonInvalid));

    diagnostics = {};
    CHECK(!pm::project_from_json(R"json({
      "format": "krproj", "version": 2, "target": "kr32",
      "name": 3,
      "sources": "main.cpp",
      "selections": 7,
      "custom_objects": "x.kro",
      "build": 4
    })json",
                                 project, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::WrongType));
    CHECK(diagnostics.error_count() >= 5U);
}

KRDBG_TEST(project_v2_source_extensions_follow_the_catalog) {
    pm::Diagnostics diagnostics;
    pm::Project project;
    CHECK(pm::project_from_json(R"json({
      "format": "krproj", "version": 2, "target": "kr232",
      "sources": ["main.txt", "boot.s", "main.cpp"]
    })json",
                                 shipped_catalog("kr232"), project, diagnostics));
    const pm::Diagnostic* warning = find_code(
        diagnostics, pm::DiagnosticCode::UnsupportedSourceExtension);
    CHECK(warning != nullptr);
    if (warning != nullptr) {
        CHECK_EQ(warning->field, std::string("sources[0]"));
        CHECK(warning->severity == pm::DiagnosticSeverity::Warning);
    }
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));

    // Without a catalog the structural parser cannot know the target's
    // extensions and does not warn.
    diagnostics = {};
    CHECK(pm::project_from_json(R"json({
      "format": "krproj", "version": 2, "target": "kr232",
      "sources": ["main.txt"]
    })json",
                                 project, diagnostics));
    CHECK(!diagnostics.contains(
        pm::DiagnosticCode::UnsupportedSourceExtension));
}

// ---------------------------------------------------------------------------
// Selections against the catalog
// ---------------------------------------------------------------------------

KRDBG_TEST(project_v2_validates_selections_against_the_catalog) {
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");

    // A hand-built model with no selection is missing the required runtime.
    {
        pm::Project project = base_project();
        const pm::Diagnostics diagnostics = pm::validate_project(project, catalog);
        CHECK(has_code(diagnostics, pm::DiagnosticCode::MissingSelection));
    }
    // Defaults fill the omitted groups.
    {
        pm::Project project = base_project();
        const pm::Diagnostics defaults =
            pm::apply_catalog_defaults(project, catalog);
        CHECK(!defaults.has_errors());
        CHECK(!pm::validate_project(project, catalog).has_errors());
    }
    // Unknown group and unknown item.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"mystery": "x", "runtime": "ghost"}
        })json",
                                     catalog, project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::UnknownSelection));
        const pm::Diagnostic* group_diag =
            find_code(diagnostics, pm::DiagnosticCode::UnknownSelection);
        CHECK(group_diag != nullptr);
        bool saw_ghost = false;
        for (const pm::Diagnostic& item : diagnostics.items) {
            if (item.code == pm::DiagnosticCode::UnknownSelection &&
                item.message.find("ghost") != std::string::npos) {
                saw_ghost = true;
            }
        }
        CHECK(saw_ghost);
    }
    // One-of cardinality.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"runtime": ["standard", "full"]}
        })json",
                                     catalog, project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidSelection));
    }
    // Duplicate many selection.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"libraries": ["input", "input"]}
        })json",
                                     catalog, project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicateSelection));
    }
    // "none" is not allowed for the required runtime, but is allowed for the
    // optional kernel.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"runtime": null}
        })json",
                                     catalog, project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::SelectionNotAllowed));
    }
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"runtime": "standard", "libraries": [], "kernel": null}
        })json",
                                     catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
        CHECK(project.selections.has_group("libraries"));
        CHECK(project.selections.for_group("libraries").empty());
        CHECK(project.selections.has_group("kernel"));
    }
    // Listings support and target/optimization offer.
    {
        pm::Project project = base_project();
        project.listings = true;
        pm::Diagnostics defaults = pm::apply_catalog_defaults(project, catalog);
        CHECK(!defaults.has_errors());
        tc::TargetCatalog no_listings = catalog;
        no_listings.supports_listings = false;
        CHECK(has_code(pm::validate_project(project, no_listings),
                       pm::DiagnosticCode::ListingsUnsupported));

        tc::TargetCatalog old_only = catalog;
        old_only.optimization_levels = {"-O0"};
        old_only.default_optimization = "-O0";
        CHECK(has_code(pm::validate_project(project, old_only),
                       pm::DiagnosticCode::InvalidOptimization));

        tc::TargetCatalog wrong_target = shipped_catalog("kr32");
        CHECK(has_code(pm::validate_project(project, wrong_target),
                       pm::DiagnosticCode::TargetMismatch));
    }
}

KRDBG_TEST(project_v2_enforces_requires_and_conflicts) {
    ConstraintCatalog fixture;

    // x requires b: selecting the default a with x is a conflict.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"runtime": "a", "extras": ["x"]}
        })json",
                                     fixture.catalog, project, diagnostics));
        const pm::Diagnostic* conflict =
            find_code(diagnostics, pm::DiagnosticCode::Conflict);
        CHECK(conflict != nullptr);
        if (conflict != nullptr) {
            CHECK(conflict->message.find("requires") != std::string::npos);
        }
    }
    // y conflicts with a.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"runtime": "a", "extras": ["y"]}
        })json",
                                     fixture.catalog, project, diagnostics));
        const pm::Diagnostic* conflict =
            find_code(diagnostics, pm::DiagnosticCode::Conflict);
        CHECK(conflict != nullptr);
        if (conflict != nullptr) {
            CHECK(conflict->message.find("conflicts") != std::string::npos);
        }
    }
    // b + x is satisfied.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "selections": {"runtime": "b", "extras": ["x"]}
        })json",
                                     fixture.catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
    }
    // Defaults: a + x (x is a default) would violate x's requirement, so the
    // catalog defaults alone are not a valid selection.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232"
        })json",
                                     fixture.catalog, project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::Conflict));
    }
}

// ---------------------------------------------------------------------------
// Path, value and external/build rules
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
    CHECK(!pm::path_is_inside_root("/repo/project", "../other/main.cpp"));
    CHECK_EQ(pm::resolve_relative_path("/repo/project", "src/main.cpp"),
             std::string("/repo/project/src/main.cpp"));
    CHECK_EQ(pm::resolve_relative_path("C:/repo/project", "src/main.cpp"),
             std::string("C:/repo/project/src/main.cpp"));
}

KRDBG_TEST(project_v2_validates_source_paths_and_external_entries) {
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");

    // Absolute source.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "sources": ["C:/outside/main.cpp"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::AbsolutePath));
    }
    // Escaping source without an external declaration.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "sources": ["../shared/main.cpp"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
    }
    // Escaping source covered by an external entry.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "sources": ["../shared/main.cpp"],
          "external": [{"path": "../shared", "reason": "shared library"}]
        })json",
                                     catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
        CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalPathUsed));
    }
    // Duplicate sources after normalization.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "sources": ["src/main.cpp", "./src/main.cpp"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicatePath));
    }
    // Output and build_root must stay inside the root.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "output": "../out/game.kr232"
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
        diagnostics = {};
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "build_root": "../build"
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
    }
    // Include paths may escape only through external.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "include_paths": ["../shared/include"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
        diagnostics = {};
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "include_paths": ["../shared/include"],
          "external": [{"path": "../shared", "reason": "shared headers"}]
        })json",
                                     catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
    }
    // Custom objects: ordered, deduplicated, escape requires external.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "custom_objects": ["lib/a.kro", "lib/b.o", "lib/a.kro"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::DuplicatePath));
        diagnostics = {};
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "custom_objects": ["../lib/a.kro"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
        diagnostics = {};
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "custom_objects": ["../lib/a.kro", "lib/b.o"],
          "external": [{"path": "../lib", "reason": "prebuilt objects"}]
        })json",
                                     catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
        CHECK(project.custom_objects ==
              std::vector<std::string>({"../lib/a.kro", "lib/b.o"}));
    }
    // External entries need a reason and must not duplicate.
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "external": [{"path": "../shared"}]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalReasonMissing));
        diagnostics = {};
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "external": [{"path": "src", "reason": "inside"}]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalInsideRoot));
        CHECK(warning_count(diagnostics) == 1U);
    }
}

KRDBG_TEST(project_v2_validates_values_and_the_external_build) {
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");

    auto load = [&catalog](const std::string& json, pm::Diagnostics& diagnostics) {
        pm::Project project;
        const bool ok = pm::project_from_json(json, catalog, project, diagnostics);
        return std::make_pair(ok, project);
    };
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "optimization": "-O3"
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidOptimization));
    }
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "entry": "bad symbol", "base": "zzz"
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidValue));
        CHECK(diagnostics.error_count() >= 2U);
    }
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "defines": ["1BAD", "GOOD=1"]
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidDefine));
    }
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "build": {"kind": "cmake", "command": ["cmake"], "image": "out/g.kr232"}
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidBuildKind));
        diagnostics = {};
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "build": {"kind": "external", "command": [], "image": "out/g.kr232"}
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidBuildCommand));
        diagnostics = {};
        CHECK(!pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "build": {"kind": "external", "command": ["<cc>", "-P"], "image": "out/g.kr232"}
        })json",
                                     project, diagnostics));
        CHECK(has_code(diagnostics, pm::DiagnosticCode::UnknownPlaceholder));
    }
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "optimization": "-Os", "entry": "_start", "base": "512",
          "build": {"kind": "external",
                    "command": ["cmake", "-DKRC=<krc>", "-P", "build.cmake"],
                    "image": "out/game.kr232"}
        })json",
                                     catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
        CHECK(project.build.has_value());
        if (project.build.has_value()) {
            CHECK_EQ(project.build->kind, std::string("external"));
            CHECK(project.build->command ==
                  std::vector<std::string>({"cmake", "-DKRC=<krc>", "-P",
                                            "build.cmake"}));
            CHECK_EQ(project.build->image, std::string("out/game.kr232"));
        }
        pm::BuildToolchain toolchain;
        toolchain.krc = "C:/kr/krc.exe";
        toolchain.krld = "C:/kr/krld.exe";
        toolchain.sysroot = "C:/kr/sysroot";
        const pm::CommandResult expanded = pm::expand_build_command(
            {"cmake", "-DKRC=<krc>", "-DKRLD=<krld>", "-P", "build.cmake"},
            toolchain);
        CHECK(expanded.ok);
        CHECK(expanded.argv ==
              std::vector<std::string>({"cmake", "-DKRC=C:/kr/krc.exe",
                                        "-DKRLD=C:/kr/krld.exe", "-P",
                                        "build.cmake"}));
        CHECK(!pm::expand_build_command({}, toolchain).ok);
        CHECK(has_code(pm::expand_build_command({"<cc>"}, toolchain).diagnostics,
                       pm::DiagnosticCode::UnknownPlaceholder));
    }
    (void)load;
}

KRDBG_TEST(project_v2_absolute_external_covers_escape_with_a_root) {
    TempDir root;
    const std::string project_root = root.text();
    pm::Project project = base_project();
    project.sources = {"../shared/main.cpp"};
    const std::string absolute =
        (root.path.parent_path() / "shared").generic_string();
    project.external.push_back({absolute, "shared library"});
    pm::Diagnostics defaults =
        pm::apply_catalog_defaults(project, shipped_catalog("kr232"));
    CHECK(!defaults.has_errors());
    const pm::Diagnostics diagnostics =
        pm::validate_project(project, shipped_catalog("kr232"), project_root);
    CHECK(!diagnostics.has_errors());
    CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalPathUsed));
}

// ---------------------------------------------------------------------------
// Discovery and file I/O
// ---------------------------------------------------------------------------

KRDBG_TEST(project_v2_discovers_one_project_per_root) {
    TempDir dir;

    // Empty folder.
    pm::DiscoveryResult discovered = pm::discover_project(dir.text());
    CHECK(!discovered.ok);
    CHECK(has_code(discovered.diagnostics,
                   pm::DiagnosticCode::ProjectFileNotFound));

    // One v2 file.
    dir.write("formtest.kr232proj", kMinimalV2);
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(!discovered.legacy);
    CHECK_EQ(discovered.location.root, dir.path.lexically_normal().generic_string());
    CHECK_EQ(discovered.location.file,
             (dir.path / "formtest.kr232proj").generic_string());

    // Discovery from the file path.
    const pm::DiscoveryResult by_file =
        pm::discover_project(dir.child("formtest.kr232proj"));
    CHECK(by_file.ok);
    CHECK_EQ(by_file.location.file, discovered.location.file);

    // Two v2 files are ambiguous.
    dir.write("other.kr32proj", R"json({"format":"krproj","version":2,"target":"kr32","sources":[]})json");
    discovered = pm::discover_project(dir.text());
    CHECK(!discovered.ok);
    CHECK(has_code(discovered.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));

    // A v2 file wins over a legacy document in the same folder.
    dir.remove("other.kr32proj");
    dir.write("project.krproj", kLegacyMultiTarget);
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(!discovered.legacy);
    CHECK_EQ(discovered.location.file,
             (dir.path / "formtest.kr232proj").generic_string());

    // Asking for the legacy file explicitly while a v2 file exists is refused.
    const pm::DiscoveryResult explicit_legacy =
        pm::discover_project(dir.child("project.krproj"));
    CHECK(!explicit_legacy.ok);
    CHECK(has_code(explicit_legacy.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));

    // Without the v2 file the legacy document is discovered for migration.
    dir.remove("formtest.kr232proj");
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(discovered.legacy);
    CHECK_EQ(discovered.location.file,
             (dir.path / "project.krproj").generic_string());

    // Two legacy files are ambiguous too.
    dir.write("old.krproj", kLegacyMultiTarget);
    discovered = pm::discover_project(dir.text());
    CHECK(!discovered.ok);
    CHECK(has_code(discovered.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));

    // A non-project file and a missing path.
    dir.write("main.cpp", "int main() {}\n");
    CHECK(has_code(pm::discover_project(dir.child("main.cpp")).diagnostics,
                   pm::DiagnosticCode::NotAProjectFile));
    CHECK(has_code(pm::discover_project(dir.child("gone.kr32proj")).diagnostics,
                   pm::DiagnosticCode::RootNotFound));
}

KRDBG_TEST(project_v2_load_checks_target_extension_and_catalogue) {
    TempDir dir;
    dir.write("formtest.kr232proj", kMinimalV2);

    // Structural load: no defaults applied, no catalog rules.
    pm::LoadResult loaded = pm::load_project(dir.child("formtest.kr232proj"));
    CHECK(loaded.ok);
    CHECK(!loaded.legacy);
    CHECK(loaded.project.selections.groups.empty());
    CHECK_EQ(loaded.project.target, std::string("kr232"));

    // Full load applies the catalog defaults and validates.
    const tc::TargetCatalog& kr232 = shipped_catalog("kr232");
    loaded = pm::load_project(dir.child("formtest.kr232proj"), &kr232);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.project.selections.single("runtime"),
             std::string("standard"));

    // Wrong catalog for the target.
    const tc::TargetCatalog& kr32 = shipped_catalog("kr32");
    loaded = pm::load_project(dir.child("formtest.kr232proj"), &kr32);
    CHECK(!loaded.ok);
    CHECK(has_code(loaded.diagnostics, pm::DiagnosticCode::TargetMismatch));

    // Document target disagrees with the extension.
    dir.remove("formtest.kr232proj");
    dir.write("broken.kr32proj",
              R"json({"format":"krproj","version":2,"target":"kr232","sources":[]})json");
    const pm::LoadResult broken =
        pm::load_project(dir.child("broken.kr32proj"), &kr232);
    CHECK(!broken.ok);
    const pm::Diagnostic* mismatch =
        find_code(broken.diagnostics, pm::DiagnosticCode::TargetMismatch);
    CHECK(mismatch != nullptr);
    if (mismatch != nullptr) {
        CHECK(mismatch->message.find("kr232") != std::string::npos);
        CHECK(mismatch->message.find("kr32") != std::string::npos);
    }
    CHECK(pm::discover_project(dir.text()).ok);
}

KRDBG_TEST(project_v2_saves_and_reloads) {
    TempDir dir;
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");
    pm::Project project = base_project();
    project.sources = {"main.cpp", "extra.cpp"};
    project.description = "saved project";
    pm::Diagnostics defaults = pm::apply_catalog_defaults(project, catalog);
    CHECK(!defaults.has_errors());

    const std::string file = dir.child("formtest.kr232proj");
    pm::Diagnostics diagnostics;
    CHECK(pm::save_project_file(file, project, catalog, diagnostics));
    CHECK(!diagnostics.has_errors());
    CHECK(dir.exists("formtest.kr232proj"));

    pm::LoadResult loaded = pm::load_project(file, &catalog);
    CHECK(loaded.ok);
    CHECK(loaded.project == project);
    CHECK_EQ(pm::project_to_json(loaded.project),
             pm::project_to_json(project));

    // Saving over the same document is fine.
    diagnostics = {};
    project.description = "edited";
    CHECK(pm::save_project_file(file, project, catalog, diagnostics));

    // Legacy extension and mismatched extension are refused.
    diagnostics = {};
    CHECK(!pm::save_project_file(dir.child("formtest.krproj"), project,
                                 catalog, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::NotAProjectFile));
    diagnostics = {};
    CHECK(!pm::save_project_file(dir.child("formtest.kr32proj"), project,
                                 catalog, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::TargetMismatch));

    // Another project file in the folder blocks the save.
    dir.write("other.kr32proj",
              R"json({"format":"krproj","version":2,"target":"kr32","sources":[]})json");
    diagnostics = {};
    CHECK(!pm::save_project_file(dir.child("new.kr232proj"), project, catalog,
                                 diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MultipleProjectFiles));
    dir.remove("other.kr32proj");

    // A legacy sibling blocks a new v2 save too (one active project per folder).
    dir.write("project.krproj", kLegacyMultiTarget);
    diagnostics = {};
    CHECK(!pm::save_project_file(dir.child("new.kr232proj"), project, catalog,
                                 diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MultipleProjectFiles));
    dir.remove("project.krproj");

    // A bare draft (target + sources only) saves with the catalog defaults
    // applied, and a reload has the same selections.
    {
        TempDir fresh;
        pm::Project bare;
        bare.target = "kr232";
        bare.name = "bare";
        bare.sources = {"main.cpp"};
        pm::Diagnostics bare_diags;
        CHECK(pm::save_project_file(fresh.child("bare.kr232proj"), bare,
                                    catalog, bare_diags));
        const pm::LoadResult bare_loaded =
            pm::load_project(fresh.child("bare.kr232proj"), &catalog);
        CHECK(bare_loaded.ok);
        CHECK_EQ(bare_loaded.project.selections.single("runtime"),
                 std::string("standard"));
        CHECK_EQ(bare_loaded.project.selections.for_group("libraries").size(),
                 static_cast<std::size_t>(6));
    }

    // An invalid model is not written (in a folder with no other project).
    TempDir clean;
    pm::Project invalid = project;
    invalid.selections.set_single("runtime", "ghost");
    diagnostics = {};
    CHECK(!pm::save_project_file(clean.child("bad.kr232proj"), invalid, catalog,
                                 diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnknownSelection));
    CHECK(!clean.exists("bad.kr232proj"));
}

KRDBG_TEST(project_v2_retargets_selections_for_save_as) {
    const tc::TargetCatalog& kr232 = shipped_catalog("kr232");
    const tc::TargetCatalog& kr32 = shipped_catalog("kr32");
    const tc::TargetCatalog& kr216 = shipped_catalog("kr216");

    pm::Project project = base_project("kr232");
    project.optimization = "-Os";
    project.listings = true;
    pm::Diagnostics defaults = pm::apply_catalog_defaults(project, kr232);
    CHECK(!defaults.has_errors());
    project.selections.set("libraries", {"display", "input", "cons"});
    project.selections.set_single("kernel", "minimal");

    pm::Diagnostics diagnostics = pm::retarget_project(project, kr32);
    CHECK(!diagnostics.has_errors());
    CHECK_EQ(project.target, std::string("kr32"));
    CHECK_EQ(project.optimization, std::string("-Os"));
    CHECK(project.listings);
    CHECK_EQ(project.selections.single("runtime"), std::string("standard"));
    CHECK(!project.selections.has_group("libraries"));
    CHECK(!project.selections.has_group("kernel"));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::RetargetReset));
    bool named_library = false;
    bool named_kernel = false;
    for (const pm::Diagnostic& item : diagnostics.items) {
        if (item.code == pm::DiagnosticCode::RetargetReset) {
            CHECK(item.severity == pm::DiagnosticSeverity::Warning);
            if (item.field == "selections.libraries") {
                named_library = true;
                CHECK(item.message.find("display") != std::string::npos);
                CHECK(item.message.find("input") != std::string::npos);
            }
            if (item.field == "selections.kernel") {
                named_kernel = true;
                CHECK(item.message.find("minimal") != std::string::npos);
            }
        }
    }
    CHECK(named_library);
    CHECK(named_kernel);
    CHECK(!pm::validate_project(project, kr32).has_errors());

    // Retargeting a kr32 project to kr232 adds the new groups' defaults.
    pm::Project other = base_project("kr32");
    CHECK(!pm::apply_catalog_defaults(other, kr32).has_errors());
    pm::Diagnostics to_232 = pm::retarget_project(other, kr232);
    CHECK(!to_232.has_errors());
    CHECK_EQ(other.target, std::string("kr232"));
    CHECK_EQ(other.selections.single("runtime"), std::string("standard"));
    CHECK(other.selections.for_group("libraries").size() == 6U);
    CHECK(!other.selections.has_group("kernel"));

    // Kernels that do not exist for kr216 are dropped, and the target change
    // is clean for an otherwise default project.
    pm::Project with_kernel = base_project("kr232");
    with_kernel.selections.set_single("kernel", "minimal");
    CHECK(!pm::apply_catalog_defaults(with_kernel, kr232).has_errors());
    pm::Diagnostics to_216 = pm::retarget_project(with_kernel, kr216);
    CHECK(!to_216.has_errors());
    CHECK(!with_kernel.selections.has_group("kernel"));
    CHECK_EQ(with_kernel.selections.single("runtime"), std::string("standard"));
}

KRDBG_TEST(project_v2_retarget_resets_unavailable_optimization_and_listings) {
    const tc::TargetCatalog& kr232 = shipped_catalog("kr232");
    pm::Project project = base_project("kr232");
    project.optimization = "-Os";
    project.listings = true;
    CHECK(!pm::apply_catalog_defaults(project, kr232).has_errors());

    tc::TargetCatalog restricted = shipped_catalog("kr32");
    restricted.optimization_levels = {"-O0", "-O2"};
    restricted.default_optimization = "-O2";
    restricted.supports_listings = false;
    const pm::Diagnostics diagnostics = pm::retarget_project(project, restricted);
    CHECK(!diagnostics.has_errors());
    CHECK_EQ(project.optimization, std::string("-O2"));
    CHECK(!project.listings);
    CHECK(has_code(diagnostics, pm::DiagnosticCode::RetargetReset));
    bool named_optimization = false;
    bool named_listings = false;
    for (const pm::Diagnostic& item : diagnostics.items) {
        if (item.code == pm::DiagnosticCode::RetargetReset &&
            item.field == "optimization") {
            named_optimization = true;
        }
        if (item.code == pm::DiagnosticCode::RetargetReset &&
            item.field == "listings") {
            named_listings = true;
        }
    }
    CHECK(named_optimization);
    CHECK(named_listings);
}

// ---------------------------------------------------------------------------
// Legacy v1 read-only reader and conversion
// ---------------------------------------------------------------------------

KRDBG_TEST(project_v1_reads_the_legacy_document_read_only) {
    pm::v1::Project legacy;
    pm::Diagnostics diagnostics;
    CHECK(pm::v1::project_from_json(kLegacyMultiTarget, legacy, diagnostics));
    CHECK(!diagnostics.has_errors());
    CHECK_EQ(legacy.version, 1u);
    CHECK_EQ(legacy.name, std::string("multi"));
    CHECK_EQ(legacy.description, std::string("every field"));
    CHECK_EQ(legacy.build_root, std::string("out/build"));
    CHECK(legacy.sources ==
          std::vector<std::string>({"main.cpp", "shared.cpp", "win32.cpp"}));
    CHECK_EQ(legacy.targets.size(), static_cast<std::size_t>(3));
    CHECK(legacy.targets.at("kr32").far_calls);
    CHECK(legacy.targets.at("kr32").sources.add ==
          std::vector<std::string>({"input_kr32.cpp"}));
    CHECK(legacy.targets.at("kr32").sources.exclude ==
          std::vector<std::string>({"win32.cpp"}));
    CHECK(legacy.targets.at("kr32").optimization == std::string("-O1"));
    CHECK(legacy.targets.at("kr232").optimization == std::string("-Os"));
    CHECK(legacy.targets.at("kr216").libraries == pm::v1::AutoMode::Auto);
    CHECK_EQ(legacy.external.size(), static_cast<std::size_t>(1));
    CHECK(legacy.build.has_value());
    CHECK(pm::legacy_target_choices(legacy) ==
          std::vector<std::string>({"kr32", "kr216", "kr232"}));

    // Rejections.
    diagnostics = {};
    CHECK(!pm::v1::project_from_json(kMinimalV2, legacy, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));
    diagnostics = {};
    CHECK(!pm::v1::project_from_json(R"json({
      "format": "krproj", "version": 1, "sources": [], "targets": {"kr32": {}},
      "mystery": 1
    })json",
                                     legacy, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnknownField));
    diagnostics = {};
    CHECK(!pm::v1::project_from_json(R"json({
      "format": "krproj", "version": 1, "sources": [], "targets": {"kr64": {}}
    })json",
                                     legacy, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidTarget));
    diagnostics = {};
    CHECK(!pm::v1::project_from_json(R"json({
      "format": "krproj", "version": 1, "sources": [], "targets": {}
    })json",
                                     legacy, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::NoTargets));
}

KRDBG_TEST(project_v1_loads_for_migration_without_modifying_the_file) {
    TempDir dir;
    const std::string original = std::string(kLegacyMultiTarget);
    dir.write("project.krproj", original);

    pm::LoadResult loaded =
        pm::load_project(dir.text(), &shipped_catalog("kr232"));
    CHECK(loaded.ok);
    CHECK(loaded.legacy);
    CHECK(loaded.project.target.empty());
    CHECK_EQ(loaded.legacy_project.name, std::string("multi"));
    CHECK_EQ(loaded.legacy_project.targets.size(), static_cast<std::size_t>(3));
    CHECK_EQ(loaded.location.file,
             (dir.path / "project.krproj").generic_string());
    CHECK_EQ(loaded.diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK_EQ(dir.read("project.krproj"), original);
    CHECK(!dir.exists("project.krproj.bak"));
}

KRDBG_TEST(project_v1_conversion_flattens_sources_and_maps_fields) {
    pm::v1::Project legacy;
    pm::Diagnostics parsed;
    CHECK(pm::v1::project_from_json(kLegacyMultiTarget, legacy, parsed));

    // kr232: shared minus win32.cpp plus input_kr232.cpp.
    pm::LegacyConversionResult converted =
        pm::convert_legacy_project(legacy, shipped_catalog("kr232"), "kr232");
    CHECK(converted.ok);
    CHECK(!converted.diagnostics.has_errors());
    const pm::Project& project = converted.project;
    CHECK_EQ(project.version, 2u);
    CHECK_EQ(project.target, std::string("kr232"));
    CHECK_EQ(project.name, std::string("multi"));
    CHECK_EQ(project.description, std::string("every field"));
    CHECK_EQ(project.build_root, std::string("out/build"));
    // kr232 excludes nothing, so win32.cpp stays; the target's addition is
    // appended after the shared list.
    CHECK(project.sources ==
          std::vector<std::string>({"main.cpp", "shared.cpp", "win32.cpp",
                                    "input_kr232.cpp"}));
    CHECK_EQ(project.optimization, std::string("-Os"));
    CHECK(project.listings);
    CHECK(project.include_paths == std::vector<std::string>({"kr232/inc"}));
    CHECK(project.defines == std::vector<std::string>({"KR232=1"}));
    CHECK(!project.far_calls);
    CHECK(project.output.empty());
    CHECK(project.entry.empty());
    CHECK(project.base.empty());
    CHECK(project.custom_objects.empty());
    CHECK_EQ(project.selections.single("runtime"), std::string("standard"));
    CHECK_EQ(project.selections.for_group("libraries").size(),
             static_cast<std::size_t>(6));
    CHECK(!project.selections.has_group("kernel"));
    CHECK_EQ(project.external.size(), static_cast<std::size_t>(1));
    CHECK(project.build.has_value());
    CHECK(has_code(converted.diagnostics,
                   pm::DiagnosticCode::LegacyTargetsDropped));
    CHECK(!converted.diagnostics.contains(
        pm::DiagnosticCode::LegacyManualObjects));
    bool named_dropped = false;
    for (const pm::Diagnostic& item : converted.diagnostics.items) {
        if (item.code == pm::DiagnosticCode::LegacyTargetsDropped) {
            CHECK(item.severity == pm::DiagnosticSeverity::Warning);
            named_dropped = item.message.find("kr32") != std::string::npos &&
                            item.message.find("kr216") != std::string::npos;
        }
    }
    CHECK(named_dropped);
    CHECK(!pm::validate_project(project, shipped_catalog("kr232")).has_errors());

    // kr32: its own profile fields, including far_calls and output.
    pm::LegacyConversionResult kr32 =
        pm::convert_legacy_project(legacy, shipped_catalog("kr32"), "kr32");
    CHECK(kr32.ok);
    const pm::Project& p32 = kr32.project;
    CHECK(p32.sources ==
          std::vector<std::string>({"main.cpp", "shared.cpp", "input_kr32.cpp"}));
    CHECK_EQ(p32.optimization, std::string("-O1"));
    CHECK(p32.listings);
    CHECK_EQ(p32.output, std::string("artifacts/game.kr32"));
    CHECK_EQ(p32.entry, std::string("_start"));
    CHECK_EQ(p32.base, std::string("0x200"));
    CHECK(p32.far_calls);
    CHECK(p32.include_paths == std::vector<std::string>({"include"}));
    CHECK(p32.defines ==
          std::vector<std::string>({"KR32=1", "DEBUG"}));
    CHECK_EQ(p32.selections.single("runtime"), std::string("standard"));
    CHECK(!p32.selections.has_group("libraries"));
    CHECK(has_code(kr32.diagnostics, pm::DiagnosticCode::LegacyTargetsDropped));

    // The chosen target must be enabled and the catalog must match it.
    pm::LegacyConversionResult missing =
        pm::convert_legacy_project(legacy, shipped_catalog("kr232"), "kr232");
    CHECK(missing.ok);
    pm::v1::Project single;
    pm::Diagnostics single_diag;
    CHECK(pm::v1::project_from_json(R"json({
      "format": "krproj", "version": 1, "sources": ["main.cpp"],
      "targets": {"kr32": {}}
    })json",
                                    single, single_diag));
    CHECK(pm::legacy_target_choices(single) ==
          std::vector<std::string>({"kr32"}));
    const pm::LegacyConversionResult not_enabled =
        pm::convert_legacy_project(single, shipped_catalog("kr232"), "kr232");
    CHECK(!not_enabled.ok);
    CHECK(has_code(not_enabled.diagnostics, pm::DiagnosticCode::InvalidTarget));
    const pm::LegacyConversionResult wrong_catalog =
        pm::convert_legacy_project(single, shipped_catalog("kr232"), "kr32");
    CHECK(!wrong_catalog.ok);
    CHECK(has_code(wrong_catalog.diagnostics,
                   pm::DiagnosticCode::TargetMismatch));
}

KRDBG_TEST(project_v1_conversion_preserves_manual_objects_with_warnings) {
    constexpr std::string_view document = R"json({
      "format": "krproj", "version": 1,
      "sources": ["main.cpp"],
      "targets": {
        "kr232": {
          "libraries": ["lib/a.kro", "lib/b.kro"],
          "runtime": ["rt/entry.kro"]
        }
      }
    })json";
    pm::v1::Project legacy;
    pm::Diagnostics parsed;
    CHECK(pm::v1::project_from_json(document, legacy, parsed));

    const pm::LegacyConversionResult converted =
        pm::convert_legacy_project(legacy, shipped_catalog("kr232"), "kr232");
    CHECK(converted.ok);
    CHECK(!converted.diagnostics.has_errors());
    // Manual runtime units first, then library objects, in their recorded order.
    CHECK(converted.project.custom_objects ==
          std::vector<std::string>({"rt/entry.kro", "lib/a.kro", "lib/b.kro"}));
    int manual_warnings = 0;
    bool runtime_named = false;
    bool library_named = false;
    for (const pm::Diagnostic& item : converted.diagnostics.items) {
        if (item.code == pm::DiagnosticCode::LegacyManualObjects) {
            ++manual_warnings;
            CHECK(item.severity == pm::DiagnosticSeverity::Warning);
            if (item.field.find("runtime") != std::string::npos) {
                runtime_named = item.message.find("rt/entry.kro") !=
                                std::string::npos;
            }
            if (item.field.find("libraries") != std::string::npos) {
                library_named = item.message.find("lib/b.kro") !=
                                std::string::npos;
            }
        }
    }
    CHECK_EQ(manual_warnings, 2);
    CHECK(runtime_named);
    CHECK(library_named);
    // The catalog defaults are still selected.
    CHECK_EQ(converted.project.selections.single("runtime"),
             std::string("standard"));
    CHECK_EQ(converted.project.selections.for_group("libraries").size(),
             static_cast<std::size_t>(6));
    CHECK(!pm::validate_project(converted.project, shipped_catalog("kr232"))
               .has_errors());
}

KRDBG_TEST(project_v1_conversion_save_backs_up_the_legacy_file) {
    TempDir dir;
    const std::string original = std::string(kLegacyMultiTarget);
    dir.write("project.krproj", original);

    pm::v1::Project legacy;
    pm::Diagnostics parsed;
    CHECK(pm::v1::project_from_json(original, legacy, parsed));
    const pm::LegacyConversionResult converted =
        pm::convert_legacy_project(legacy, shipped_catalog("kr232"), "kr232");
    CHECK(converted.ok);

    const std::string new_path = dir.child("multi.kr232proj");
    const pm::LegacySaveResult saved = pm::save_converted_legacy_project(
        dir.child("project.krproj"), new_path, converted.project,
        shipped_catalog("kr232"));
    CHECK(saved.ok);
    CHECK(!saved.diagnostics.has_errors());
    CHECK_EQ(saved.location.file, (dir.path / "multi.kr232proj").generic_string());
    CHECK_EQ(saved.location.root, dir.path.lexically_normal().generic_string());
    CHECK_EQ(saved.backup_path,
             (dir.path / "project.krproj.bak").generic_string());
    CHECK(dir.exists("multi.kr232proj"));
    CHECK(!dir.exists("project.krproj"));
    CHECK(dir.exists("project.krproj.bak"));
    CHECK_EQ(dir.read("project.krproj.bak"), original);

    const pm::LoadResult reloaded =
        pm::load_project(dir.text(), &shipped_catalog("kr232"));
    CHECK(reloaded.ok);
    CHECK(!reloaded.legacy);
    CHECK_EQ(reloaded.location.file, saved.location.file);
    CHECK(reloaded.project == converted.project);
}

KRDBG_TEST(project_v1_conversion_save_refuses_collisions_and_failures) {
    TempDir dir;
    const std::string original = std::string(kLegacyMultiTarget);
    const std::string legacy_file = dir.child("project.krproj");
    const std::string new_path = dir.child("multi.kr232proj");

    pm::v1::Project legacy;
    pm::Diagnostics parsed;
    CHECK(pm::v1::project_from_json(original, legacy, parsed));
    const pm::LegacyConversionResult converted =
        pm::convert_legacy_project(legacy, shipped_catalog("kr232"), "kr232");
    CHECK(converted.ok);

    // Existing destination: refused, existing content and the legacy file kept.
    dir.write("project.krproj", original);
    dir.write("multi.kr232proj", "do not overwrite");
    pm::LegacySaveResult saved = pm::save_converted_legacy_project(
        legacy_file, new_path, converted.project, shipped_catalog("kr232"));
    CHECK(!saved.ok);
    CHECK(has_code(saved.diagnostics, pm::DiagnosticCode::FileExists));
    CHECK_EQ(dir.read("project.krproj"), original);
    CHECK_EQ(dir.read("multi.kr232proj"), std::string("do not overwrite"));
    CHECK(!dir.exists("project.krproj.bak"));
    dir.remove("multi.kr232proj");

    // Existing backup: refused, backup content kept.
    dir.write("project.krproj.bak", "older backup");
    saved = pm::save_converted_legacy_project(legacy_file, new_path,
                                              converted.project,
                                              shipped_catalog("kr232"));
    CHECK(!saved.ok);
    CHECK(has_code(saved.diagnostics, pm::DiagnosticCode::FileExists));
    CHECK_EQ(dir.read("project.krproj"), original);
    CHECK_EQ(dir.read("project.krproj.bak"), std::string("older backup"));
    CHECK(!dir.exists("multi.kr232proj"));
    dir.remove("project.krproj.bak");

    // Invalid converted model: refused before any write.
    pm::Project invalid = converted.project;
    invalid.selections.set_single("runtime", "ghost");
    saved = pm::save_converted_legacy_project(legacy_file, new_path, invalid,
                                              shipped_catalog("kr232"));
    CHECK(!saved.ok);
    CHECK(has_code(saved.diagnostics, pm::DiagnosticCode::UnknownSelection));
    CHECK_EQ(dir.read("project.krproj"), original);
    CHECK(!dir.exists("multi.kr232proj"));
    CHECK(!dir.exists("project.krproj.bak"));

    // Target/extension mismatch: refused.
    saved = pm::save_converted_legacy_project(legacy_file,
                                              dir.child("multi.kr32proj"),
                                              converted.project,
                                              shipped_catalog("kr232"));
    CHECK(!saved.ok);
    CHECK(has_code(saved.diagnostics, pm::DiagnosticCode::TargetMismatch));
    CHECK_EQ(dir.read("project.krproj"), original);

    // Another active project in the folder: refused.
    dir.write("other.kr32proj",
              R"json({"format":"krproj","version":2,"target":"kr32","sources":[]})json");
    saved = pm::save_converted_legacy_project(legacy_file, new_path,
                                              converted.project,
                                              shipped_catalog("kr232"));
    CHECK(!saved.ok);
    CHECK(has_code(saved.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));
    CHECK_EQ(dir.read("project.krproj"), original);
    CHECK(!dir.exists("multi.kr232proj"));
    dir.remove("other.kr32proj");

    // A legacy model without the chosen target cannot be converted.
    const pm::LegacyConversionResult not_enabled =
        pm::convert_legacy_project(legacy, shipped_catalog("kr232"), "kr64");
    CHECK(!not_enabled.ok);
    CHECK(has_code(not_enabled.diagnostics,
                   pm::DiagnosticCode::InvalidTarget));
}
