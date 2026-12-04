#include "test_framework.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "project_host.h"
#include "settings_json.h"

namespace pm = krdbg::project;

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
    void make_directory(std::string_view relative) const {
        std::error_code code;
        std::filesystem::create_directories(path / std::string(relative), code);
        CHECK(!code);
    }
    void write(std::string_view relative, std::string_view content) const {
        const std::filesystem::path file =
            path / std::filesystem::path(std::string(relative));
        std::error_code code;
        std::filesystem::create_directories(file.parent_path(), code);
        std::ofstream output(file, std::ios::binary);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.flush();
        CHECK(static_cast<bool>(output));
    }
};

constexpr std::string_view kMinimalProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "host-project",
  "sources": ["main.cpp"],
  "targets": {"kr32": {}}
})json";

constexpr std::string_view kTwoTargetProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "demo",
  "sources": ["main.cpp"],
  "targets": {"kr232": {}, "kr32": {}}
})json";

std::string canonical(const TempDir& directory) {
    return pm::canonical_project_root(directory.text());
}

} // namespace

// ---------------------------------------------------------------------------
// Canonical form, validation and dedup of the stored history
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_canonical_root_removes_dot_dot_and_trailing_separator) {
    TempDir directory;
    const std::string plain = canonical(directory);
    CHECK(!plain.empty());
    CHECK(pm::is_absolute_path(plain));
    CHECK_EQ(plain.back() == '/', false);

    // "." and ".." segments and a trailing separator name the same folder and
    // therefore the same stored root.
    CHECK_EQ(pm::canonical_project_root(directory.text() + "/./"),
             plain);
    CHECK_EQ(pm::canonical_project_root(directory.child("sub/..")), plain);
    CHECK(pm::canonical_project_root("").empty());
}

KRDBG_TEST(project_host_normalizes_recent_roots) {
    TempDir directory;
    directory.make_directory("alpha");
    directory.make_directory("beta");
    const std::string alpha = pm::canonical_project_root(directory.child("alpha"));
    const std::string beta = pm::canonical_project_root(directory.child("beta"));
    CHECK(pm::is_storable_project_root(alpha));
    CHECK(!pm::is_storable_project_root("relative/root"));
    CHECK(!pm::is_storable_project_root(""));

    const std::vector<std::string> normalized =
        pm::normalize_recent_project_roots({alpha + "/", "relative/root", "",
                                            beta, alpha, beta});
    CHECK_EQ(normalized.size(), 2U);
    CHECK_EQ(normalized.at(0), alpha);
    CHECK_EQ(normalized.at(1), beta);
    // Idempotent: normalising a normalised list changes nothing.
    CHECK(pm::normalize_recent_project_roots(normalized) == normalized);

#if defined(_WIN32)
    // Windows compares paths without case, so the same root typed with different
    // case is one history entry; the first spelling is kept.
    std::string lowered = alpha;
    for (char& ch : lowered) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    const std::vector<std::string> folded =
        pm::normalize_recent_project_roots({alpha, lowered});
    CHECK_EQ(folded.size(), 1U);
    CHECK_EQ(folded.at(0), alpha);
#endif
}

// ---------------------------------------------------------------------------
// The user-document-backed history: order, dedup, bounds, persistence
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_records_most_recent_first_and_dedups) {
    TempDir directory;
    directory.make_directory("alpha");
    directory.make_directory("beta");
    directory.make_directory("gamma");
    const std::string alpha = pm::canonical_project_root(directory.child("alpha"));
    const std::string beta = pm::canonical_project_root(directory.child("beta"));
    const std::string gamma = pm::canonical_project_root(directory.child("gamma"));

    pm::ProjectHost host;
    CHECK(host.record(alpha));
    CHECK(host.record(beta));
    CHECK(host.record(alpha));  // re-open moves the root to the front, not adds
    CHECK_EQ(host.recent_roots().size(), 2U);
    CHECK_EQ(host.recent_roots().at(0), alpha);
    CHECK_EQ(host.recent_roots().at(1), beta);
    CHECK(host.contains(alpha));

    CHECK(host.record(gamma));
    CHECK_EQ(host.recent_roots().at(0), gamma);
    CHECK(host.forget(alpha));
    CHECK_EQ(host.recent_roots().size(), 2U);
    CHECK(!host.contains(alpha));
    CHECK(!host.forget(alpha));

    // Validation: a missing directory and a regular file never enter history.
    const std::size_t before = host.recent_roots().size();
    CHECK(!host.record(directory.child("missing")));
    directory.write("a-file.txt", "content");
    CHECK(!host.record(directory.child("a-file.txt")));
    CHECK_EQ(host.recent_roots().size(), before);
}

KRDBG_TEST(project_host_bounds_the_history_to_the_most_recent_roots) {
    TempDir directory;
    pm::ProjectHost host;
    std::vector<std::string> roots;
    for (std::size_t index = 0; index < pm::kMaxRecentProjectRoots + 3;
         ++index) {
        const std::string name = "root-" + std::to_string(index);
        directory.make_directory(name);
        const std::string root = pm::canonical_project_root(directory.child(name));
        roots.push_back(root);
        CHECK(host.record(root));
    }
    CHECK_EQ(host.recent_roots().size(), pm::kMaxRecentProjectRoots);
    // Newest first and the oldest entries are the ones dropped.
    CHECK_EQ(host.recent_roots().front(), roots.back());
    CHECK(!host.contains(roots.front()));
    CHECK(host.contains(roots.at(3)));
}

KRDBG_TEST(project_host_persists_history_in_the_user_settings_document) {
    TempDir directory;
    directory.make_directory("alpha");
    directory.make_directory("beta");
    const std::string alpha = pm::canonical_project_root(directory.child("alpha"));
    const std::string beta = pm::canonical_project_root(directory.child("beta"));

    pm::ProjectHost host;
    CHECK(host.record(alpha));
    CHECK(host.record(beta));

    krdbg::SettingsDocument user;
    user.shared.values["cc.target"] = std::string("kr232");
    user.shared.origins["cc.target"] = krdbg::SettingOrigin::User;
    host.store(user);
    CHECK(user.recent_project_roots == host.recent_roots());
    // The history is beside the schema values: storing it leaves them alone.
    CHECK_EQ(std::get<std::string>(user.shared.values.at("cc.target")),
             std::string("kr232"));

    const krdbg::SettingsSchema schema;
    const std::string json =
        krdbg::settings_json::document_to_json(schema, user);
    CHECK(json.find("\"recent_projects\"") != std::string::npos);
    CHECK(json.find(alpha) != std::string::npos);
    CHECK(json.find(beta) != std::string::npos);

    // The saved file reloads into the same history, in the same order.
    const std::string path = directory.child("settings.json");
    std::string error;
    CHECK(krdbg::settings_json::save_document_file(path, schema, user, error));
    krdbg::SettingsDocument reloaded;
    CHECK(krdbg::settings_json::load_document_file(path, schema, reloaded,
                                                   error));
    CHECK(reloaded.recent_project_roots ==
          std::vector<std::string>({beta, alpha}));

    pm::ProjectHost restored;
    restored.load(reloaded);
    CHECK(restored.recent_roots() == host.recent_roots());
}

KRDBG_TEST(project_host_load_validates_and_cleans_a_stored_history) {
    TempDir directory;
    directory.make_directory("alpha");
    const std::string alpha = pm::canonical_project_root(directory.child("alpha"));
    CHECK(!alpha.empty());

    krdbg::SettingsDocument user;
    user.recent_project_roots = {"relative/root", "", alpha + "/", alpha,
                                 "also-relative"};
    pm::ProjectHost host;
    host.load(user);
    CHECK_EQ(host.recent_roots().size(), 1U);
    CHECK_EQ(host.recent_roots().at(0), alpha);

    // A fresh document writes no recent field, so profiles without history keep
    // their previous file shape.
    const krdbg::SettingsSchema schema;
    const std::string empty_json = krdbg::settings_json::document_to_json(
        schema, krdbg::SettingsDocument{});
    CHECK(empty_json.find("recent_projects") == std::string::npos);
}

// ---------------------------------------------------------------------------
// OPEN PROJECT: discovery through the host action
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_open_discovers_loads_and_records) {
    TempDir directory;
    directory.write("project.krproj", kMinimalProject);

    pm::ProjectHost host;
    const pm::OpenProjectResult opened = host.open(directory.text());
    CHECK(opened.ok);
    CHECK_EQ(opened.project.name, std::string("host-project"));
    CHECK_EQ(opened.location.root, canonical(directory));
    CHECK_EQ(std::filesystem::path(opened.location.file).filename().string(),
             std::string("project.krproj"));
    CHECK_EQ(host.recent_roots().size(), 1U);
    CHECK_EQ(host.recent_roots().at(0), opened.location.root);

    // A `.krproj` path opens the same project; the root is what enters history.
    const pm::OpenProjectResult by_file =
        host.open(directory.child("project.krproj"));
    CHECK(by_file.ok);
    CHECK_EQ(by_file.location.root, canonical(directory));
    CHECK_EQ(host.recent_roots().size(), 1U);

    // A named project file is the single document at the root discovery accepts.
    TempDir named;
    named.write("app.krproj", kMinimalProject);
    pm::ProjectHost named_host;
    const pm::OpenProjectResult named_open = named_host.open(named.text());
    CHECK(named_open.ok);
    CHECK_EQ(std::filesystem::path(named_open.location.file).filename().string(),
             std::string("app.krproj"));
}

KRDBG_TEST(project_host_open_failure_leaves_history_unchanged) {
    TempDir directory;
    directory.make_directory("alpha");
    const std::string alpha = pm::canonical_project_root(directory.child("alpha"));

    pm::ProjectHost host;
    CHECK(host.record(alpha));
    const std::vector<std::string> before = host.recent_roots();

    // No project file: discovery reports it and history is untouched.
    TempDir empty;
    const pm::OpenProjectResult missing = host.open(empty.text());
    CHECK(!missing.ok);
    CHECK(missing.diagnostics.contains(
        pm::DiagnosticCode::ProjectFileNotFound));
    CHECK(host.recent_roots() == before);

    // Two project documents: one-project-per-root is rejected before any record.
    TempDir doubled;
    doubled.write("project.krproj", kMinimalProject);
    doubled.write("extra.krproj", kMinimalProject);
    const pm::OpenProjectResult ambiguous = host.open(doubled.text());
    CHECK(!ambiguous.ok);
    CHECK(ambiguous.diagnostics.contains(
        pm::DiagnosticCode::MultipleProjectFiles));
    CHECK(host.recent_roots() == before);

    // A non-project path and an empty path are refusals with a diagnostic.
    const pm::OpenProjectResult nonexistent = host.open(empty.child("nope"));
    CHECK(!nonexistent.ok);
    CHECK(nonexistent.diagnostics.contains(pm::DiagnosticCode::RootNotFound));
    const pm::OpenProjectResult blank = host.open("");
    CHECK(!blank.ok);
    CHECK(blank.diagnostics.contains(pm::DiagnosticCode::RootNotFound));
    CHECK(host.recent_roots() == before);
}

// ---------------------------------------------------------------------------
// The chooser rows the surface renders in Phase 2B
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_recent_entries_describe_available_projects) {
    TempDir directory;
    directory.write("project.krproj", kTwoTargetProject);

    pm::ProjectHost host;
    CHECK(host.record(directory.text()));
    const std::vector<pm::RecentProjectEntry> entries = host.recent_projects();
    CHECK_EQ(entries.size(), 1U);
    if (entries.size() == 1U) {
        CHECK(entries[0].available);
        CHECK_EQ(entries[0].name, std::string("demo"));
        CHECK_EQ(entries[0].root, canonical(directory));
        CHECK(entries[0].targets ==
              std::vector<std::string>({"kr32", "kr232"}));
    }

    // An unavailable root keeps its location and folder name: the chooser can
    // still show where the project was.
    const std::string gone =
        pm::canonical_project_root(directory.child("gone-project"));
    const pm::RecentProjectEntry unavailable =
        pm::describe_recent_project(gone);
    CHECK(!unavailable.available);
    CHECK_EQ(unavailable.name, std::string("gone-project"));
    CHECK(unavailable.targets.empty());
}

// ---------------------------------------------------------------------------
// NEW PROJECT: the wizard's folder step
// ---------------------------------------------------------------------------

KRDBG_TEST(project_host_validates_new_project_folders) {
    TempDir directory;
    directory.make_directory("fresh");
    const pm::NewProjectFolderResult fresh =
        pm::validate_new_project_folder(directory.child("fresh"));
    CHECK(fresh.ok);
    CHECK_EQ(fresh.root, pm::canonical_project_root(directory.child("fresh")));
    CHECK(pm::is_storable_project_root(fresh.root));

    // A folder that already holds a project is aimed at OPEN PROJECT instead.
    directory.write("taken/project.krproj", kMinimalProject);
    const pm::NewProjectFolderResult taken =
        pm::validate_new_project_folder(directory.child("taken"));
    CHECK(!taken.ok);
    CHECK(taken.diagnostics.contains(pm::DiagnosticCode::Conflict));
    CHECK(!pm::first_project_error(taken.diagnostics).empty());

    // Two documents is a broken root; discovery's exact diagnostic is kept.
    directory.write("broken/project.krproj", kMinimalProject);
    directory.write("broken/other.krproj", kMinimalProject);
    const pm::NewProjectFolderResult broken =
        pm::validate_new_project_folder(directory.child("broken"));
    CHECK(!broken.ok);
    CHECK(broken.diagnostics.contains(
        pm::DiagnosticCode::MultipleProjectFiles));

    // Missing folder, a regular file and an empty selection are all errors.
    CHECK(!pm::validate_new_project_folder(directory.child("missing")).ok);
    directory.write("plain.txt", "not a directory");
    const pm::NewProjectFolderResult file =
        pm::validate_new_project_folder(directory.child("plain.txt"));
    CHECK(!file.ok);
    CHECK(file.diagnostics.contains(pm::DiagnosticCode::RootNotFound));
    CHECK(!pm::validate_new_project_folder("").ok);
}

KRDBG_TEST(project_host_first_error_names_the_field) {
    pm::Diagnostics diagnostics;
    diagnostics.add_error(pm::DiagnosticCode::ProjectFileNotFound, "",
                          "no project file");
    CHECK_EQ(pm::first_project_error(diagnostics),
             std::string("no project file"));
    diagnostics.add_error(pm::DiagnosticCode::InvalidTarget, "targets.kr999",
                          "unknown target");
    CHECK_EQ(pm::first_project_error(diagnostics),
             std::string("no project file"));
    pm::Diagnostics fielded;
    fielded.add_error(pm::DiagnosticCode::InvalidTarget, "targets.kr999",
                      "unknown target");
    CHECK_EQ(pm::first_project_error(fielded),
             std::string("targets.kr999: unknown target"));
    CHECK(pm::first_project_error(pm::Diagnostics{}).empty());
}
