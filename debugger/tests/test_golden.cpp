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
  "format": "krproj",
  "version": 1,
  "name": "alpha-project",
  "sources": ["main.cpp"],
  "targets": {"kr32": {}, "kr232": {}}
})json";

// The wizard's fixed golden folder: a tiny source tree with one file per page row
// the scan shows.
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

// The startup chooser with no history: the project section is offered, the
// PROJECTS list says there is nothing yet, and RECENT FILES is still the
// session's own list.
KRDBG_TEST(golden_chooser_empty_projects_matches_the_committed_hash) {
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    CHECK(scene.surface->chooser_visible());
    CHECK_EQ(scene.surface->layout().chooser_project_count, 0);
    expect_golden("chooser.hash", scene.render_hash());
}

// The startup chooser with recent project roots: one loadable project (name and
// enabled targets) and one unavailable folder, both drawn as PROJECTS rows.
KRDBG_TEST(golden_chooser_projects_matches_the_committed_hash) {
    const std::filesystem::path sample = golden_project_dir("krdbg-chooser-golden");
    const std::filesystem::path alpha = sample / "alpha";
    const std::filesystem::path beta = sample / "beta";
    std::error_code code;
    std::filesystem::create_directories(beta, code);
    golden_write(alpha, "project.krproj", kGoldenAlphaProject);

    krdbg::test::TestScene scene(false);
    scene.host.recent_roots = {alpha.generic_string(), beta.generic_string()};
    scene.surface->tick();
    CHECK_EQ(scene.surface->layout().chooser_project_count, 2);
    expect_golden("chooser-projects.hash", scene.render_hash());
}

// The wizard in sequence: PROJECT (folder/name/description), SOURCES (the scan
// with every supported unit selected), TARGETS (all three machines enabled and
// the review block that becomes project.krproj).
KRDBG_TEST(golden_new_project_wizard_project_page_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root.generic_string();
    scene.surface->tick();
    CHECK(scene.send_key(0, 'N'));
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    expect_golden("wizard-project.hash", scene.render_hash());
}

KRDBG_TEST(golden_new_project_wizard_sources_page_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root.generic_string();
    scene.surface->tick();
    CHECK(scene.send_key(0, 'N'));
    const krdbg::Rect next = scene.surface->layout().wizard_next;
    CHECK(scene.click(next.x + next.width / 2, next.y + next.height / 2));
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 3U);
    expect_golden("wizard-sources.hash", scene.render_hash());
}

KRDBG_TEST(golden_new_project_wizard_targets_page_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root.generic_string();
    scene.surface->tick();
    CHECK(scene.send_key(0, 'N'));
    const krdbg::Rect next = scene.surface->layout().wizard_next;
    CHECK(scene.click(next.x + next.width / 2, next.y + next.height / 2));
    CHECK(scene.click(next.x + next.width / 2, next.y + next.height / 2));
    CHECK_EQ(scene.surface->project_wizard_page(), 2);
    CHECK(scene.surface->project_wizard_target_enabled(0));
    CHECK(scene.surface->project_wizard_target_enabled(1));
    CHECK(scene.surface->project_wizard_target_enabled(2));
    expect_golden("wizard-targets.hash", scene.render_hash());
}

// The validation banner: no target selected, CREATE refused and the field error
// printed above the footer instead of leaving the wizard.
KRDBG_TEST(golden_new_project_wizard_validation_matches_the_committed_hash) {
    const std::filesystem::path root = golden_wizard_folder();
    krdbg::test::TestScene scene(false);
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root.generic_string();
    scene.surface->tick();
    CHECK(scene.send_key(0, 'N'));
    // Re-read the primary button between clicks: NEXT and CREATE are different
    // widths, so a rectangle captured on an earlier page can miss the button.
    const auto click_primary = [&scene]() {
        const krdbg::Rect next = scene.surface->layout().wizard_next;
        CHECK(scene.click(next.x + next.width / 2, next.y + next.height / 2));
    };
    click_primary();  // PROJECT -> SOURCES
    click_primary();  // SOURCES -> TARGETS
    for (int index = 0; index < 3; ++index) {
        const krdbg::Rect check =
            scene.surface->layout().wizard_target_checks[
                static_cast<std::size_t>(index)];
        CHECK(scene.click(check.x + check.width / 2, check.y + check.height / 2));
    }
    click_primary();  // CREATE
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_error().find("targets") !=
          std::string::npos);
    expect_golden("wizard-validation.hash", scene.render_hash());
}

// ---------------------------------------------------------------------------
// Project manager editor (Phase 3). The editor shows the root as its last two
// path components (like the chooser/wizard), so these hashes are independent of
// the checkout location; per-platform values still differ by font rasterization
// as every other golden does.
// ---------------------------------------------------------------------------

namespace {

constexpr std::string_view kGoldenEditorProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "editor-project",
  "description": "golden project manager editor",
  "sources": ["main.cpp", "lib/util.c"],
  "targets": {
    "kr32": {
      "runtime": ["rt/crt0.o", "rt/libc.o"],
      "libraries": ["lib/z.o", "lib/a.o"]
    },
    "kr232": {}
  }
})json";

// A project with an external build command for the confirmation golden. The fake
// host resolves the argv; the golden records the card that shows it without
// running anything.
constexpr std::string_view kGoldenExternalProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "external-project",
  "sources": ["main.cpp"],
  "targets": {"kr32": {}},
  "build": {
    "kind": "external",
    "command": ["cmake", "-DKRC=<krc>", "-P", "build.cmake"],
    "image": "out/external.kr32"
  }
})json";

std::filesystem::path golden_editor_folder() {
    const std::filesystem::path root =
        golden_project_dir("krdbg-editor-golden");
    golden_write(root, "project.krproj", kGoldenEditorProject);
    golden_write(root, "main.cpp", "int main() { return 0; }\n");
    golden_write(root, "lib/util.c", "int util(void) { return 0; }\n");
    return root;
}

std::filesystem::path golden_external_folder() {
    const std::filesystem::path root =
        golden_project_dir("krdbg-external-golden");
    golden_write(root, "project.krproj", kGoldenExternalProject);
    golden_write(root, "main.cpp", "int main() { return 0; }\n");
    return root;
}

// A project whose kr32 profile carries both kinds of source override, so the
// TARGETS tab's source-override section draws additions, an exclusion and the
// derived effective set in one frame.
constexpr std::string_view kGoldenTargetSourcesProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "target-sources-project",
  "sources": ["main.cpp", "lib/util.c"],
  "targets": {
    "kr32": {
      "sources": {"add": ["extra.cpp"], "exclude": ["lib/util.c"]}
    },
    "kr232": {}
  }
})json";

std::filesystem::path golden_target_sources_folder() {
    const std::filesystem::path root =
        golden_project_dir("krdbg-target-sources-golden");
    golden_write(root, "project.krproj", kGoldenTargetSourcesProject);
    golden_write(root, "main.cpp", "int main() { return 0; }\n");
    golden_write(root, "lib/util.c", "int util(void) { return 0; }\n");
    golden_write(root, "extra.cpp", "int extra(void) { return 0; }\n");
    return root;
}

// Attaches the folder's project to the fake host and opens the editor through the
// loaded surface's PROJECT toolbar entry.
void open_golden_editor(krdbg::test::TestScene& scene,
                        const std::filesystem::path& root) {
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(root.generic_string());
    CHECK(loaded.ok);
    scene.host.opened_project = loaded.project;
    scene.host.opened_location = loaded.location;
    scene.surface->resize(scene.surface->width(), scene.surface->height());
    const krdbg::Rect project = scene.surface->layout().toolbar_project;
    CHECK(!project.empty());
    CHECK(scene.click(project.x + project.width / 2,
                      project.y + project.height / 2));
    CHECK(scene.surface->project_editor_visible());
}

void click_golden_editor_tab(krdbg::test::TestScene& scene, int tab) {
    const krdbg::Rect rect =
        scene.surface->layout().project_editor_tabs[static_cast<std::size_t>(tab)];
    CHECK(scene.click(rect.x + rect.width / 2, rect.y + rect.height / 2));
}

void click_golden_editor_row(krdbg::test::TestScene& scene, int row) {
    CHECK(row < scene.surface->layout().project_editor_row_count);
    const krdbg::Rect rect = scene.surface->layout().project_editor_rows[
        static_cast<std::size_t>(row)];
    CHECK(scene.click(rect.x + rect.width / 2, rect.y + rect.height / 2));
}

} // namespace

KRDBG_TEST(golden_project_editor_general_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    CHECK_EQ(scene.surface->project_editor_tab(), 0);
    expect_golden("project-editor-general.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_sources_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 1);
    CHECK_EQ(scene.surface->project_editor_tab(), 1);
    expect_golden("project-editor-sources.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_targets_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 2);
    CHECK_EQ(scene.surface->project_editor_tab(), 2);
    expect_golden("project-editor-targets.hash", scene.render_hash());
}

// The TARGETS tab's per-target source-override section: an addition, an
// exclusion and the effective set the project build derives. The section is
// part of the TARGETS frame, so the hash above also covers its chrome.
KRDBG_TEST(golden_project_editor_target_sources_matches_the_committed_hash) {
    const std::filesystem::path root = golden_target_sources_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 2);
    CHECK_EQ(scene.surface->project_editor_tab(), 2);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ extra.cpp", "- lib/util.c", "= main.cpp",
               "= extra.cpp   (target addition)"}));
    expect_golden("project-editor-target-sources.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_libraries_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_tab(), 3);
    expect_golden("project-editor-libraries.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_build_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 4);
    const krdbg::Rect build = scene.surface->layout().project_editor_build_all;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 2 ok, 0 failed; loaded "
                         ".krdbg/build/kr32/debug/editor-project.kr32"));
    expect_golden("project-editor-build.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_build_log_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "link failed";
    scene.host.next_build_log =
        "krc: main.cpp:2: error: unknown identifier 'value'\n"
        "krld: unresolved symbol _start\n";
    const krdbg::Rect build = scene.surface->layout().project_editor_build_all;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(scene.surface->project_editor_build_log_visible());
    expect_golden("project-editor-log.hash", scene.render_hash());
}

// The single-source BUILD ERROR popup: the complete compiler/linker output of a
// failed BUILD is word-wrapped in a read-only card. The fake host returns a fixed
// multi-line text, so the hash does not depend on an installed toolchain.
KRDBG_TEST(golden_build_error_popup_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    scene.host.reload_ok = false;
    scene.host.reload_error =
        "krc failed\n"
        "krc: main.cpp:3:5: error: unknown identifier 'value'\n"
        "    value = 1;\n"
        "    ^\n"
        "note: declare 'value' before use\n"
        "krld: unresolved symbol _start\n";
    const krdbg::Rect build = scene.surface->layout().toolbar_build;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(scene.surface->build_error_visible());
    expect_golden("build-error.hash", scene.render_hash());
}

// The same read-only card used by Settings APPLY & RELOAD: a failed rebuild opens
// the complete compiler/linker text over the still-open settings dialog (whose
// changed settings stay editable). The fake host returns a fixed text, so the
// hash does not depend on an installed toolchain.
KRDBG_TEST(golden_settings_error_popup_matches_the_committed_hash) {
    krdbg::test::TestScene scene(true);
    scene.host.schema = demo_settings_schema();
    scene.host.values = demo_settings_values();
    scene.host.reload_ok = false;
    scene.host.reload_error =
        "krc failed\n"
        "krc: main.cpp:3:5: error: unknown identifier 'value'\n"
        "    value = 1;\n"
        "    ^\n"
        "krld: unresolved symbol _start\n";
    const krdbg::Rect gear = scene.surface->layout().toolbar_gear;
    CHECK(scene.click(gear.x + gear.width / 2, gear.y + gear.height / 2));
    CHECK(scene.surface->settings_open());
    const krdbg::Rect reload = scene.surface->layout().settings_apply_reload;
    CHECK(scene.click(reload.x + reload.width / 2,
                      reload.y + reload.height / 2));
    CHECK(scene.surface->settings_open());
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_heading(), std::string("BUILD ERROR"));
    expect_golden("settings-error.hash", scene.render_hash());
}

// The project editor reopened after a failed build still shows the Build tab's
// result rows and keeps the complete log one LOG click away: the last build's
// history survives DEBUG/CANCEL/close instead of being lost with the modal.
KRDBG_TEST(golden_project_editor_retained_error_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "link failed";
    scene.host.next_build_log =
        "krc: main.cpp:2: error: unknown identifier 'value'\n"
        "krld: unresolved symbol _start\n";
    const krdbg::Rect build = scene.surface->layout().project_editor_build_all;
    CHECK(scene.click(build.x + build.width / 2, build.y + build.height / 2));
    CHECK(scene.surface->project_editor_build_log_visible());
    const krdbg::Rect close_log = scene.surface->layout().project_editor_log_close;
    CHECK(scene.click(close_log.x + close_log.width / 2,
                      close_log.y + close_log.height / 2));
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 4);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 0 ok, 2 failed"));
    CHECK(!scene.surface->layout().project_editor_log_button.empty());
    expect_golden("project-editor-retained.hash", scene.render_hash());
}

KRDBG_TEST(golden_project_editor_dirty_confirm_matches_the_committed_hash) {
    const std::filesystem::path root = golden_editor_folder();
    krdbg::test::TestScene scene(true);
    open_golden_editor(scene, root);
    click_golden_editor_row(scene, 0);  // the name field
    CHECK(scene.send_key(0, 'x'));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_dirty());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(scene.surface->project_editor_confirm_visible());
    expect_golden("project-editor-confirm.hash", scene.render_hash());
}

// The Build tab's external-command confirmation card (Phase 4A): the expanded
// argv is shown before anything runs. The fake host answers the query with fixed
// argv strings, so the hash does not depend on an installed toolchain.
KRDBG_TEST(golden_project_editor_external_confirm_matches_the_committed_hash) {
    const std::filesystem::path root = golden_external_folder();
    krdbg::test::TestScene scene(true);
    scene.host.external_available = true;
    scene.host.external_argv = {"cmake", "-DKRC=/opt/krc/bin/krc", "-P",
                                "build.cmake"};
    scene.host.external_image = "out/external.kr32";
    open_golden_editor(scene, root);
    click_golden_editor_tab(scene, 4);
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
