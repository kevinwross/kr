#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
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

const pm::Diagnostic* find_diag(const pm::Diagnostics& diagnostics,
                                pm::DiagnosticCode code,
                                std::string_view field) {
    for (const pm::Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.code == code && diagnostic.field == field) {
            return &diagnostic;
        }
    }
    return nullptr;
}

bool has_diag(const pm::Diagnostics& diagnostics, pm::DiagnosticCode code,
              std::string_view field) {
    return find_diag(diagnostics, code, field) != nullptr;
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

pm::TargetCatalogMap catalogs_for(
    std::initializer_list<std::string_view> targets) {
    pm::TargetCatalogMap map;
    for (const std::string_view target : targets) {
        map.emplace(std::string(target), &shipped_catalog(target));
    }
    return map;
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

constexpr std::string_view kMinimalV3 = R"json({
  "format": "krproj",
  "version": 3,
  "sources": ["main.cpp"],
  "targets": {
    "kr232": {}
  }
})json";

constexpr std::string_view kMultiTargetV3 = R"json({
  "format": "krproj", "version": 3,
  "name": "formtest", "description": "multi-target form test",
  "build_root": "out/build",
  "sources": ["sources/main.cpp", "sources/shared.cpp"],
  "targets": {
    "kr32": {
      "optimization": "-O1", "listings": true,
      "selections": { "runtime": "standard" },
      "output": "artifacts/formtest.kr32", "entry": "_start",
      "base": "0x10000", "far_calls": true,
      "include_paths": ["include/kr32"], "defines": ["KR32=1", "DEBUG"]
    },
    "kr232": {
      "optimization": "-Os",
      "selections": { "runtime": "standard", "libraries": ["display", "input"], "kernel": "minimal" },
      "include_paths": ["include/kr232", "../shared/inc"],
      "defines": ["KR232=1"],
      "custom_objects": ["custom/extra.kro"]
    },
    "kr216": { "optimization": "-O0" }
  },
  "external": [{"path": "../shared", "reason": "shared library"}],
  "build": {
    "kind": "external",
    "command": ["cmake", "-DKRC=<krc>", "-P", "build.cmake"],
    "image": "out/build/formtest.kr232"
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
        CHECK(has_code(diagnostics, pm::DiagnosticCode::PathEscapesRoot));
    }
    // Absolute source covered by an absolute external entry (another drive).
    {
        pm::Diagnostics diagnostics;
        pm::Project project;
        CHECK(pm::project_from_json(R"json({
          "format": "krproj", "version": 2, "target": "kr232",
          "sources": ["C:/outside/main.cpp"],
          "external": [{"path": "C:/outside", "reason": "other drive"}]
        })json",
                                    catalog, project, diagnostics));
        CHECK(!diagnostics.has_errors());
        CHECK(has_code(diagnostics, pm::DiagnosticCode::ExternalPathUsed));
        CHECK_EQ(project.sources.front(), std::string("C:/outside/main.cpp"));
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

// ---------------------------------------------------------------------------
// Version 3 multi-target document
// ---------------------------------------------------------------------------

KRDBG_TEST(project_v3_file_names_versions_and_profile_helpers) {
    CHECK_EQ(pm::kMultiTargetProjectFormatVersion, 3u);
    CHECK_EQ(pm::kMultiTargetProjectExtension, std::string_view(".krproj"));
    CHECK(pm::is_multi_target_project_file_name("formtest.krproj"));
    CHECK(!pm::is_multi_target_project_file_name(".krproj"));
    CHECK(!pm::is_multi_target_project_file_name("formtest.kr232proj"));
    CHECK(pm::is_project_file_name("formtest.krproj"));
    CHECK_EQ(pm::multi_target_project_file_name("formtest"),
             std::string("formtest.krproj"));
    CHECK_EQ(pm::multi_target_project_file_name(""),
             std::string("project.krproj"));
    CHECK_EQ(pm::multi_target_project_file_name("done.krproj"),
             std::string("done.krproj"));

    CHECK(pm::project_document_version(kMinimalV3) ==
          std::optional<std::uint32_t>(3u));
    CHECK(pm::project_document_version(kMinimalV2) ==
          std::optional<std::uint32_t>(2u));
    CHECK(pm::project_document_version(kLegacyMultiTarget) ==
          std::optional<std::uint32_t>(1u));
    CHECK(!pm::project_document_version("not json").has_value());
    CHECK(!pm::project_document_version("[]").has_value());
    CHECK(!pm::project_document_version(R"json({"format":"krproj"})json")
               .has_value());
    CHECK(!pm::project_document_version(
               R"json({"format":"krproj","version":"3"})json")
               .has_value());
    CHECK(!pm::project_document_version(
               R"json({"format":"krproj","version":-1})json")
               .has_value());

    // Defaults and shared-field resolution.
    pm::MultiTargetProject multi;
    CHECK_EQ(multi.version, 3u);
    CHECK_EQ(multi.build_root, std::string(".krdbg/build"));
    CHECK(multi.targets.empty());
    multi.name = "orbits";
    CHECK_EQ(pm::resolve_name(multi, "C:/work/ignored"),
             std::string("orbits"));
    CHECK_EQ(pm::resolve_build_root(multi), std::string(".krdbg/build"));
    CHECK_EQ(pm::resolve_project_file(multi, "C:/work"),
             std::string("C:/work/orbits.krproj"));
    pm::MultiTargetProject unnamed;
    CHECK_EQ(pm::resolve_name(unnamed, "C:/work/orbits"),
             std::string("orbits"));
    CHECK_EQ(pm::resolve_name(pm::MultiTargetProject{}, ""),
             std::string("project"));
    unnamed.build_root = "";
    CHECK_EQ(pm::resolve_build_root(unnamed), std::string(".krdbg/build"));
    CHECK_EQ(pm::resolve_project_file(pm::MultiTargetProject{}, ""),
             std::string("project.krproj"));
    CHECK_EQ(pm::resolve_project_file(pm::MultiTargetProject{}, "C:/work"),
             std::string("C:/work/work.krproj"));

    // A v2 project promotes to a one-profile v3 document and resolves back.
    pm::Project source = base_project("kr232");
    source.optimization = "-Os";
    source.listings = true;
    source.output = "out/game.kr232";
    source.entry = "_start";
    source.base = "0x100";
    source.far_calls = true;
    source.include_paths = {"include"};
    source.defines = {"KR232=1"};
    source.custom_objects = {"custom/a.kro"};
    source.selections.set_single("runtime", "standard");
    source.external.push_back({"../shared", "shared"});
    pm::ExternalBuild build;
    build.command = {"cmake", "-P", "build.cmake"};
    build.image = "out/game.kr232";
    source.build = build;

    const pm::MultiTargetProject promoted =
        pm::multi_target_from_project(source);
    CHECK_EQ(promoted.version, 3u);
    CHECK_EQ(promoted.name, source.name);
    CHECK_EQ(promoted.description, source.description);
    CHECK(promoted.sources == source.sources);
    CHECK(promoted.external == source.external);
    CHECK(promoted.build == source.build);
    CHECK(promoted.targets.size() == 1u);
    CHECK(pm::has_target_profile(promoted, "kr232"));
    CHECK(!pm::has_target_profile(promoted, "kr32"));
    CHECK(pm::target_profile_ids(promoted) ==
          std::vector<std::string>({"kr232"}));

    const pm::TargetResolutionResult resolved =
        pm::resolve_target_project(promoted, "kr232");
    CHECK(resolved.ok);
    CHECK(!resolved.diagnostics.has_errors());
    CHECK_EQ(resolved.project.version, 2u);
    CHECK_EQ(resolved.project.target, std::string("kr232"));
    CHECK(resolved.project == source);
    CHECK(pm::target_profile_from_project(source) ==
          promoted.targets.at("kr232"));

    // Canonical order for profiled ids; unknown ids follow in map order so a
    // malformed model can still be inspected.
    pm::MultiTargetProject ordered;
    ordered.targets["kr232"] = {};
    ordered.targets["kr32"] = {};
    ordered.targets["kr216"] = {};
    CHECK(pm::target_profile_ids(ordered) ==
          std::vector<std::string>({"kr32", "kr216", "kr232"}));
    ordered.targets["kr64"] = {};
    CHECK(pm::target_profile_ids(ordered) ==
          std::vector<std::string>({"kr32", "kr216", "kr232", "kr64"}));
    CHECK(pm::has_target_profile(ordered, "kr64"));

    // Missing, unknown and empty target selections fail with InvalidTarget.
    const pm::TargetResolutionResult missing =
        pm::resolve_target_project(promoted, "kr32");
    CHECK(!missing.ok);
    CHECK(has_code(missing.diagnostics, pm::DiagnosticCode::InvalidTarget));
    const pm::TargetResolutionResult unknown =
        pm::resolve_target_project(promoted, "kr64");
    CHECK(!unknown.ok);
    CHECK(has_code(unknown.diagnostics, pm::DiagnosticCode::InvalidTarget));
    const pm::TargetResolutionResult empty_target =
        pm::resolve_target_project(promoted, "");
    CHECK(!empty_target.ok);
    CHECK(has_code(empty_target.diagnostics,
                   pm::DiagnosticCode::InvalidTarget));

    // An untargeted single-target model promotes to a document with no
    // profiles (which validation rejects as NoTargets).
    pm::Project untargeted = base_project();
    untargeted.target.clear();
    CHECK(pm::multi_target_from_project(untargeted).targets.empty());
    CHECK(has_code(
        pm::validate_multi_target_project(
            pm::multi_target_from_project(untargeted)),
        pm::DiagnosticCode::NoTargets));
}

KRDBG_TEST(project_v3_parses_the_minimal_document_and_applies_catalog_defaults) {
    pm::Diagnostics diagnostics;
    pm::MultiTargetProject project;
    CHECK(pm::multi_target_project_from_json(kMinimalV3, project, diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK_EQ(project.version, 3u);
    CHECK_EQ(project.name, std::string(""));
    CHECK_EQ(project.build_root, std::string(".krdbg/build"));
    CHECK(project.sources == std::vector<std::string>({"main.cpp"}));
    CHECK_EQ(project.targets.size(), static_cast<std::size_t>(1));
    const pm::TargetProfile& profile = project.targets.at("kr232");
    CHECK_EQ(profile.optimization, std::string("-O2"));
    CHECK(!profile.listings);
    CHECK(profile.selections.groups.empty());
    CHECK(profile.output.empty());
    CHECK(profile.entry.empty());
    CHECK(profile.base.empty());
    CHECK(!profile.far_calls);
    CHECK(profile.include_paths.empty());
    CHECK(profile.defines.empty());
    CHECK(profile.custom_objects.empty());
    CHECK(!project.build.has_value());
    CHECK(!pm::validate_multi_target_project(project).has_errors());

    // With a catalog for the profiled target, its defaults are applied.
    diagnostics = {};
    pm::MultiTargetProject with_catalog;
    const pm::TargetCatalogMap catalogs = catalogs_for({"kr232", "kr32"});
    CHECK(pm::multi_target_project_from_json(kMinimalV3, catalogs,
                                             with_catalog, diagnostics));
    CHECK_EQ(diagnostics.error_count(), static_cast<std::size_t>(0));
    const pm::TargetProfile& defaults = with_catalog.targets.at("kr232");
    CHECK_EQ(defaults.selections.single("runtime"), std::string("standard"));
    CHECK_EQ(defaults.selections.for_group("libraries").size(),
             static_cast<std::size_t>(6));
    CHECK(!defaults.selections.has_group("kernel"));
    CHECK_EQ(defaults.selections.many_groups.count("libraries"),
             static_cast<std::size_t>(1));
    CHECK_EQ(with_catalog.targets.size(), static_cast<std::size_t>(1));

    // A catalog whose target is not profiled leaves the document untouched.
    diagnostics = {};
    pm::MultiTargetProject kr32_only;
    CHECK(pm::multi_target_project_from_json(
        kMinimalV3, catalogs_for({"kr32"}), kr32_only, diagnostics));
    CHECK(kr32_only.targets.at("kr232").selections.groups.empty());
}

KRDBG_TEST(project_v3_parses_the_contract_schema_example) {
    const pm::TargetCatalogMap catalogs =
        catalogs_for({"kr32", "kr216", "kr232"});
    pm::Diagnostics diagnostics;
    pm::MultiTargetProject project;
    CHECK(pm::multi_target_project_from_json(kMultiTargetV3, catalogs,
                                             project, diagnostics));
    CHECK(!diagnostics.has_errors());
    CHECK_EQ(project.version, 3u);
    CHECK_EQ(project.name, std::string("formtest"));
    CHECK_EQ(project.description, std::string("multi-target form test"));
    CHECK_EQ(project.build_root, std::string("out/build"));
    CHECK(project.sources ==
          std::vector<std::string>({"sources/main.cpp", "sources/shared.cpp"}));
    CHECK(pm::target_profile_ids(project) ==
          std::vector<std::string>({"kr32", "kr216", "kr232"}));

    const pm::TargetProfile& kr32 = project.targets.at("kr32");
    CHECK_EQ(kr32.optimization, std::string("-O1"));
    CHECK(kr32.listings);
    CHECK_EQ(kr32.selections.single("runtime"), std::string("standard"));
    CHECK(!kr32.selections.has_group("libraries"));
    CHECK_EQ(kr32.output, std::string("artifacts/formtest.kr32"));
    CHECK_EQ(kr32.entry, std::string("_start"));
    CHECK_EQ(kr32.base, std::string("0x10000"));
    CHECK(kr32.far_calls);
    CHECK(kr32.include_paths ==
          std::vector<std::string>({"include/kr32"}));
    CHECK(kr32.defines ==
          std::vector<std::string>({"KR32=1", "DEBUG"}));
    CHECK(kr32.custom_objects.empty());

    const pm::TargetProfile& kr216 = project.targets.at("kr216");
    CHECK_EQ(kr216.optimization, std::string("-O0"));
    CHECK_EQ(kr216.selections.single("runtime"), std::string("standard"));
    CHECK(!kr216.far_calls);

    const pm::TargetProfile& kr232 = project.targets.at("kr232");
    CHECK_EQ(kr232.optimization, std::string("-Os"));
    CHECK(!kr232.listings);
    CHECK(kr232.selections.for_group("libraries") ==
          std::vector<std::string>({"display", "input"}));
    CHECK_EQ(kr232.selections.single("kernel"), std::string("minimal"));
    CHECK(kr232.include_paths ==
          std::vector<std::string>({"include/kr232", "../shared/inc"}));
    CHECK(kr232.defines == std::vector<std::string>({"KR232=1"}));
    CHECK(kr232.custom_objects ==
          std::vector<std::string>({"custom/extra.kro"}));

    CHECK_EQ(project.external.size(), static_cast<std::size_t>(1));
    CHECK_EQ(project.external.front().path, std::string("../shared"));
    CHECK(project.build.has_value());
    CHECK(project.build->command ==
          std::vector<std::string>(
              {"cmake", "-DKRC=<krc>", "-P", "build.cmake"}));
    CHECK_EQ(project.build->image, std::string("out/build/formtest.kr232"));
    // The external include is covered by the shared external entry.
    CHECK(has_diag(diagnostics, pm::DiagnosticCode::ExternalPathUsed,
                   "targets.kr232.include_paths[1]"));

    // Structural parse (no catalogs) keeps written selections and skips
    // catalog-dependent validation/defaults.
    pm::Diagnostics structural_diag;
    pm::MultiTargetProject structural;
    CHECK(pm::multi_target_project_from_json(kMultiTargetV3, structural,
                                             structural_diag));
    CHECK(!structural_diag.has_errors());
    CHECK(!structural.targets.at("kr216").selections.has_group("runtime"));
    CHECK_EQ(structural.targets.at("kr232").selections.for_group("libraries").size(),
             static_cast<std::size_t>(2));
    CHECK_EQ(structural.targets.at("kr232").selections.many_groups.count("libraries"),
             static_cast<std::size_t>(0));
}

KRDBG_TEST(project_v3_round_trips_through_canonical_json) {
    const pm::TargetCatalogMap catalogs =
        catalogs_for({"kr32", "kr216", "kr232"});
    pm::Diagnostics diagnostics;
    pm::MultiTargetProject project;
    CHECK(pm::multi_target_project_from_json(kMultiTargetV3, catalogs,
                                             project, diagnostics));
    CHECK(!diagnostics.has_errors());

    const std::string json = pm::multi_target_project_to_json(project);
    CHECK(json.find("\"format\": \"krproj\"") != std::string::npos);
    CHECK(json.find("\"version\": 3") != std::string::npos);
    CHECK(json.find("\"targets\": {") != std::string::npos);
    CHECK(json.find("\"target\":") == std::string::npos);
    CHECK(json.find("\"runtime\": \"standard\"") != std::string::npos);
    CHECK(json.find("\"libraries\": [") != std::string::npos);
    CHECK(json.find("\"kernel\": \"minimal\"") != std::string::npos);
    CHECK(json.find("\"build\": {") != std::string::npos);

    // Root field order.
    const std::vector<std::string> order = {
        "\"format\"",    "\"version\"",  "\"name\"", "\"description\"",
        "\"build_root\"", "\"sources\"", "\"targets\"", "\"external\"",
        "\"build\""};
    std::size_t previous = 0;
    for (const std::string& key : order) {
        const std::size_t at = json.find(key);
        CHECK(at != std::string::npos);
        CHECK(at >= previous);
        previous = at;
    }

    // Profiles are written in canonical target order regardless of map order.
    const std::size_t kr32_at = json.find("\"kr32\": {");
    const std::size_t kr216_at = json.find("\"kr216\": {");
    const std::size_t kr232_at = json.find("\"kr232\": {");
    CHECK(kr32_at != std::string::npos);
    CHECK(kr216_at != std::string::npos);
    CHECK(kr232_at != std::string::npos);
    CHECK(kr32_at < kr216_at);
    CHECK(kr216_at < kr232_at);

    pm::MultiTargetProject parsed;
    pm::Diagnostics reparse;
    CHECK(pm::multi_target_project_from_json(json, catalogs, parsed, reparse));
    CHECK_EQ(reparse.error_count(), static_cast<std::size_t>(0));
    CHECK(parsed == project);
    CHECK_EQ(pm::multi_target_project_to_json(parsed), json);

    // Explicit none: null for a one-of group, arrays for many groups.
    pm::MultiTargetProject with_none = project;
    with_none.targets.at("kr232").selections.groups["kernel"] = {};
    CHECK(!pm::validate_multi_target_project(with_none, catalogs).has_errors());
    const std::string none_json = pm::multi_target_project_to_json(with_none);
    CHECK(none_json.find("\"kernel\": null") != std::string::npos);
    pm::MultiTargetProject none_parsed;
    pm::Diagnostics none_diag;
    CHECK(pm::multi_target_project_from_json(none_json, catalogs, none_parsed,
                                             none_diag));
    CHECK(none_parsed.targets.at("kr232").selections.has_group("kernel"));
    CHECK(none_parsed.targets.at("kr232").selections.for_group("kernel").empty());
    CHECK(none_parsed.targets.at("kr232").selections.for_group("libraries") ==
          with_none.targets.at("kr232").selections.for_group("libraries"));

    // The exact canonical shape of the minimal document.
    pm::MultiTargetProject minimal;
    pm::Diagnostics minimal_diag;
    CHECK(pm::multi_target_project_from_json(kMinimalV3, minimal, minimal_diag));
    const std::string expected =
        "{\n"
        "  \"format\": \"krproj\",\n"
        "  \"version\": 3,\n"
        "  \"name\": \"\",\n"
        "  \"description\": \"\",\n"
        "  \"build_root\": \".krdbg/build\",\n"
        "  \"sources\": [\n"
        "    \"main.cpp\"\n"
        "  ],\n"
        "  \"targets\": {\n"
        "    \"kr232\": {\n"
        "      \"optimization\": \"-O2\",\n"
        "      \"listings\": false,\n"
        "      \"selections\": {},\n"
        "      \"output\": \"\",\n"
        "      \"entry\": \"\",\n"
        "      \"base\": \"\",\n"
        "      \"far_calls\": false,\n"
        "      \"include_paths\": [],\n"
        "      \"defines\": [],\n"
        "      \"custom_objects\": []\n"
        "    }\n"
        "  },\n"
        "  \"external\": [],\n"
        "  \"build\": null\n"
        "}";
    CHECK_EQ(pm::multi_target_project_to_json(minimal), expected);
    CHECK(pm::validate_multi_target_project(minimal).items.empty());
}

KRDBG_TEST(project_v3_rejects_unknown_fields_and_bad_shape) {
    const auto fails_with = [](std::string_view json,
                               pm::DiagnosticCode code) {
        pm::Diagnostics diagnostics;
        pm::MultiTargetProject project;
        CHECK(!pm::multi_target_project_from_json(json, project, diagnostics));
        CHECK(has_code(diagnostics, code));
    };

    // Root and profile shape is strict; v2-only fields are not v3 fields.
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{}},"target":"kr232"})json",
        pm::DiagnosticCode::UnknownField);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{}},"optimization":"-O2"})json",
        pm::DiagnosticCode::UnknownField);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{"runtime":"standard"}}})json",
        pm::DiagnosticCode::UnknownField);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{"sources":["a.cpp"]}}})json",
        pm::DiagnosticCode::UnknownField);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{"libraries":[]}}})json",
        pm::DiagnosticCode::UnknownField);

    // Wrong types and missing required fields.
    fails_with(R"json({"version":3,"sources":[],"targets":{"kr232":{}}})json",
               pm::DiagnosticCode::MissingField);
    fails_with(
        R"json({"format":"krcatalog","version":3,"sources":[],"targets":{"kr232":{}}})json",
        pm::DiagnosticCode::UnsupportedFormat);
    fails_with(
        R"json({"format":"krproj","version":"3","sources":[],"targets":{"kr232":{}}})json",
        pm::DiagnosticCode::WrongType);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":[]})json",
        pm::DiagnosticCode::WrongType);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":[]}})json",
        pm::DiagnosticCode::WrongType);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{"listings":"yes"}}})json",
        pm::DiagnosticCode::WrongType);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{"selections":[]}}})json",
        pm::DiagnosticCode::WrongType);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr232":{"include_paths":"inc"}}})json",
        pm::DiagnosticCode::WrongType);

    // Missing/empty targets and unknown/duplicate target ids.
    fails_with(R"json({"format":"krproj","version":3,"sources":[]})json",
               pm::DiagnosticCode::MissingField);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{}})json",
        pm::DiagnosticCode::NoTargets);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr64":{}}})json",
        pm::DiagnosticCode::InvalidTarget);
    fails_with(
        R"json({"format":"krproj","version":3,"sources":[],"targets":{"kr32":{},"KR32":{}}})json",
        pm::DiagnosticCode::DuplicateTarget);

    // Version 1 (legacy), 2 (single-target) and unknown versions are refused.
    fails_with(kLegacyMultiTarget, pm::DiagnosticCode::UnsupportedVersion);
    fails_with(kMinimalV2, pm::DiagnosticCode::UnsupportedVersion);
    fails_with(
        R"json({"format":"krproj","version":4,"sources":[],"targets":{"kr232":{}}})json",
        pm::DiagnosticCode::UnsupportedVersion);

    // The version messages name the format the document actually is.
    {
        pm::Diagnostics diagnostics;
        pm::MultiTargetProject project;
        CHECK(!pm::multi_target_project_from_json(kLegacyMultiTarget, project,
                                                  diagnostics));
        const pm::Diagnostic* version =
            find_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion);
        CHECK(version != nullptr);
        if (version != nullptr) {
            CHECK(version->message.find("legacy") != std::string::npos);
        }
    }
    {
        pm::Diagnostics diagnostics;
        pm::MultiTargetProject project;
        CHECK(!pm::multi_target_project_from_json(kMinimalV2, project,
                                                  diagnostics));
        const pm::Diagnostic* version =
            find_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion);
        CHECK(version != nullptr);
        if (version != nullptr) {
            CHECK(version->message.find("single-target") != std::string::npos);
        }
    }
}

KRDBG_TEST(project_v3_validates_structural_paths_values_and_external) {
    const pm::TargetCatalogMap catalogs = catalogs_for({"kr32", "kr232"});
    pm::MultiTargetProject clean;
    clean.name = "clean";
    clean.sources = {"main.cpp"};
    clean.targets["kr32"].selections.set_single("runtime", "standard");
    clean.targets["kr232"].selections.set_single("runtime", "standard");
    CHECK(!pm::validate_multi_target_project(clean).has_errors());
    CHECK(!pm::validate_multi_target_project(clean, catalogs).has_errors());

    // Profile values and paths use `targets.<id>.` field roots.
    pm::MultiTargetProject bad = clean;
    pm::TargetProfile& kr32 = bad.targets["kr32"];
    kr32.optimization = "-O3";
    kr32.entry = "bad entry";
    kr32.base = "not-an-address";
    kr32.output = "../outside.kr32";
    kr32.include_paths = {"inc", "inc/"};
    kr32.defines = {"1BAD", "OK=1"};
    kr32.custom_objects = {"obj/a.kro", "obj/a.kro"};
    const pm::Diagnostics bad_diag = pm::validate_multi_target_project(bad);
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::InvalidOptimization,
                   "targets.kr32.optimization"));
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::InvalidValue,
                   "targets.kr32.entry"));
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::InvalidValue,
                   "targets.kr32.base"));
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::PathEscapesRoot,
                   "targets.kr32.output"));
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::DuplicatePath,
                   "targets.kr32.include_paths[1]"));
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::InvalidDefine,
                   "targets.kr32.defines[0]"));
    CHECK(has_diag(bad_diag, pm::DiagnosticCode::DuplicatePath,
                   "targets.kr32.custom_objects[1]"));
    CHECK(!has_code(bad_diag, pm::DiagnosticCode::UnknownField));

    // Shared sources, duplicates and the build root.
    pm::MultiTargetProject shared = clean;
    shared.sources = {"../shared/outside.cpp"};
    CHECK(has_diag(pm::validate_multi_target_project(shared),
                   pm::DiagnosticCode::PathEscapesRoot, "sources[0]"));
    shared.external.push_back({"../shared", "shared sources"});
    const pm::Diagnostics covered = pm::validate_multi_target_project(shared);
    CHECK(!covered.has_errors());
    CHECK(has_diag(covered, pm::DiagnosticCode::ExternalPathUsed,
                   "sources[0]"));

    pm::MultiTargetProject dup_sources = clean;
    dup_sources.sources = {"src/a.cpp", "src\\a.cpp"};
    CHECK(has_diag(pm::validate_multi_target_project(dup_sources),
                   pm::DiagnosticCode::DuplicatePath, "sources[1]"));

    pm::MultiTargetProject root = clean;
    root.build_root = "../build";
    CHECK(has_diag(pm::validate_multi_target_project(root),
                   pm::DiagnosticCode::PathEscapesRoot, "build_root"));
    root.build_root = "C:/abs/build";
    CHECK(has_diag(pm::validate_multi_target_project(root),
                   pm::DiagnosticCode::AbsolutePath, "build_root"));
    root.build_root = "";
    CHECK(has_diag(pm::validate_multi_target_project(root),
                   pm::DiagnosticCode::InvalidPath, "build_root"));

    // Per-profile escapes are covered by the shared external entry too.
    pm::MultiTargetProject profile_escape = clean;
    profile_escape.targets["kr232"].include_paths = {"../shared/include"};
    profile_escape.targets["kr232"].custom_objects = {"../shared/obj/a.kro"};
    pm::Diagnostics pe = pm::validate_multi_target_project(profile_escape);
    CHECK(has_diag(pe, pm::DiagnosticCode::PathEscapesRoot,
                   "targets.kr232.include_paths[0]"));
    CHECK(has_diag(pe, pm::DiagnosticCode::PathEscapesRoot,
                   "targets.kr232.custom_objects[0]"));
    profile_escape.external.push_back({"../shared", "shared includes"});
    pe = pm::validate_multi_target_project(profile_escape);
    CHECK(!pe.has_errors());
    CHECK(has_diag(pe, pm::DiagnosticCode::ExternalPathUsed,
                   "targets.kr232.include_paths[0]"));
    CHECK(has_diag(pe, pm::DiagnosticCode::ExternalPathUsed,
                   "targets.kr232.custom_objects[0]"));

    // External entries and the external build keep their v2 rules.
    pm::MultiTargetProject ext = clean;
    ext.external.push_back({"../shared", ""});
    CHECK(has_diag(pm::validate_multi_target_project(ext),
                   pm::DiagnosticCode::ExternalReasonMissing,
                   "external[0].reason"));

    pm::MultiTargetProject build_bad = clean;
    pm::ExternalBuild external_build;
    external_build.kind = "cmake";
    external_build.command = {"cmake", "<bogus>"};
    external_build.image = "../image.kr32";
    build_bad.build = external_build;
    pm::Diagnostics bd = pm::validate_multi_target_project(build_bad);
    CHECK(has_diag(bd, pm::DiagnosticCode::InvalidBuildKind, "build.kind"));
    CHECK(has_diag(bd, pm::DiagnosticCode::UnknownPlaceholder,
                   "build.command[1]"));
    CHECK(has_diag(bd, pm::DiagnosticCode::PathEscapesRoot, "build.image"));
    external_build.kind = "external";
    external_build.command.clear();
    build_bad.build = external_build;
    CHECK(has_diag(pm::validate_multi_target_project(build_bad),
                   pm::DiagnosticCode::InvalidBuildCommand,
                   "build.command"));

    // The structural overload leaves catalog selection rules to the catalog
    // overload (which roots them at targets.<id>.).
    pm::MultiTargetProject ghost = clean;
    ghost.targets["kr232"].selections.set_single("ghost", "x");
    CHECK(!pm::validate_multi_target_project(ghost).has_errors());
    CHECK(has_diag(
        pm::validate_multi_target_project(ghost, catalogs_for({"kr232"})),
        pm::DiagnosticCode::UnknownSelection,
        "targets.kr232.selections.ghost"));
}

KRDBG_TEST(project_v3_validates_profiles_against_catalogs) {
    const tc::TargetCatalog& kr232 = shipped_catalog("kr232");
    const tc::TargetCatalog& kr32 = shipped_catalog("kr32");

    pm::MultiTargetProject project;
    project.sources = {"main.cpp"};
    project.targets["kr32"].selections.set_single("runtime", "standard");
    project.targets["kr232"].selections.set_single("runtime", "standard");
    project.targets["kr232"].selections.set("libraries", {"display"});
    CHECK(!pm::validate_multi_target_project(
               project, catalogs_for({"kr32", "kr232"}))
               .has_errors());

    // Per-target optimization offer and listings support.
    tc::TargetCatalog limited = kr32;
    limited.optimization_levels = {"-O0", "-O2"};
    limited.default_optimization = "-O2";
    limited.supports_listings = false;
    pm::MultiTargetProject profile_bad = project;
    profile_bad.targets["kr32"].optimization = "-Os";
    profile_bad.targets["kr32"].listings = true;
    const pm::TargetCatalogMap limited_map = {{"kr32", &limited},
                                              {"kr232", &kr232}};
    pm::Diagnostics diag =
        pm::validate_multi_target_project(profile_bad, limited_map);
    CHECK(has_diag(diag, pm::DiagnosticCode::InvalidOptimization,
                   "targets.kr32.optimization"));
    CHECK(has_diag(diag, pm::DiagnosticCode::ListingsUnsupported,
                   "targets.kr32.listings"));

    // Unknown group, unknown item, duplicate item and one-of cardinality.
    {
        pm::MultiTargetProject selections = project;
        selections.targets["kr232"].selections.set_single("runtime", "ghost");
        selections.targets["kr232"].selections.set_single("mystery", "x");
        selections.targets["kr232"].selections.set("libraries",
                                                   {"display", "display"});
        diag = pm::validate_multi_target_project(selections,
                                                 catalogs_for({"kr232"}));
        CHECK(has_diag(diag, pm::DiagnosticCode::UnknownSelection,
                       "targets.kr232.selections.runtime[0]"));
        CHECK(has_diag(diag, pm::DiagnosticCode::UnknownSelection,
                       "targets.kr232.selections.mystery"));
        CHECK(has_diag(diag, pm::DiagnosticCode::DuplicateSelection,
                       "targets.kr232.selections.libraries[1]"));
    }
    {
        pm::MultiTargetProject selections = project;
        selections.targets["kr232"].selections.set("runtime",
                                                   {"standard", "full"});
        diag = pm::validate_multi_target_project(selections,
                                                 catalogs_for({"kr232"}));
        CHECK(has_diag(diag, pm::DiagnosticCode::InvalidSelection,
                       "targets.kr232.selections.runtime"));
    }
    {
        pm::MultiTargetProject selections = project;
        selections.targets["kr232"].selections.groups["runtime"] = {};
        diag = pm::validate_multi_target_project(selections,
                                                 catalogs_for({"kr232"}));
        CHECK(has_diag(diag, pm::DiagnosticCode::SelectionNotAllowed,
                       "targets.kr232.selections.runtime"));
    }
    {
        pm::MultiTargetProject selections = project;
        selections.targets["kr232"].selections.clear_group("runtime");
        diag = pm::validate_multi_target_project(selections,
                                                 catalogs_for({"kr232"}));
        CHECK(has_diag(diag, pm::DiagnosticCode::MissingSelection,
                       "targets.kr232.selections.runtime"));
    }

    // Requires/conflicts for the profiled target.
    ConstraintCatalog fixture;
    pm::MultiTargetProject constrained;
    constrained.sources = {"main.cpp"};
    constrained.targets["kr232"].selections.set(
        "runtime", {"a"});
    constrained.targets["kr232"].selections.set("extras", {"x", "y"});
    const pm::TargetCatalogMap constraint_map = {{"kr232", &fixture.catalog}};
    diag = pm::validate_multi_target_project(constrained, constraint_map);
    CHECK(has_diag(diag, pm::DiagnosticCode::Conflict,
                   "targets.kr232.selections.extras[0]"));
    CHECK(has_diag(diag, pm::DiagnosticCode::Conflict,
                   "targets.kr232.selections.extras[1]"));

    // A catalog for the wrong target is reported at the profile.
    const pm::TargetCatalogMap mismatch_map = {{"kr32", &kr232}};
    diag = pm::validate_multi_target_project(project, mismatch_map);
    CHECK(has_diag(diag, pm::DiagnosticCode::TargetMismatch, "targets.kr32"));
    pm::MultiTargetProject defaults_bad = project;
    CHECK(has_diag(pm::apply_catalog_defaults(defaults_bad, mismatch_map),
                   pm::DiagnosticCode::TargetMismatch, "targets.kr32"));

    // Defaults are applied independently per profiled target.
    pm::MultiTargetProject defaults;
    defaults.sources = {"main.cpp"};
    defaults.targets["kr232"] = {};
    defaults.targets["kr32"] = {};
    CHECK(!pm::apply_catalog_defaults(
               defaults, catalogs_for({"kr32", "kr232"}))
               .has_errors());
    CHECK_EQ(defaults.targets.at("kr32").selections.single("runtime"),
             std::string("standard"));
    CHECK_EQ(defaults.targets.at("kr232").selections.single("runtime"),
             std::string("standard"));
    CHECK_EQ(defaults.targets.at("kr232").selections.for_group("libraries").size(),
             static_cast<std::size_t>(6));
    CHECK(defaults.targets.at("kr32").selections.for_group("libraries").empty());
    CHECK(!pm::validate_multi_target_project(
               defaults, catalogs_for({"kr32", "kr232"}))
               .has_errors());
}

KRDBG_TEST(project_v3_discovers_one_active_project_per_root) {
    TempDir dir;

    // A version-3 `.krproj` is an active project, not legacy migration input.
    dir.write("formtest.krproj", kMultiTargetV3);
    pm::DiscoveryResult discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(!discovered.legacy);
    CHECK(discovered.multi_target);
    CHECK_EQ(discovered.location.root,
             dir.path.lexically_normal().generic_string());
    CHECK_EQ(discovered.location.file,
             (dir.path / "formtest.krproj").generic_string());
    const pm::DiscoveryResult by_file =
        pm::discover_project(dir.child("formtest.krproj"));
    CHECK(by_file.ok);
    CHECK(!by_file.legacy);
    CHECK(by_file.multi_target);
    CHECK_EQ(by_file.location.file, discovered.location.file);

    // A v2 target-extension file beside the v3 document is a second active
    // project: ambiguous.
    dir.write("other.kr32proj",
              R"json({"format":"krproj","version":2,"target":"kr32","sources":[]})json");
    discovered = pm::discover_project(dir.text());
    CHECK(!discovered.ok);
    CHECK(has_code(discovered.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));
    CHECK(!pm::discover_project(dir.child("formtest.krproj")).ok);
    CHECK(!pm::discover_project(dir.child("other.kr32proj")).ok);
    dir.remove("other.kr32proj");

    // A legacy v1 `.krproj` beside the v3 document is left in place: the active
    // project wins, exactly as a v2 file wins over legacy.
    dir.write("legacy.krproj", kLegacyMultiTarget);
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(!discovered.legacy);
    CHECK(discovered.multi_target);
    CHECK_EQ(discovered.location.file,
             (dir.path / "formtest.krproj").generic_string());
    const pm::DiscoveryResult explicit_legacy =
        pm::discover_project(dir.child("legacy.krproj"));
    CHECK(!explicit_legacy.ok);
    CHECK(has_code(explicit_legacy.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));
    dir.remove("legacy.krproj");

    // Two v3 documents are ambiguous.
    dir.write("second.krproj", kMinimalV3);
    discovered = pm::discover_project(dir.text());
    CHECK(!discovered.ok);
    CHECK(has_code(discovered.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));
    dir.remove("second.krproj");

    // A v2 document in a .krproj file is neither legacy nor multi-target: it is
    // discovered in the legacy slot and the loader explains the extension rule.
    dir.remove("formtest.krproj");
    dir.write("misnamed.krproj", kMinimalV2);
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(discovered.legacy);
    CHECK(!discovered.multi_target);
    const pm::LoadResult misnamed = pm::load_project(dir.text(), nullptr);
    CHECK(!misnamed.ok);
    CHECK(!misnamed.legacy);
    CHECK(!misnamed.multi_target);
    CHECK(has_code(misnamed.diagnostics,
                   pm::DiagnosticCode::UnsupportedVersion));
    dir.remove("misnamed.krproj");

    // A v1 legacy document alone still discovers and loads read-only.
    dir.write("project.krproj", kLegacyMultiTarget);
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(discovered.legacy);
    CHECK(!discovered.multi_target);
    const pm::LoadResult legacy = pm::load_project(dir.text(), nullptr);
    CHECK(legacy.ok);
    CHECK(legacy.legacy);
    CHECK(!legacy.multi_target);
    CHECK(legacy.legacy_project.targets.size() == static_cast<std::size_t>(3));
    dir.remove("project.krproj");

    // A v3 document hidden behind a target extension is refused.
    dir.write("wrong.kr232proj", kMinimalV3);
    discovered = pm::discover_project(dir.text());
    CHECK(discovered.ok);
    CHECK(!discovered.multi_target);
    const pm::LoadResult wrong = pm::load_project(dir.text(), nullptr, "kr232");
    CHECK(!wrong.ok);
    CHECK(has_code(wrong.diagnostics, pm::DiagnosticCode::UnsupportedVersion));
    CHECK(!pm::load_multi_target_project(dir.text()).ok);
    dir.remove("wrong.kr232proj");
}

KRDBG_TEST(project_v3_loads_target_profiles_and_save_round_trip) {
    TempDir dir;
    const tc::TargetCatalog& kr232 = shipped_catalog("kr232");
    const pm::TargetCatalogMap all =
        catalogs_for({"kr32", "kr216", "kr232"});

    pm::Diagnostics diagnostics;
    pm::MultiTargetProject project;
    CHECK(pm::multi_target_project_from_json(kMultiTargetV3, all, project,
                                             diagnostics));
    CHECK(!diagnostics.has_errors());

    const std::string file = dir.child("formtest.krproj");
    CHECK(pm::save_multi_target_project_file(file, project, all, diagnostics));
    CHECK(!diagnostics.has_errors());
    CHECK(dir.exists("formtest.krproj"));

    // Resolving kr232 gives the single-target view plus the whole document.
    pm::LoadResult loaded = pm::load_project(file, &kr232, "kr232");
    CHECK(loaded.ok);
    CHECK(loaded.multi_target);
    CHECK(!loaded.legacy);
    CHECK_EQ(loaded.project.version, 2u);
    CHECK_EQ(loaded.project.target, std::string("kr232"));
    CHECK_EQ(loaded.project.name, std::string("formtest"));
    CHECK_EQ(loaded.project.description, std::string("multi-target form test"));
    CHECK_EQ(loaded.project.build_root, std::string("out/build"));
    CHECK(loaded.project.sources ==
          std::vector<std::string>({"sources/main.cpp", "sources/shared.cpp"}));
    CHECK_EQ(loaded.project.optimization, std::string("-Os"));
    CHECK(!loaded.project.listings);
    CHECK_EQ(loaded.project.selections.single("runtime"),
             std::string("standard"));
    CHECK(loaded.project.selections.for_group("libraries") ==
          std::vector<std::string>({"display", "input"}));
    CHECK_EQ(loaded.project.selections.single("kernel"),
             std::string("minimal"));
    CHECK(loaded.project.include_paths ==
          std::vector<std::string>({"include/kr232", "../shared/inc"}));
    CHECK(loaded.project.defines == std::vector<std::string>({"KR232=1"}));
    CHECK(loaded.project.custom_objects ==
          std::vector<std::string>({"custom/extra.kro"}));
    CHECK(loaded.project.external == project.external);
    CHECK(loaded.project.build.has_value());
    CHECK_EQ(loaded.multi_project.targets.size(), static_cast<std::size_t>(3));
    CHECK(loaded.project ==
          pm::resolve_target_project(loaded.multi_project, "kr232").project);
    CHECK_EQ(pm::resolve_output(loaded.project),
             std::string("out/build/kr232/debug/formtest.kr232"));

    // A different target resolves its own profile from the same document.
    const pm::LoadResult kr32_loaded =
        pm::load_project(file, &shipped_catalog("kr32"), "kr32");
    CHECK(kr32_loaded.ok);
    CHECK(kr32_loaded.multi_target);
    CHECK_EQ(kr32_loaded.project.target, std::string("kr32"));
    CHECK_EQ(kr32_loaded.project.optimization, std::string("-O1"));
    CHECK(kr32_loaded.project.listings);
    CHECK_EQ(kr32_loaded.project.output, std::string("artifacts/formtest.kr32"));
    CHECK_EQ(kr32_loaded.project.entry, std::string("_start"));
    CHECK_EQ(kr32_loaded.project.base, std::string("0x10000"));
    CHECK(kr32_loaded.project.far_calls);
    CHECK_EQ(kr32_loaded.project.selections.single("runtime"),
             std::string("standard"));
    CHECK(!kr32_loaded.project.selections.has_group("libraries"));

    // Structural load (no catalog) resolves the same profile without applying
    // further defaults; the saved document already carries them.
    const pm::LoadResult structural =
        pm::load_project(file, nullptr, "kr216");
    CHECK(structural.ok);
    CHECK(structural.multi_target);
    CHECK_EQ(structural.project.target, std::string("kr216"));
    CHECK_EQ(structural.project.optimization, std::string("-O0"));
    CHECK_EQ(structural.project.selections.single("runtime"),
             std::string("standard"));

    // Without a target a v3 load fails safely but still returns the document.
    pm::LoadResult no_target = pm::load_project(file);
    CHECK(!no_target.ok);
    CHECK(no_target.multi_target);
    CHECK(has_code(no_target.diagnostics, pm::DiagnosticCode::InvalidTarget));
    CHECK(no_target.multi_project.targets.size() == static_cast<std::size_t>(3));
    CHECK(no_target.project.target.empty());

    // Wrong catalog for the selected target.
    const pm::LoadResult wrong_catalog =
        pm::load_project(file, &shipped_catalog("kr32"), "kr232");
    CHECK(!wrong_catalog.ok);
    CHECK(has_code(wrong_catalog.diagnostics,
                   pm::DiagnosticCode::TargetMismatch));

    // A target with no profile is rejected; the message names the profiles.
    pm::MultiTargetProject two_targets = project;
    two_targets.targets.erase("kr216");
    diagnostics = {};
    CHECK(pm::save_multi_target_project_file(file, two_targets, all,
                                             diagnostics));
    CHECK(!diagnostics.has_errors());
    const pm::LoadResult missing_profile =
        pm::load_project(file, nullptr, "kr216");
    CHECK(!missing_profile.ok);
    const pm::Diagnostic* missing_diag =
        find_code(missing_profile.diagnostics,
                  pm::DiagnosticCode::InvalidTarget);
    CHECK(missing_diag != nullptr);
    if (missing_diag != nullptr) {
        CHECK(missing_diag->message.find("kr232") != std::string::npos);
    }
    const pm::LoadResult unknown_target =
        pm::load_project(file, nullptr, "kr64");
    CHECK(!unknown_target.ok);
    CHECK(has_code(unknown_target.diagnostics,
                   pm::DiagnosticCode::InvalidTarget));
    CHECK(!pm::load_project(file, &kr232, "kr64").ok);

    // The dedicated multi-target loader validates defaults for every profiled
    // target whose catalog was supplied, and round-trips.
    dir.remove("formtest.krproj");
    CHECK(pm::save_multi_target_project_file(file, project, all, diagnostics));
    const pm::MultiTargetLoadResult multi_loaded =
        pm::load_multi_target_project(file, all);
    CHECK(multi_loaded.ok);
    CHECK(!multi_loaded.diagnostics.has_errors());
    CHECK_EQ(multi_loaded.location.root,
             dir.path.lexically_normal().generic_string());
    CHECK_EQ(multi_loaded.location.file,
             (dir.path / "formtest.krproj").generic_string());
    CHECK(multi_loaded.project == project);
    CHECK_EQ(pm::multi_target_project_to_json(multi_loaded.project),
             pm::multi_target_project_to_json(project));

    // Without any catalogs the structural loader still reads the document.
    const pm::MultiTargetLoadResult structural_multi =
        pm::load_multi_target_project(file);
    CHECK(structural_multi.ok);
    CHECK(structural_multi.project == project);

    // The dedicated loader refuses legacy v1 and single-target v2 documents.
    TempDir other;
    other.write("legacy.krproj", kLegacyMultiTarget);
    CHECK(!pm::load_multi_target_project(other.text()).ok);
    other.remove("legacy.krproj");
    other.write("single.kr232proj", kMinimalV2);
    CHECK(!pm::load_multi_target_project(other.text()).ok);
}

KRDBG_TEST(project_v3_save_refuses_bad_models_and_collisions) {
    TempDir dir;
    const pm::TargetCatalogMap all = catalogs_for({"kr32", "kr232"});
    pm::MultiTargetProject project;
    project.name = "formtest";
    project.sources = {"main.cpp"};
    project.targets["kr232"] = {};
    CHECK(!pm::apply_catalog_defaults(project, all).has_errors());

    pm::Diagnostics diagnostics;
    CHECK(pm::save_multi_target_project_file(dir.child("formtest.krproj"),
                                             project, all, diagnostics));
    CHECK(!diagnostics.has_errors());

    // A target-extension path is not a multi-target document.
    diagnostics = {};
    CHECK(!pm::save_multi_target_project_file(
        dir.child("formtest.kr232proj"), project, all, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::NotAProjectFile));
    CHECK(!dir.exists("formtest.kr232proj"));

    // Another project file in the folder blocks a v3 save.
    dir.write("other.kr32proj",
              R"json({"format":"krproj","version":2,"target":"kr32","sources":[]})json");
    diagnostics = {};
    CHECK(!pm::save_multi_target_project_file(dir.child("new.krproj"),
                                              project, all, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::MultipleProjectFiles));
    CHECK(!dir.exists("new.krproj"));
    dir.remove("other.kr32proj");

    // Leave no saved project behind so a differently named destination reaches
    // model validation instead of the one-active-project rule.
    dir.remove("formtest.krproj");

    // Invalid models are not written: profile values and catalog selections.
    pm::MultiTargetProject invalid = project;
    invalid.targets["kr232"].optimization = "-O3";
    diagnostics = {};
    CHECK(!pm::save_multi_target_project_file(dir.child("bad.krproj"),
                                              invalid, all, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::InvalidOptimization));
    CHECK(!dir.exists("bad.krproj"));

    pm::MultiTargetProject bad_selection = project;
    bad_selection.targets["kr232"].selections.set_single("runtime", "ghost");
    diagnostics = {};
    CHECK(!pm::save_multi_target_project_file(
        dir.child("badsel.krproj"), bad_selection, all, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnknownSelection));
    CHECK(!dir.exists("badsel.krproj"));

    // An existing legacy v1 document at the destination is read-only.
    dir.remove("formtest.krproj");
    dir.write("formtest.krproj", kLegacyMultiTarget);
    diagnostics = {};
    CHECK(!pm::save_multi_target_project_file(
        dir.child("formtest.krproj"), project, all, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::LegacyProjectReadOnly));
    CHECK_EQ(dir.read("formtest.krproj"), std::string(kLegacyMultiTarget));
    dir.remove("formtest.krproj");

    // Overwriting the same v3 document is fine; a v2 save in the folder is not.
    diagnostics = {};
    CHECK(pm::save_multi_target_project_file(dir.child("formtest.krproj"),
                                             project, all, diagnostics));
    pm::Project v2 = base_project("kr232");
    pm::Diagnostics v2_diag;
    CHECK(!pm::save_project_file(dir.child("v2.kr232proj"), v2,
                                 shipped_catalog("kr232"), v2_diag));
    CHECK(has_code(v2_diag, pm::DiagnosticCode::MultipleProjectFiles));
    CHECK(!dir.exists("v2.kr232proj"));

    // Structural save (no catalogs) writes the model as validated.
    TempDir bare;
    pm::MultiTargetProject minimal;
    pm::Diagnostics minimal_diag;
    CHECK(pm::multi_target_project_from_json(kMinimalV3, minimal,
                                             minimal_diag));
    pm::Diagnostics bare_diag;
    CHECK(pm::save_multi_target_project_file(bare.child("bare.krproj"),
                                             minimal, bare_diag));
    CHECK(!bare_diag.has_errors());
    const pm::MultiTargetLoadResult bare_loaded =
        pm::load_multi_target_project(bare.child("bare.krproj"));
    CHECK(bare_loaded.ok);
    CHECK(bare_loaded.project == minimal);

    // A save with catalogs fills the profiled target's defaults on the way
    // out, so the file matches what a catalog reload yields.
    TempDir defaults_dir;
    pm::MultiTargetProject omitted;
    omitted.sources = {"main.cpp"};
    omitted.targets["kr232"] = {};
    pm::Diagnostics defaults_diag;
    CHECK(pm::save_multi_target_project_file(
        defaults_dir.child("omitted.krproj"), omitted, all, defaults_diag));
    CHECK(!defaults_diag.has_errors());
    const pm::MultiTargetLoadResult defaults_loaded =
        pm::load_multi_target_project(defaults_dir.child("omitted.krproj"),
                                      all);
    CHECK(defaults_loaded.ok);
    CHECK_EQ(defaults_loaded.project.targets.at("kr232")
                 .selections.single("runtime"),
             std::string("standard"));
    CHECK_EQ(defaults_loaded.project.targets.at("kr232")
                 .selections.for_group("libraries")
                 .size(),
             static_cast<std::size_t>(6));
}

KRDBG_TEST(project_v3_and_v2_document_forms_stay_separate) {
    // The single-target parser and the legacy parser refuse a v3 document.
    pm::Diagnostics diagnostics;
    pm::Project v2;
    CHECK(!pm::project_from_json(kMinimalV3, v2, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));
    diagnostics = {};
    pm::v1::Project v1;
    CHECK(!pm::v1::project_from_json(kMinimalV3, v1, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));

    // The v3 parser refuses v2 and legacy v1 documents.
    diagnostics = {};
    pm::MultiTargetProject v3;
    CHECK(!pm::multi_target_project_from_json(kMinimalV2, v3, diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));
    diagnostics = {};
    CHECK(!pm::multi_target_project_from_json(kLegacyMultiTarget, v3,
                                              diagnostics));
    CHECK(has_code(diagnostics, pm::DiagnosticCode::UnsupportedVersion));

    // The v2 validator refuses a v3-shaped model handed to it by mistake.
    pm::Project wrong_version = base_project();
    wrong_version.version = pm::kMultiTargetProjectFormatVersion;
    CHECK(has_code(pm::validate_project(wrong_version),
                   pm::DiagnosticCode::UnsupportedVersion));

    // A v2 project promoted to v3 keeps building the same resolved target.
    const tc::TargetCatalog& catalog = shipped_catalog("kr232");
    pm::Project original = base_project();
    original.optimization = "-Os";
    original.listings = true;
    original.output = "out/game.kr232";
    original.defines = {"KR232=1"};
    original.selections.set_single("runtime", "standard");
    original.selections.set_single("kernel", "minimal");
    CHECK(!pm::apply_catalog_defaults(original, catalog).has_errors());
    const pm::MultiTargetProject promoted =
        pm::multi_target_from_project(original);
    const pm::TargetResolutionResult resolved =
        pm::resolve_target_project(promoted, "kr232");
    CHECK(resolved.ok);
    CHECK(resolved.project == original);
    CHECK(!pm::validate_multi_target_project(
               promoted, catalogs_for({"kr232"}))
               .has_errors());

    TempDir dir;
    pm::Diagnostics save_diag;
    CHECK(pm::save_multi_target_project_file(
        dir.child("promoted.krproj"), promoted, catalogs_for({"kr232"}),
        save_diag));
    const pm::LoadResult loaded =
        pm::load_project(dir.child("promoted.krproj"), &catalog, "kr232");
    CHECK(loaded.ok);
    CHECK(loaded.project == original);
    CHECK(loaded.multi_project.targets.size() == static_cast<std::size_t>(1));

    // While the v3 document is the active project, a legacy v1 conversion in
    // the same folder is refused and leaves the legacy file untouched.
    dir.write("legacy.krproj", kLegacyMultiTarget);
    pm::v1::Project legacy_model;
    pm::Diagnostics legacy_diag;
    CHECK(pm::v1::project_from_json(kLegacyMultiTarget, legacy_model,
                                    legacy_diag));
    const pm::LegacyConversionResult converted =
        pm::convert_legacy_project(legacy_model, catalog, "kr232");
    CHECK(converted.ok);
    const pm::LegacySaveResult blocked = pm::save_converted_legacy_project(
        dir.child("legacy.krproj"), dir.child("converted.kr232proj"),
        converted.project, catalog);
    CHECK(!blocked.ok);
    CHECK(has_code(blocked.diagnostics,
                   pm::DiagnosticCode::MultipleProjectFiles));
    CHECK(dir.exists("legacy.krproj"));
    CHECK(!dir.exists("converted.kr232proj"));
    CHECK(!dir.exists("legacy.krproj.bak"));

    // The v2 writer still emits a single-target document (no targets map) and
    // the v3 writer never emits a top-level target.
    CHECK(pm::project_to_json(original).find("\"targets\"") == std::string::npos);
    CHECK(pm::multi_target_project_to_json(promoted).find("\"target\":") ==
          std::string::npos);

    // A single-target v2 file still loads with or without a matching target
    // argument; a different target argument is a mismatch.
    TempDir single;
    single.write("formtest.kr232proj", kMinimalV2);
    const pm::LoadResult plain =
        pm::load_project(single.child("formtest.kr232proj"), &catalog, "kr232");
    CHECK(plain.ok);
    CHECK(!plain.multi_target);
    CHECK_EQ(plain.project.target, std::string("kr232"));
    CHECK(plain.multi_project.targets.empty());
    const pm::LoadResult requested =
        pm::load_project(single.child("formtest.kr232proj"), &catalog, "kr32");
    CHECK(!requested.ok);
    CHECK(has_code(requested.diagnostics, pm::DiagnosticCode::TargetMismatch));
}

KRDBG_TEST(project_v3_chooses_a_profile_for_a_required_or_preferred_target) {
    pm::MultiTargetProject project;
    project.targets["kr232"] = {};
    project.targets["kr32"] = {};

    // No requirement or hint: the first profile in canonical order.
    std::string error;
    CHECK_EQ(pm::choose_target_profile(project, {}, {}, &error),
             std::string("kr32"));
    CHECK(error.empty());
    // A preferred target is used only when profiled.
    CHECK_EQ(pm::choose_target_profile(project, {}, "kr232", &error),
             std::string("kr232"));
    CHECK_EQ(pm::choose_target_profile(project, {}, "kr216", &error),
             std::string("kr32"));
    // A required target must be profiled; there is no fallback.
    CHECK_EQ(pm::choose_target_profile(project, "kr232", "kr32", &error),
             std::string("kr232"));
    error.clear();
    CHECK(pm::choose_target_profile(project, "kr216", "kr32", &error).empty());
    CHECK(error.find("kr216") != std::string::npos);
    CHECK(error.find("kr232") != std::string::npos);
    // An empty document has no profile to choose.
    error.clear();
    CHECK(pm::choose_target_profile(pm::MultiTargetProject{}, {}, {}, &error)
              .empty());
    CHECK(!error.empty());
}
