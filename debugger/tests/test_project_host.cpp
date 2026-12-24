#include "test_framework.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "project_host.h"
#include "recent.h"
#include "settings_json.h"

namespace pm = krdbg::project;
using krdbg::SettingsDocument;
using krdbg::SettingsSchema;

namespace {

// The focused tests write under the build tree, never the system temp directory
// (CI and the developer sandbox both guarantee it is writable), and each
// directory removes itself.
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
               ("krdbg-project-host-" + std::to_string(stamp) + "-" +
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
};

std::string project_json(std::string_view target, std::string_view name) {
    return "{\"format\":\"krproj\",\"version\":2,\"target\":\"" +
           std::string(target) + "\",\"name\":\"" + std::string(name) +
           "\",\"sources\":[\"main.cpp\"]}";
}

// One v2 project file inside a fresh folder; returns its absolute portable path.
std::string write_project(const TempDir& dir, std::string_view target,
                          std::string_view name) {
    const std::string file =
        std::string(name) + "." + std::string(target) + "proj";
    dir.write(file, project_json(target, name));
    return dir.child(file);
}

krdbg::RecentEntry make_entry(krdbg::RecentEntryKind kind, std::string path,
                              std::string target) {
    krdbg::RecentEntry e;
    e.kind = kind;
    e.path = std::move(path);
    e.target = std::move(target);
    return e;
}

} // namespace

// ---------------------------------------------------------------------------
// Canonical paths and the legacy root helpers
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_canonical_root_removes_dot_dot_and_trailing_separator) {
    TempDir dir;
    const std::string canonical = dir.text();
    CHECK_EQ(pm::canonical_project_root(dir.child("sub") + "/../"), canonical);
    CHECK_EQ(pm::canonical_project_root(dir.text() + "/"), canonical);
    CHECK_EQ(pm::canonical_project_root(""), std::string());
    CHECK(pm::is_storable_project_root(canonical));
    CHECK(!pm::is_storable_project_root("relative/root"));
    CHECK(!pm::is_storable_project_root(""));
    CHECK(!pm::is_storable_project_root(canonical + "/bad\nname"));
}

KRDBG_TEST(project_host_normalizes_recent_roots) {
    const std::string alpha = "C:/repo/alpha";
    const std::string beta = "C:/repo/beta";
    const std::vector<std::string> normalized =
        pm::normalize_recent_project_roots(
            {alpha + "/", "relative/root", "", alpha, beta});
    CHECK(normalized == std::vector<std::string>({alpha, beta}));
    CHECK(pm::normalize_recent_project_roots(normalized) == normalized);

#if defined(_WIN32)
    const std::string lowered = "c:/REPO/ALPHA";
    CHECK(pm::normalize_recent_project_roots({alpha, lowered}) ==
          std::vector<std::string>({alpha}));
#endif
}

KRDBG_TEST(project_host_legacy_record_root_round_trips_before_the_document_exists) {
    TempDir dir;
    const std::string alpha = dir.child("alpha");
    const std::string beta = dir.child("beta");
    std::filesystem::create_directories(alpha);
    std::filesystem::create_directories(beta);

    // The root-based record() shim accepts any existing folder, including one
    // that has no project document yet; the entry stays an unresolved root.
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    CHECK(host.record(alpha));
    CHECK(host.record(beta));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));
    CHECK_EQ(host.recent_roots().size(), static_cast<std::size_t>(2));
    CHECK(host.recent_entries().front().kind == krdbg::RecentEntryKind::Project);
    CHECK_EQ(host.recent_entries().front().path, beta);
    CHECK(host.recent_entries().front().target.empty());
    CHECK(host.contains(alpha));
    CHECK(host.contains(beta));

    SettingsDocument document;
    host.store(document);
    CHECK_EQ(document.recent_entries.size(), static_cast<std::size_t>(2));
    CHECK_EQ(document.recent_project_roots.size(), static_cast<std::size_t>(2));
    pm::ProjectHost restored;
    restored.load(document);
    CHECK_EQ(restored.recent_entries().size(), static_cast<std::size_t>(2));
    CHECK(restored.recent_roots() == host.recent_roots());

    // Recording the folder before its document exists adds an unresolved root
    // entry; recording it again once the document exists replaces that root
    // entry with the project-file identity (the unrelated child roots stay).
    CHECK(host.record(dir.text()));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(3));
    CHECK(host.recent_entries().front().target.empty());
    const std::string project_file = write_project(dir, "kr232", "formtest");
    CHECK(host.record(dir.text()));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(3));
    CHECK_EQ(host.recent_entries().front().path, project_file);
    CHECK_EQ(host.recent_entries().front().path, project_file);
    CHECK_EQ(host.recent_entries().front().target, std::string("kr232"));
    CHECK(host.contains(dir.text()));
    CHECK(host.forget(dir.text()));
    CHECK(!host.contains(dir.text()));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));
}

// ---------------------------------------------------------------------------
// Recent entries: identity, bound, inference
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_recent_entries_are_bounded_to_five_and_promote) {
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    for (int index = 0; index < 7; ++index) {
        const std::string path =
            "C:/work/source" + std::to_string(index) + ".cpp";
        CHECK(host.record_recent(krdbg::RecentEntryKind::Source, path, "kr232"));
    }
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(5));
    CHECK_EQ(host.recent_entries().front().path,
             std::string("C:/work/source6.cpp"));
    CHECK_EQ(host.recent_entries().back().path,
             std::string("C:/work/source2.cpp"));

    // Re-recording promotes to the front rather than duplicating.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/source2.cpp", "kr232"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(5));
    CHECK_EQ(host.recent_entries().front().path,
             std::string("C:/work/source2.cpp"));
}

KRDBG_TEST(project_host_recent_entries_dedupe_on_path_and_target) {
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    // A dot-dot spelling of the same file is the same identity.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/src/main.cpp", "kr232"));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/src/../src/main.cpp", "kr232"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
    // The same source recorded for another target is a distinct identity.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/src/main.cpp", "kr32"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));
    // Promoting the older entry moves it to the front.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/src/main.cpp", "kr232"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));
    CHECK_EQ(host.recent_entries().front().target, std::string("kr232"));
    CHECK_EQ(host.recent_entries().back().target, std::string("kr32"));
    CHECK(host.contains_recent("C:/work/src/main.cpp", "kr232"));
    CHECK(!host.contains_recent("C:/work/src/main.cpp", "kr216"));
}

KRDBG_TEST(project_host_recent_kind_and_target_are_inferred_and_checked) {
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    std::string error;

    // Project target inferred from the extension.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Project,
                             "C:/work/formtest.kr232proj", "", &error));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK_EQ(host.recent_entries().front().target, std::string("kr232"));

    // Image target inferred from the extension.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Image,
                             "C:/work/formtest.kr216", "", &error));
    CHECK_EQ(host.recent_entries().front().target, std::string("kr216"));
    CHECK(host.recent_entries().front().kind == krdbg::RecentEntryKind::Image);

    // A source needs its target.
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Source,
                              "C:/work/main.cpp", "", &error));
    CHECK(!error.empty());
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));

    // Extension/target mismatch and unknown target are refused.
    error.clear();
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Project,
                              "C:/work/formtest.kr32proj", "kr232", &error));
    CHECK(error.find("kr32") != std::string::npos);
    error.clear();
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Source,
                              "C:/work/main.cpp", "kr64", &error));
    CHECK(error.find("kr64") != std::string::npos);
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Project,
                              "relative/formtest.kr232proj", "kr232", &error));
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Image,
                              "C:/work/formtest.elf", "kr232", &error));

    // The pure helpers agree about kind/target inference.
    CHECK(krdbg::infer_recent_kind("x.kr232proj") ==
          krdbg::RecentEntryKind::Project);
    CHECK(krdbg::infer_recent_kind("x.krproj") ==
          krdbg::RecentEntryKind::Project);
    CHECK(krdbg::infer_recent_kind("x.kr232") == krdbg::RecentEntryKind::Image);
    CHECK(krdbg::infer_recent_kind("x.cpp") == krdbg::RecentEntryKind::Source);
    CHECK_EQ(krdbg::infer_recent_target("x.kr232proj"), std::string_view("kr232"));
    CHECK_EQ(krdbg::infer_recent_target("x.kr32"), std::string_view("kr32"));
    CHECK(krdbg::infer_recent_target("x.cpp").empty());
}

KRDBG_TEST(project_host_recent_entries_normalize_drops_invalid_and_keeps_missing) {
    std::vector<krdbg::RecentEntry> entries = {
        make_entry(krdbg::RecentEntryKind::Source, "C:/work/a.cpp", "kr232"),
        make_entry(krdbg::RecentEntryKind::Source, "relative/b.cpp", "kr232"),
        make_entry(krdbg::RecentEntryKind::Source, "C:/work/a.cpp", "kr232"),
        make_entry(krdbg::RecentEntryKind::Source, "C:/work/c.cpp", "kr64"),
        make_entry(krdbg::RecentEntryKind::Image, "C:/work/d.kr232", ""),
        make_entry(krdbg::RecentEntryKind::Project, "C:/work/e.kr32proj", ""),
    };
    const std::vector<krdbg::RecentEntry> normalized =
        krdbg::normalize_recent_entries(entries);
    CHECK_EQ(normalized.size(), static_cast<std::size_t>(3));
    CHECK_EQ(normalized.at(0).path, std::string("C:/work/a.cpp"));
    CHECK_EQ(normalized.at(1).path, std::string("C:/work/d.kr232"));
    CHECK_EQ(normalized.at(1).target, std::string("kr232"));
    CHECK_EQ(normalized.at(2).target, std::string("kr32"));
    // Normalization is idempotent even though the files do not exist.
    CHECK(krdbg::normalize_recent_entries(normalized) == normalized);
}

// ---------------------------------------------------------------------------
// Persistence and legacy migration
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_entries_persist_in_the_user_document_with_legacy_shim) {
    TempDir dir;
    pm::ProjectHost history;
    history.set_recent_writes_enabled(true);
    const std::string project_file = write_project(dir, "kr232", "formtest");
    const std::string project_root = dir.text();
    const std::string source = dir.child("main.cpp");
    const std::string image = dir.child("formtest.kr232");
    CHECK(history.record_recent(krdbg::RecentEntryKind::Source, source,
                                "kr232"));
    CHECK(history.record_recent(krdbg::RecentEntryKind::Image, image, ""));
    CHECK(history.record_recent(krdbg::RecentEntryKind::Project, project_file,
                                ""));
    CHECK_EQ(history.recent_entries().size(), static_cast<std::size_t>(3));

    SettingsDocument document;
    history.store(document);
    CHECK_EQ(document.recent_entries.size(), static_cast<std::size_t>(3));
    CHECK(document.recent_entries == history.recent_entries());
    // The legacy array holds project roots only, derived from project entries.
    CHECK(document.recent_project_roots ==
          std::vector<std::string>({project_root}));

    const std::string json =
        krdbg::settings_json::document_to_json(SettingsSchema{}, document);
    CHECK(json.find("\"recent_entries\"") != std::string::npos);
    CHECK(json.find("\"kind\": \"project\"") != std::string::npos ||
          json.find("\"kind\":\"project\"") != std::string::npos);
    CHECK(json.find("\"recent_projects\"") != std::string::npos);
    CHECK(json.find(project_root) != std::string::npos);

    SettingsDocument parsed;
    std::string error;
    CHECK(krdbg::settings_json::document_from_json(json, SettingsSchema{},
                                                   parsed, error));
    CHECK(parsed.recent_entries.size() == history.recent_entries().size());
    pm::ProjectHost restored;
    restored.load(parsed);
    CHECK(restored.recent_entries() == history.recent_entries());
    // The shim returns the project root of the project entry.
    CHECK(restored.recent_roots() ==
          std::vector<std::string>({project_root}));

    // A document with no history writes no field.
    const std::string empty =
        krdbg::settings_json::document_to_json(SettingsSchema{},
                                               SettingsDocument{});
    CHECK(empty.find("recent_entries") == std::string::npos);
    CHECK(empty.find("recent_projects") == std::string::npos);
}

KRDBG_TEST(project_host_migrates_legacy_recent_projects) {
    TempDir dir;
    const std::string project_file = write_project(dir, "kr232", "formtest");
    const std::string project_root = dir.text();
    const std::string legacy_source = dir.child("legacy.cpp");

    // A legacy settings document with recent_projects roots only.
    const std::string json =
        "{\"version\":2,\"shared\":{},\"targets\":{},"
        "\"recent_projects\":[\"" +
        project_root + "\"]}";
    SettingsDocument parsed;
    std::string error;
    CHECK(krdbg::settings_json::document_from_json(json, SettingsSchema{},
                                                   parsed, error));
    CHECK_EQ(parsed.recent_project_roots.size(), static_cast<std::size_t>(1));
    CHECK_EQ(parsed.recent_entries.size(), static_cast<std::size_t>(1));
    if (!parsed.recent_entries.empty()) {
        CHECK(parsed.recent_entries.front().kind ==
              krdbg::RecentEntryKind::Project);
        CHECK(parsed.recent_entries.front().target.empty());
    }

    // The host resolves the root to the project document and infers the target.
    pm::ProjectHost host;
    host.load(parsed);
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
    if (!host.recent_entries().empty()) {
        CHECK_EQ(host.recent_entries().front().path, project_file);
        CHECK_EQ(host.recent_entries().front().target, std::string("kr232"));
    }
    CHECK(host.recent_roots() == std::vector<std::string>({project_root}));

    // An unresolved missing root stays visible with no target.
    SettingsDocument missing;
    missing.recent_entries.push_back(make_entry(
        krdbg::RecentEntryKind::Project, dir.child("gone"), ""));
    pm::ProjectHost missing_host;
    missing_host.load(missing);
    CHECK_EQ(missing_host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK(missing_host.recent_entries().front().target.empty());
    CHECK(missing_host.recent_entries().front().path == dir.child("gone"));
    CHECK(missing_host.newest_compatible("kr232") == nullptr);
    CHECK(missing_host.newest_compatible("") != nullptr);

    // A legacy v1 project with several targets is unresolved until conversion.
    TempDir legacy_dir;
    legacy_dir.write("project.krproj",
                     R"json({"format":"krproj","version":1,"sources":[],
                       "targets":{"kr32":{},"kr232":{}}})json");
    SettingsDocument legacy_document;
    legacy_document.recent_project_roots = {legacy_dir.text()};
    pm::ProjectHost legacy_host;
    legacy_host.load(legacy_document);
    CHECK_EQ(legacy_host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK(legacy_host.recent_entries().front().path ==
          legacy_dir.child("project.krproj"));
    CHECK(legacy_host.recent_entries().front().target.empty());
    (void)legacy_source;
}

// ---------------------------------------------------------------------------
// Cross-model Continue, forget, relocate
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_selects_the_newest_compatible_entry) {
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/old.cpp", "kr32"));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/new.cpp", "kr232"));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             "C:/work/other.cpp", "kr216"));

    // Newest compatible, not the newest overall.
    const krdbg::RecentEntry* compatible = host.newest_compatible("kr32");
    CHECK(compatible != nullptr);
    if (compatible != nullptr) {
        CHECK_EQ(compatible->path, std::string("C:/work/old.cpp"));
    }
    compatible = host.newest_compatible("kr232");
    CHECK(compatible != nullptr);
    if (compatible != nullptr) {
        CHECK_EQ(compatible->path, std::string("C:/work/new.cpp"));
    }
    CHECK(host.newest_compatible("") != nullptr);
    CHECK_EQ(host.newest_compatible("")->path,
             std::string("C:/work/other.cpp"));

    // Incompatible rows stay visible but are filtered for the locked model.
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(3));
    CHECK_EQ(host.recent_entries_for("kr232").size(), static_cast<std::size_t>(1));
    CHECK_EQ(host.recent_entries_for("").size(), static_cast<std::size_t>(3));

    // An unresolved entry only matches the model-agnostic demo.
    SettingsDocument unresolved_document;
    unresolved_document.recent_entries.push_back(
        make_entry(krdbg::RecentEntryKind::Project, "C:/work/gone", ""));
    pm::ProjectHost unresolved;
    unresolved.load(unresolved_document);
    CHECK(unresolved.newest_compatible("kr232") == nullptr);
    CHECK(unresolved.newest_compatible("") != nullptr);
    CHECK(unresolved.recent_entries_for("kr32").empty());
}

KRDBG_TEST(project_host_forget_and_relocate_update_the_entry) {
    TempDir dir;
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    const std::string project_file = write_project(dir, "kr232", "formtest");
    const std::string old_source = dir.child("old.cpp");
    const std::string image = dir.child("game.kr232");

    CHECK(host.record_recent(krdbg::RecentEntryKind::Source, old_source,
                             "kr232"));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Image, image, ""));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Project, project_file,
                             ""));

    std::string error;
    // Relocate the source to another file of the same target.
    const std::string new_source = dir.child("new.cpp");
    CHECK(host.relocate_recent(old_source, "kr232", new_source, &error));
    CHECK(host.contains_recent(new_source, "kr232"));
    CHECK(!host.contains_recent(old_source, "kr232"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(3));

    // A replacement project file must keep the recorded target.
    error.clear();
    CHECK(!host.relocate_recent(project_file, "kr232",
                                dir.child("other.kr32proj"), &error));
    CHECK(error.find("kr32") != std::string::npos);
    CHECK(host.contains_recent(project_file, "kr232"));
    error.clear();
    CHECK(!host.relocate_recent(project_file, "kr232",
                                dir.child("notaproject.cpp"), &error));
    CHECK(!error.empty());
    error.clear();
    CHECK(!host.relocate_recent("C:/work/no-such-entry.cpp", "kr232",
                                dir.child("x.cpp"), &error));
    CHECK(error.find("no such") != std::string::npos ||
          error.find("no recent") != std::string::npos);

    // An image replacement must keep/update the image target.
    error.clear();
    CHECK(!host.relocate_recent(image, "kr232", dir.child("x.kr216"), &error));
    CHECK(error.find("kr216") != std::string::npos);
    CHECK(host.relocate_recent(image, "kr232", dir.child("x.kr232"), &error));

    // Forgetting is by path + target.
    CHECK(!host.forget_recent(new_source, "kr32", &error));
    CHECK(host.forget_recent(new_source, "kr232", &error));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));
    CHECK(!host.contains_recent(new_source, "kr232"));
}

// ---------------------------------------------------------------------------
// Writes are opt-in: headless/DAP hosts never touch recents
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_recent_writes_are_disabled_by_default) {
    TempDir dir;
    const std::string project_file = write_project(dir, "kr232", "formtest");
    SettingsDocument document;
    document.recent_entries.push_back(
        make_entry(krdbg::RecentEntryKind::Source, dir.child("keep.cpp"),
                   "kr232"));
    document.recent_entries.push_back(make_entry(
        krdbg::RecentEntryKind::Project, project_file, "kr232"));
    document.recent_project_roots = {dir.text()};

    pm::ProjectHost host;
    host.load(document);
    CHECK(!host.recent_writes_enabled());
    const std::vector<krdbg::RecentEntry> before = host.recent_entries();
    CHECK_EQ(before.size(), static_cast<std::size_t>(2));

    std::string error;
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Source,
                              dir.child("new.cpp"), "kr232", &error));
    CHECK(error.find("read-only") != std::string::npos);
    CHECK(!host.forget_recent(before.front().path, before.front().target));
    CHECK(!host.relocate_recent(before.front().path, before.front().target,
                                dir.child("moved.cpp")));
    CHECK(!host.record_conversion(dir.child("project.krproj"), project_file,
                                  "kr232"));
    const pm::OpenProjectResult opened = host.open(project_file);
    CHECK(opened.ok);
    CHECK(host.recent_entries() == before);

    // Once enabled, the same operations update the in-memory list.
    host.set_recent_writes_enabled(true);
    CHECK(host.recent_writes_enabled());
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             dir.child("new.cpp"), "kr232", &error));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(3));
}

// ---------------------------------------------------------------------------
// OPEN PROJECT and conversion recording
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_open_records_only_successful_interactive_opens) {
    TempDir dir;
    const std::string project_file = write_project(dir, "kr232", "formtest");

    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    pm::OpenProjectResult opened = host.open(project_file);
    CHECK(opened.ok);
    CHECK(!opened.legacy);
    CHECK_EQ(opened.location.file, project_file);
    CHECK_EQ(opened.project.target, std::string("kr232"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
    if (!host.recent_entries().empty()) {
        CHECK_EQ(host.recent_entries().front().path, project_file);
        CHECK_EQ(host.recent_entries().front().target, std::string("kr232"));
        CHECK(host.recent_entries().front().kind ==
              krdbg::RecentEntryKind::Project);
    }

    // Opening the folder also records the document (not the folder).
    opened = host.open(dir.text());
    CHECK(opened.ok);
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK_EQ(host.recent_entries().front().path, project_file);

    // A failed open leaves history unchanged.
    dir.write("broken.kr32proj",
              R"json({"format":"krproj","version":2,"target":"kr232","sources":[]})json");
    opened = host.open(dir.child("broken.kr32proj"));
    CHECK(!opened.ok);
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK_EQ(host.recent_entries().front().path, project_file);

    // A legacy document opens for migration but is not recorded as a project.
    TempDir legacy_dir;
    legacy_dir.write("project.krproj",
                     R"json({"format":"krproj","version":1,"sources":["main.cpp"],
                       "targets":{"kr32":{},"kr232":{}}})json");
    opened = host.open(legacy_dir.text());
    CHECK(opened.ok);
    CHECK(opened.legacy);
    CHECK_EQ(opened.legacy_project.targets.size(), static_cast<std::size_t>(2));
    CHECK(opened.project.target.empty());
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(1));
}

KRDBG_TEST(project_host_record_conversion_moves_the_recent_entry) {
    TempDir dir;
    dir.write("project.krproj",
              R"json({"format":"krproj","version":1,"sources":["main.cpp"],
                "targets":{"kr32":{},"kr232":{}}})json");
    const std::string legacy_root = dir.text();
    const std::string legacy_file = dir.child("project.krproj");
    const std::string new_file = dir.child("formtest.kr232proj");

    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    // A legacy project entry (its target not yet chosen) and a newer source.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             dir.child("main.cpp"), "kr232"));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Project, legacy_file,
                             "kr32"));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));

    std::string error;
    CHECK(host.record_conversion(legacy_file, new_file, "kr232", &error));
    CHECK_EQ(host.recent_entries().size(), static_cast<std::size_t>(2));
    CHECK_EQ(host.recent_entries().front().path, new_file);
    CHECK_EQ(host.recent_entries().front().target, std::string("kr232"));
    CHECK(host.recent_entries().front().kind ==
          krdbg::RecentEntryKind::Project);
    CHECK(!host.contains_recent(legacy_root, ""));
    CHECK(!host.contains_recent(legacy_file, "kr32"));
    // A migrated legacy root entry is moved to the new project file as well.
    SettingsDocument migrated;
    migrated.recent_project_roots = {legacy_root};
    pm::ProjectHost root_host;
    root_host.set_recent_writes_enabled(true);
    root_host.load(migrated);
    CHECK_EQ(root_host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK_EQ(root_host.recent_entries().front().path, legacy_file);
    CHECK(root_host.record_conversion(legacy_file, new_file, "kr232", &error));
    CHECK_EQ(root_host.recent_entries().size(), static_cast<std::size_t>(1));
    CHECK_EQ(root_host.recent_entries().front().path, new_file);
}

// ---------------------------------------------------------------------------
// New Project wizard folder validation and error text
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_validates_new_project_folders) {
    TempDir dir;
    // Existing empty folder is a valid new-project location.
    pm::NewProjectFolderResult result =
        pm::validate_new_project_folder(dir.text());
    CHECK(result.ok);
    CHECK_EQ(result.root, dir.path.lexically_normal().generic_string());

    // A folder that already holds a project is an open, not a new project.
    dir.write("formtest.kr232proj", project_json("kr232", "formtest"));
    result = pm::validate_new_project_folder(dir.text());
    CHECK(!result.ok);
    CHECK(result.diagnostics.contains(pm::DiagnosticCode::Conflict));

    // Multiple project files keep discovery's exact diagnostic.
    dir.write("other.kr32proj", project_json("kr32", "other"));
    result = pm::validate_new_project_folder(dir.text());
    CHECK(!result.ok);
    CHECK(result.diagnostics.contains(
        pm::DiagnosticCode::MultipleProjectFiles));

    // Missing folder and empty input.
    CHECK(!pm::validate_new_project_folder("").ok);
    CHECK(!pm::validate_new_project_folder(dir.child("missing")).ok);
}

KRDBG_TEST(project_host_first_error_names_the_field) {
    pm::Diagnostics diagnostics;
    diagnostics.add_warning(pm::DiagnosticCode::ExternalPathUsed, "sources[0]",
                            "external");
    CHECK(pm::first_project_error(diagnostics).empty());
    diagnostics.add_error(pm::DiagnosticCode::PathEscapesRoot, "sources[1]",
                          "\"../x.c\" escapes the project root");
    diagnostics.add_error(pm::DiagnosticCode::InvalidValue, "base", "bad");
    CHECK_EQ(pm::first_project_error(diagnostics),
             std::string("sources[1]: \"../x.c\" escapes the project root"));
}

KRDBG_TEST(project_host_failed_operations_leave_recents_and_settings_alone) {
    TempDir dir;
    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                             dir.child("keep.cpp"), "kr232"));
    const std::vector<krdbg::RecentEntry> before = host.recent_entries();

    // A refused conversion record keeps the old entry (transactional update).
    std::string error;
    CHECK(!host.record_conversion(dir.child("project.krproj"),
                                  dir.child("not-a-project.cpp"), "kr232",
                                  &error));
    CHECK(!error.empty());
    CHECK(host.recent_entries() == before);

    // A settings write failure is reported, non-fatally, and leaves the
    // in-memory history untouched.
    SettingsDocument document;
    host.store(document);
    dir.write("blocker", "a file where a directory would be needed");
    const std::string blocked = dir.child("blocker/settings.json");
    error.clear();
    CHECK(!krdbg::settings_json::save_document_file(blocked, SettingsSchema{},
                                                    document, error));
    CHECK(!error.empty());
    CHECK(host.recent_entries() == before);

    // The same document still writes to a usable path and reloads.
    const std::string good = dir.child("user/settings.json");
    error.clear();
    CHECK(krdbg::settings_json::save_document_file(good, SettingsSchema{},
                                                   document, error));
    SettingsDocument reloaded;
    CHECK(krdbg::settings_json::load_document_file(good, SettingsSchema{},
                                                   reloaded, error));
    pm::ProjectHost restored;
    restored.load(reloaded);
    CHECK(restored.recent_entries() == before);
}

KRDBG_TEST(project_host_describes_and_opens_a_multi_target_project) {
    TempDir dir;
    dir.write("multi.krproj", R"json({
      "format": "krproj", "version": 3, "name": "multi",
      "sources": ["main.cpp"],
      "targets": {
        "kr232": {"optimization": "-Os"},
        "kr32": {"optimization": "-O1", "listings": true}
      }
    })json");
    const std::string file = dir.child("multi.krproj");
    const pm::RecentProjectEntry described =
        pm::describe_recent_project(dir.text());
    CHECK(described.available);
    CHECK_EQ(described.name, std::string("multi"));
    CHECK(described.targets ==
          std::vector<std::string>({"kr32", "kr232"}));

    pm::ProjectHost host;
    host.set_recent_writes_enabled(true);
    // An explicitly requested profile must exist: no fallback to another target.
    const pm::OpenProjectResult missing =
        host.open(dir.text(), nullptr, "kr216");
    CHECK(!missing.ok);
    CHECK(missing.diagnostics.contains(pm::DiagnosticCode::InvalidTarget));

    // Opening a profile resolves it and records recents as path + target.
    pm::OpenProjectResult opened = host.open(dir.text(), nullptr, "kr232");
    CHECK(opened.ok);
    CHECK(opened.multi_target);
    CHECK(!opened.legacy);
    CHECK_EQ(opened.project.target, std::string("kr232"));
    CHECK_EQ(opened.project.optimization, std::string("-Os"));
    CHECK_EQ(opened.multi_project.targets.size(),
             static_cast<std::size_t>(2));
    CHECK(host.contains_recent(file, "kr232"));
    CHECK(!host.contains_recent(file, "kr32"));

    // Without a requested target the first canonical profile is chosen.
    opened = host.open(dir.text());
    CHECK(opened.ok);
    CHECK(opened.multi_target);
    CHECK_EQ(opened.project.target, std::string("kr32"));
    CHECK(opened.project.listings);
    CHECK(host.contains_recent(file, "kr32"));
    CHECK(host.contains_recent(file, "kr232"));

    // A v2 document still opens with no target argument.
    TempDir v2dir;
    write_project(v2dir, "kr232", "single");
    const pm::OpenProjectResult v2 = host.open(v2dir.text());
    CHECK(v2.ok);
    CHECK(!v2.multi_target);
    CHECK_EQ(v2.project.target, std::string("kr232"));
}
