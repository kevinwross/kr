#include "test_framework.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "test_scene.h"

namespace {
int row_step() {
    return std::max(16, krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall) + 2);
}

std::string format_hash(std::uint64_t hash) {
    char buffer[24] = {};
    std::snprintf(buffer, sizeof(buffer), "%016llX",
                  static_cast<unsigned long long>(hash));
    return buffer;
}

// The rendered hash may be platform-dependent (MSVC and GCC rasterize the
// embedded fonts differently). A "-linux" variant is preferred when it exists;
// an update run on Linux creates one.
std::string golden_stem(const char* name) {
    std::string stem(name);
    const std::string suffix = ".hash";
    if (stem.size() > suffix.size() &&
        stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
        stem.resize(stem.size() - suffix.size());
    }
    return stem;
}

std::string golden_path(const char* name, bool for_write) {
#if defined(__linux__)
    (void)for_write;
    return std::string(KRDBG_GOLDEN_DIR) + "/" + golden_stem(name) + "-linux.hash";
#else
    (void)for_write;
    return std::string(KRDBG_GOLDEN_DIR) + "/" + name;
#endif
}

std::string read_golden(const char* name) {
#if defined(__linux__)
    const std::string linux_path = golden_path(name, false);
    std::ifstream probe(linux_path);
    if (probe.good()) {
        std::string value;
        std::getline(probe, value);
        return value;
    }
#endif
    std::ifstream input(golden_path(name, false));
    std::string value;
    std::getline(input, value);
    return value;
}

krdbg::SettingsSchema demo_settings_schema() {
    krdbg::SettingsSchema schema;
    schema.groups = {
        krdbg::SettingsGroup{"vm", "Virtual Machine", "VM memory", 10},
        krdbg::SettingsGroup{"run", "Run", "Execution limits", 20},
        krdbg::SettingsGroup{"env", "Environment", "Guest environment", 30},
    };
    krdbg::SettingDescriptor ram;
    ram.id = "vm.ram_mb";
    ram.group = "vm";
    ram.label = "RAM";
    ram.description = "Guest RAM size. Requires reload.";
    ram.type = krdbg::SettingType::Int;
    ram.default_json = "128";
    ram.has_range = true;
    ram.min = 16;
    ram.max = 2048;
    ram.step = 16;
    ram.unit = "MiB";
    ram.requires_restart = true;
    schema.settings.push_back(ram);
    krdbg::SettingDescriptor limit;
    limit.id = "run.limit";
    limit.group = "run";
    limit.label = "Instruction limit";
    limit.description = "Maximum instructions per run slice.";
    limit.type = krdbg::SettingType::Int;
    limit.default_json = "1000000";
    limit.has_range = true;
    limit.min = 1000;
    limit.max = 100000000;
    schema.settings.push_back(limit);
    krdbg::SettingDescriptor env;
    env.id = "env";
    env.group = "env";
    env.label = "Environment";
    env.description = "KEY=VALUE entries passed to the guest.";
    env.type = krdbg::SettingType::StringMap;
    schema.settings.push_back(env);
    return schema;
}

krdbg::SettingsSnapshot demo_settings_values() {
    krdbg::SettingsSnapshot values;
    values.values["vm.ram_mb"] = std::int64_t{128};
    values.values["run.limit"] = std::int64_t{1000000};
    values.values["env"] = std::map<std::string, std::string>{
        {"PATH", "/bin"}, {"TERM", "dumb"}};
    values.origins["vm.ram_mb"] = krdbg::SettingOrigin::User;
    return values;
}

void write_golden(const char* name, const std::string& value) {
    const std::string path = golden_path(name, true);
    // Binary mode: a rewritten hash must be a 16-character value plus "\n", not
    // the host's text newline. Otherwise a Windows update run leaves CRLF files
    // that show up as spurious working-tree modifications and do not compare
    // byte-for-byte with a Linux checkout.
    std::ofstream output(path, std::ios::binary);
    output << value << "\n";
    if (!output) {
        krdbg::test::fail(__FILE__, __LINE__, "cannot write golden " + path);
    }
}

// KRDBG_UPDATE_GOLDENS=1 rewrites the committed hash instead of comparing it.
// The gate never sets it; it exists so an intentional layout change updates
// every golden in one reviewed run.
bool updating_goldens() {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, "KRDBG_UPDATE_GOLDENS") != 0 || value == nullptr) {
        return false;
    }
    const bool enabled = value[0] != '\0';
    std::free(value);
    return enabled;
#else
    const char* value = std::getenv("KRDBG_UPDATE_GOLDENS");
    return value != nullptr && value[0] != '\0';
#endif
}

void expect_golden(const char* name, std::uint64_t hash) {
    const std::string actual = format_hash(hash);
    if (updating_goldens()) {
        write_golden(name, actual);
        return;
    }
    CHECK_EQ(actual, read_golden(name));
}

// A fixed project folder for the chooser/wizard goldens. The hashes must not
// depend on the machine: the chooser draws a project by name (not its path), and
// the wizard names a folder by its last two path components, so a fixed folder
// under the build tree renders the same text on every Windows checkout (and on
// Linux, where the last two components are the same after the mirror build).
// Each golden test recreates the folder so a previous run cannot leak into it.
std::filesystem::path golden_project_dir(std::string_view name) {
#if defined(KRDBG_TEST_TEMP_DIR)
    const std::filesystem::path root(KRDBG_TEST_TEMP_DIR);
#else
    const std::filesystem::path root = std::filesystem::temp_directory_path();
#endif
    const std::filesystem::path path = root / std::string(name);
    std::error_code code;
    std::filesystem::remove_all(path, code);
    std::filesystem::create_directories(path, code);
    if (code) {
        krdbg::test::fail(__FILE__, __LINE__,
                          "cannot create golden project folder");
    }
    return path;
}

void golden_write(const std::filesystem::path& path, std::string_view relative,
                  std::string_view content) {
    const std::filesystem::path file = path / std::filesystem::path(std::string(relative));
    std::error_code code;
    std::filesystem::create_directories(file.parent_path(), code);
    std::ofstream output(file, std::ios::binary);
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    output.flush();
    CHECK(static_cast<bool>(output));
}

constexpr std::string_view kGoldenAlphaProject = R"json({
  "format": "krproj", "version": 2, "target": "kr232",
  "name": "alpha-project", "description": "",
  "build_root": ".krdbg/build", "sources": ["main.cpp"],
  "optimization": "-O2", "listings": false,
  "selections": {"runtime": "standard", "libraries": ["display", "input"]},
  "output": "", "entry": "", "base": "", "far_calls": false,
  "include_paths": [], "defines": [], "custom_objects": [], "external": [],
  "build": null
})json";

// The wizard's fixed golden folder: a tiny source tree whose files the ADD FILES
// picker adds (choosing the folder itself never scans).
std::filesystem::path golden_wizard_folder() {
    const std::filesystem::path root = golden_project_dir("krdbg-wizard-golden");
    golden_write(root, "main.cpp", "int main() { return 0; }\n");
    golden_write(root, "lib/device.cpp", "int device(void) { return 0; }\n");
    golden_write(root, "boot/start.s", "nop\n");
    return root;
}
} // namespace

KRDBG_TEST(golden_empty_state_matches_the_committed_hash) {
    krdbg::test::TestScene scene(false);
    expect_golden("empty.hash", scene.render_hash());
}

KRDBG_TEST(golden_loaded_state_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    expect_golden("loaded.hash", scene.render_hash());
}

KRDBG_TEST(golden_running_state_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true, true);
    CHECK(scene.surface->running());
    expect_golden("running.hash", scene.render_hash());
}

KRDBG_TEST(golden_video_state_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    scene.click(video.x + video.width / 2, video.y + video.height / 2);
    expect_golden("video.hash", scene.render_hash());
}

KRDBG_TEST(golden_video_16_9_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->video_source().set_mode(320, 180);
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    scene.click(video.x + video.width / 2, video.y + video.height / 2);
    expect_golden("video16.hash", scene.render_hash());
}

KRDBG_TEST(golden_error_state_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    scene.surface->set_error("could not load examples/fake/fake.kr32");
    expect_golden("error.hash", scene.render_hash());
}

KRDBG_TEST(golden_settings_dialog_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    scene.host.schema = demo_settings_schema();
    scene.host.values = demo_settings_values();
    const krdbg::Rect gear = scene.surface->layout().toolbar_gear;
    scene.click(gear.x + gear.width / 2, gear.y + gear.height / 2);
    CHECK(scene.surface->settings_open());
    expect_golden("settings.hash", scene.render_hash());
}

KRDBG_TEST(golden_context_menu_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect source = scene.surface->layout().source;
    scene.click(source.x + 120, source.y + 28 + 3 * row_step() + 8, 1);
    expect_golden("context.hash", scene.render_hash());
}

KRDBG_TEST(golden_tooltip_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect state = scene.surface->layout().state;
    scene.mouse_move(state.x + 20, state.y + 28 + 3 * row_step() + 8);
    CHECK(scene.surface->tooltip_visible());
    expect_golden("tooltip.hash", scene.render_hash());
}

KRDBG_TEST(golden_variable_expansion_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect variables = scene.surface->layout().variables;
    scene.click(variables.x + 20, variables.y + 28 + 4 * row_step() + 8);
    expect_golden("variables.hash", scene.render_hash());
}

KRDBG_TEST(golden_com_bytes_match_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->com().reset();
    scene.fake_target->com().push_output("hello\nworld\n");
    expect_golden("com.hash", scene.render_hash());
}

KRDBG_TEST(golden_no_com_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true, false, false, false, true);
    expect_golden("no-com.hash", scene.render_hash());
}

KRDBG_TEST(golden_no_video_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true, false, false, true, false);
    expect_golden("no-video.hash", scene.render_hash());
}

// The text terminal's committed frame: a fake target with a display, no real VM
// linked. The adapter-free goldens above are unchanged because the display is an
// opt-in device on the fake target.
KRDBG_TEST(golden_display_state_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    CHECK(scene.surface->display_tab_active());
    expect_golden("display.hash", scene.render_hash());
}

// Home with no recents: the empty recents column, the start actions, model-
// aware examples and the krdbg_demo target selector.
KRDBG_TEST(golden_home_empty_matches_the_committed_hash) {
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->home_row_count(), 0);
    CHECK_EQ(scene.surface->layout().home_example_count, 3);
    CHECK_EQ(scene.surface->layout().home_target_count, 3);
    CHECK_EQ(scene.surface->home_target(), std::string("kr232"));
    expect_golden("home-empty.hash", scene.render_hash());
}

// Home with recents: a project Continue row (Build & debug / Edit project...),
// a source row, an image row and a missing project in the MISSING group, with
// the model-aware example list for the selected target.
KRDBG_TEST(golden_home_recents_matches_the_committed_hash) {
    const std::filesystem::path root =
        golden_project_dir("krdbg-home-golden");
    golden_write(root, "alpha.kr232proj", kGoldenAlphaProject);
    golden_write(root, "examples/app.cpp", "int main() { return 0; }\n");
    golden_write(root, "examples/app.kr232", "image\n");
    // Home-UI golden: disable the startup auto-Continue so the recents screen
    // stays visible (auto-Continue has its own surface tests).
    krdbg::test::TestScene scene(false, false, false, true, true, false, false);
    scene.host.recent_entries_list = {
        {krdbg::RecentEntryKind::Project,
         (root / "alpha.kr232proj").generic_string(), "kr232"},
        {krdbg::RecentEntryKind::Source,
         (root / "examples/app.cpp").generic_string(), "kr232"},
        {krdbg::RecentEntryKind::Image,
         (root / "examples/app.kr232").generic_string(), "kr232"},
        {krdbg::RecentEntryKind::Project,
         (root / "missing/gone.kr232proj").generic_string(), "kr232"}};
    scene.surface->tick();
    CHECK_EQ(scene.surface->home_row_count(), 4);
    CHECK_EQ(scene.surface->home_missing_count(), 1);
    CHECK_EQ(scene.surface->home_continue_index(), 0);
    expect_golden("home-recents.hash", scene.render_hash());
}

// A target-locked VM host's Home (mockup 01): fixed model header badge, the
// target-locked context card, and only the entries for the locked target. Newer
// other-model and unresolved entries are hidden (the stored history keeps
// them); the locked target's missing project is in the MISSING group.
KRDBG_TEST(golden_home_locked_matches_the_committed_hash) {
    const std::filesystem::path root =
        golden_project_dir("krdbg-home-locked-golden");
    golden_write(root, "alpha.kr232proj", kGoldenAlphaProject);
    golden_write(root, "examples/app.cpp", "int main() { return 0; }\n");
    golden_write(root, "examples/app.kr232", "image\n");
    golden_write(root, "other.kr216proj", "{}");
    // Home-UI golden: keep the locked Home visible; auto-Continue is covered
    // separately.
    krdbg::test::TestScene scene(false, false, false, true, true, false, false);
    scene.host.target_locked_value = true;
    scene.host.active_target_value = "kr232";
    scene.host.recent_entries_list = {
        {krdbg::RecentEntryKind::Project,
         (root / "alpha.kr232proj").generic_string(), "kr232"},
        {krdbg::RecentEntryKind::Source,
         (root / "examples/app.cpp").generic_string(), "kr232"},
        {krdbg::RecentEntryKind::Image,
         (root / "examples/app.kr232").generic_string(), "kr232"},
        {krdbg::RecentEntryKind::Project,
         (root / "other.kr216proj").generic_string(), "kr216"},
        {krdbg::RecentEntryKind::Source,
         (root / "examples/unresolved.cpp").generic_string(), ""},
        {krdbg::RecentEntryKind::Project,
         (root / "missing/gone.kr216proj").generic_string(), "kr216"}};
    scene.surface->tick();
    CHECK(scene.surface->home_target_locked());
    CHECK_EQ(scene.surface->home_row_count(), 3);
    CHECK_EQ(scene.surface->home_missing_count(), 0);
    CHECK_EQ(scene.surface->home_continue_index(), 0);
    CHECK_EQ(scene.surface->layout().home_target_count, 0);
    expect_golden("home-locked.hash", scene.render_hash());
}

// The wizard in sequence: PROJECT (folder/name/description, compact target
// selector, target-dependent project-file preview), then SOURCES + REVIEW
// (empty until ADD FILES adds the multi-selected sources; the review block
// becomes the project document).
void open_golden_wizard(krdbg::test::TestScene& scene,
                        const std::filesystem::path& root) {
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root.generic_string();
    scene.surface->tick();
    CHECK(scene.send_key(0, 'N'));
    CHECK(scene.surface->project_wizard_visible());
    // New Project opens the card with an empty root; CHOOSE FOLDER inside the
    // card is the only folder picker and returns the golden folder.
    CHECK(scene.surface->project_wizard_root().empty());
    const krdbg::Rect choose = scene.surface->layout().wizard_choose_folder;
    CHECK(scene.click(choose.x + choose.width / 2,
                      choose.y + choose.height / 2));
    CHECK_EQ(scene.surface->project_wizard_root(), root.generic_string());
}

void click_wizard_next(krdbg::test::TestScene& scene) {
    const krdbg::Rect next = scene.surface->layout().wizard_next;
    CHECK(scene.click(next.x + next.width / 2, next.y + next.height / 2));
}

void golden_wizard_add_sources(krdbg::test::TestScene& scene,
                               const std::filesystem::path& root) {
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {
        (root / "main.cpp").generic_string(),
        (root / "lib/device.cpp").generic_string(),
        (root / "boot/start.s").generic_string()};
    const krdbg::Rect add = scene.surface->layout().wizard_add_files;
    CHECK(!add.empty());
    CHECK(scene.click(add.x + add.width / 2, add.y + add.height / 2));
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 3U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 3);
}

KRDBG_TEST(golden_new_project_wizard_project_page_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    open_golden_wizard(scene, root);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    const std::string folder_display =
        root.parent_path().filename().generic_string() + "/" +
        root.filename().generic_string();
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             folder_display + "/" + root.filename().generic_string() +
                 ".kr232proj");
    expect_golden("wizard-project.hash", scene.render_hash());
}

// The New Project card opens immediately, before any folder is chosen: the
// folder and name fields are empty and the project-file preview shows the
// placeholders until CHOOSE FOLDER fills them in.
KRDBG_TEST(golden_new_project_wizard_empty_project_page_matches_the_committed_hash) {
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    CHECK(scene.send_key(0, 'N'));
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_root().empty());
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             std::string("<folder>/<name>.kr232proj"));
    expect_golden("wizard-project-empty.hash", scene.render_hash());
}

// The Sources + Review page immediately after CHOOSE FOLDER: the folder was not
// scanned, so the page is empty and shows the no-sources-added / ADD FILES hint.
KRDBG_TEST(golden_new_project_wizard_empty_sources_page_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    open_golden_wizard(scene, root);
    click_wizard_next(scene);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_page_title(),
             std::string("SOURCES"));
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK_EQ(scene.surface->layout().wizard_source_count, 0);
    std::string hint;
    for (const krdbg::WizardTextRow& row :
         scene.surface->project_wizard_text_rows()) {
        hint += row.text;
        hint += ' ';
    }
    CHECK(hint.find("no sources added") != std::string::npos);
    CHECK(hint.find("ADD FILES") != std::string::npos);
    CHECK(hint.find("no supported source files found") == std::string::npos);
    expect_golden("wizard-sources-empty.hash", scene.render_hash());
}

KRDBG_TEST(golden_new_project_wizard_sources_page_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    open_golden_wizard(scene, root);
    click_wizard_next(scene);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_page_title(),
             std::string("SOURCES"));
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    golden_wizard_add_sources(scene, root);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 3U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 3);
    expect_golden("wizard-sources.hash", scene.render_hash());
}

// The validation banner: no sources selected, CREATE refused and the field error
// printed above the footer instead of leaving the wizard.
KRDBG_TEST(golden_new_project_wizard_validation_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    open_golden_wizard(scene, root);
    click_wizard_next(scene);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    golden_wizard_add_sources(scene, root);
    for (int index = 0; index < 3; ++index) {
        const krdbg::Rect row =
            scene.surface->layout().wizard_source_rows[
                static_cast<std::size_t>(index)];
        CHECK(scene.click(row.x + row.width / 2, row.y + row.height / 2));
    }
    click_wizard_next(scene);  // CREATE
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_error().find("source") !=
          std::string::npos);
    expect_golden("wizard-validation.hash", scene.render_hash());
}

// ---------------------------------------------------------------------------
// Project workflow editor (docs/project-workflow-implementation.md §7, task-220).
// The editor shows the root as its last two path components and build artifact
// paths project-relative, so these hashes are independent of the checkout
// location; per-platform values still differ by font rasterization as every
// other golden does.
// ---------------------------------------------------------------------------

namespace {

struct GoldenEditorFixture {
    std::filesystem::path root;
    krdbg::project::Project project;
    krdbg::project::ProjectLocation location;
};

GoldenEditorFixture golden_editor_fixture(bool kernel, bool external) {
    GoldenEditorFixture fixture;
    fixture.root = golden_project_dir("krdbg-editor-golden");
    golden_write(fixture.root, "main.cpp", "int main() { return 0; }\n");
    golden_write(fixture.root, "lib/util.c", "int util(void) { return 0; }\n");
    golden_write(fixture.root, "objects/trace.kro", "object\n");
    const krdbg::TargetCatalog catalog =
        krdbg::test::default_test_catalog("kr232");
    fixture.project.target = "kr232";
    fixture.project.name = "editor-project";
    fixture.project.description = "golden project workflow editor";
    fixture.project.sources = {"main.cpp", "lib/util.c"};
    fixture.project.optimization = "-O2";
    fixture.project.listings = false;
    krdbg::project::apply_catalog_defaults(fixture.project, catalog);
    if (kernel) {
        fixture.project.selections.set_single("kernel", "minimal");
    }
    if (external) {
        krdbg::project::ExternalBuild build;
        build.command = {"cmake", "-DKRC=<krc>", "-P", "build.cmake"};
        build.image = "out/external.kr32";
        fixture.project.build = build;
    }
    fixture.location.root =
        krdbg::project::canonical_project_root(fixture.root.generic_string());
    fixture.location.file = krdbg::project::resolve_project_file(
        fixture.location.root, fixture.project.name, fixture.project.target);
    krdbg::project::Diagnostics diagnostics;
    CHECK(krdbg::project::save_project_file(fixture.location.file,
                                            fixture.project, catalog,
                                            diagnostics));
    return fixture;
}

void open_golden_editor(krdbg::test::TestScene& scene,
                        const GoldenEditorFixture& fixture) {
    scene.host.opened_project = fixture.project;
    scene.host.opened_location = fixture.location;
    scene.host.project_open_project = fixture.project;
    scene.host.project_open_location = fixture.location;
    scene.surface->resize(scene.surface->width(), scene.surface->height());
    const krdbg::Rect project = scene.surface->layout().toolbar_project;
    CHECK(!project.empty());
    CHECK(scene.click(project.x + project.width / 2,
                      project.y + project.height / 2));
    CHECK(scene.surface->project_editor_visible());
}

void click_golden_anchor(krdbg::test::TestScene& scene, int section) {
    const krdbg::Rect rect =
        scene.surface->layout().project_editor_anchors[
            static_cast<std::size_t>(section)];
    CHECK(!rect.empty());
    CHECK(scene.click(rect.x + rect.width / 2, rect.y + rect.height / 2));
    CHECK_EQ(scene.surface->project_editor_section(), section);
}

} // namespace

KRDBG_TEST(golden_project_editor_project_card_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    CHECK_EQ(scene.surface->project_editor_section(), 0);
    expect_golden("project-editor-project.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_sources_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 1);
    expect_golden("project-editor-sources.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_runtime_libraries_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 2);
    expect_golden("project-editor-libraries.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_boot_build_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(true, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 3);
    expect_golden("project-editor-boot-build.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_build_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    const krdbg::Rect build = scene.surface->layout().project_editor_build;
    CHECK(!build.empty());
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(scene.surface->project_editor_build_status().find("succeeded") !=
          std::string::npos);
    // A successful BUILD auto-scrolls the editor to the Memory Map; jump back to
    // the BUILD anchor to capture the Build card's success/status/log frame.
    CHECK(!scene.surface->layout().project_editor_map_panel.empty());
    click_golden_anchor(scene, 4);
    expect_golden("project-editor-build.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_memory_map_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    const krdbg::Rect build = scene.surface->layout().project_editor_build;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(scene.surface->project_editor_map_visible());
    // The successful build has already auto-scrolled to the Build card's
    // MEMORY MAP panel; End is idempotent at the clamped bottom. This is the
    // frame the approved mockup (05) describes.
    CHECK(scene.send_key(krdbg::platform::key::End));
    CHECK(!scene.surface->layout().project_editor_map_panel.empty());
    expect_golden("project-editor-memory-map.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_full_map_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    const krdbg::Rect build = scene.surface->layout().project_editor_build;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(scene.send_key(krdbg::platform::key::End));
    const krdbg::Rect open = scene.surface->layout().project_editor_open_map;
    CHECK(!open.empty());
    CHECK(scene.click(open.x + open.width / 2, open.y + open.height / 2));
    CHECK(scene.surface->project_editor_full_map_visible());
    expect_golden("project-editor-full-map.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_build_log_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "link failed";
    scene.host.next_build_log =
        "krc: main.cpp:2: error: unknown identifier 'value'\n"
        "krld: unresolved symbol _start\n";
    const krdbg::Rect build = scene.surface->layout().project_editor_build;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(!scene.surface->project_editor_build_log_visible());
    const krdbg::Rect log = scene.surface->layout().project_editor_log_button;
    CHECK(!log.empty());
    CHECK(scene.click(log.x + log.width / 2, log.y + log.height / 2));
    CHECK(scene.surface->project_editor_build_log_visible());
    expect_golden("project-editor-log.hash", scene.render_hash());
}

// The editor reopened after a failed build still shows the Build card's result
// rows and keeps the complete log one LOG click away: the last build's history
// survives the return to the debugger instead of being lost with the modal.
KRDBG_TEST(golden_project_editor_retained_error_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "link failed";
    scene.host.next_build_log =
        "krc: main.cpp:2: error: unknown identifier 'value'\n"
        "krld: unresolved symbol _start\n";
    const krdbg::Rect build = scene.surface->layout().project_editor_build;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    const krdbg::Rect back = scene.surface->layout().project_editor_return;
    CHECK(scene.click(back.x + back.width / 2, back.y + back.height / 2));
    CHECK(!scene.surface->project_editor_visible());
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    CHECK(scene.surface->project_editor_build_status().find("build failed") !=
          std::string::npos);
    CHECK(!scene.surface->layout().project_editor_log_button.empty());
    expect_golden("project-editor-retained.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_dirty_confirm_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, false);
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, fixture);
    const krdbg::Rect name = scene.surface->layout().project_editor_name;
    CHECK(scene.click(name.x + name.width / 2, name.y + name.height / 2));
    CHECK(scene.send_key(0, 'x'));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_dirty());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(scene.surface->project_editor_confirm_visible());
    expect_golden("project-editor-confirm.hash", scene.render_hash());
}

// The Build card's external-command confirmation card: the expanded argv is
// shown before anything runs. The fake host answers the query with fixed argv
// strings, so the hash does not depend on an installed toolchain.
KRDBG_TEST(golden_project_editor_external_confirm_matches_the_committed_hash) {
    const GoldenEditorFixture fixture = golden_editor_fixture(false, true);
    krdbg::test::TestScene scene(true);
    scene.host.external_available = true;
    scene.host.external_argv = {"cmake", "-DKRC=/opt/krc/bin/krc", "-P",
                                "build.cmake"};
    scene.host.external_image = "out/external.kr32";
    open_golden_editor(scene, fixture);
    click_golden_anchor(scene, 4);
    CHECK(scene.surface->project_editor_external_command() ==
          std::vector<std::string>({"cmake", "-DKRC=/opt/krc/bin/krc", "-P",
                                    "build.cmake"}));
    const krdbg::Rect external = scene.surface->layout().project_editor_external;
    CHECK(!external.empty());
    CHECK(scene.click(external.x + external.width / 2,
                      external.y + external.height / 2));
    CHECK(scene.surface->project_editor_external_confirm_visible());
    expect_golden("project-editor-external.hash", scene.render_hash());
}

// The LOAD/OPEN external-project confirmation card (Phase 4A): the same expanded
// argv is shown before LOAD runs anything. The waiting request comes from the
// fake host with fixed strings, so the hash does not depend on the checkout or an
// installed toolchain.
KRDBG_TEST(golden_load_external_confirm_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    krdbg::ProjectLoadConfirmation request;
    request.pending = true;
    request.name = "external-project";
    request.target = "kr32";
    request.command.available = true;
    request.command.confirmed = false;
    request.command.argv = {"cmake", "-DKRC=/opt/krc/bin/krc", "-P",
                            "build.cmake"};
    request.command.image = "out/external.kr32";
    scene.host.next_project_load = request;
    const krdbg::Rect load = scene.surface->layout().toolbar_load;
    CHECK(scene.click(load.x + load.width / 2, load.y + load.height / 2));
    CHECK(scene.surface->project_load_confirm_visible());
    CHECK(scene.surface->project_load_confirm_command() ==
          std::vector<std::string>({"cmake", "-DKRC=/opt/krc/bin/krc", "-P",
                                    "build.cmake"}));
    expect_golden("load-external-confirm.hash", scene.render_hash());
}
