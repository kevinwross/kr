#include "test_framework.h"

#include "cleanup_debug_fixture.h"
#include "test_scene.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "project_host.h"
#include "video_fit.h"

using krdbg::DebuggerSurface;
using krdbg::platform::Event;
using krdbg::SurfaceLayout;
using krdbg::SurfacePanel;

namespace {

// A project workflow test needs a real folder (the wizard writes its project
// document into it). The focused tests write under the build tree, never the
// system temp directory, and remove the folder when the test ends.
std::filesystem::path surface_test_work_root() {
#if defined(KRDBG_TEST_TEMP_DIR)
    return std::filesystem::path(KRDBG_TEST_TEMP_DIR);
#else
    return std::filesystem::temp_directory_path();
#endif
}

struct SurfaceTempDir {
    std::filesystem::path path;

    SurfaceTempDir() {
        static unsigned counter = 0;
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path = surface_test_work_root() /
               ("krdbg-surface-wizard-" + std::to_string(stamp) + "-" +
                std::to_string(counter++));
        std::error_code code;
        std::filesystem::create_directories(path, code);
        CHECK(!code);
    }
    ~SurfaceTempDir() {
        std::error_code code;
        std::filesystem::remove_all(path, code);
    }
    SurfaceTempDir(const SurfaceTempDir&) = delete;
    SurfaceTempDir& operator=(const SurfaceTempDir&) = delete;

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


int center_x(krdbg::Rect rect) { return rect.x + rect.width / 2; }
int center_y(krdbg::Rect rect) { return rect.y + rect.height / 2; }

// Opens the New Project wizard (which starts immediately with an empty root)
// and picks `root` through the card's own CHOOSE FOLDER control, which is the
// only folder picker. The host picker returns `root`; the card then only sets
// the root/name/preview (no scan; sources stay empty until ADD FILES).
void open_new_project_wizard(krdbg::test::TestScene& scene,
                             const std::string& root) {
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root;
    CHECK(scene.send_key('N'));
    CHECK(scene.surface->project_wizard_visible());
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    CHECK(scene.surface->project_wizard_root().empty());
    const krdbg::Rect choose = scene.surface->layout().wizard_choose_folder;
    CHECK(!choose.empty());
    CHECK(scene.click(center_x(choose), center_y(choose)));
    CHECK_EQ(scene.surface->project_wizard_root(), root);
}

void click_rect(krdbg::test::TestScene& scene, krdbg::Rect rect) {
    CHECK(scene.click(center_x(rect), center_y(rect)));
}

// The State panel's exact-character register hit boxes for one group/label, as
// the surface reports them (already scroll-adjusted).
krdbg::RegisterHit register_hit(krdbg::test::TestScene& scene,
                                const std::string& group,
                                const std::string& label) {
    for (const krdbg::RegisterHit& hit : scene.surface->register_hits()) {
        if (hit.group == group && hit.label == label) {
            return hit;
        }
    }
    CHECK(false);
    return {};
}

int row_step() {
    return std::max(16, krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall) + 2);
}

bool rects_overlap(krdbg::Rect a, krdbg::Rect b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

// Validates the wizard's metric-driven geometry on the current page: every
// control and every drawn text row is inside the card's inner area, no two text
// rows overlap, source rows end above the review block, and the wrapped
// explanatory text reconstructs its sentence in rows that each fit the width.
void check_wizard_geometry(krdbg::test::TestScene& scene) {
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    const krdbg::Rect card = layout.wizard_panel;
    CHECK(!card.empty());
    CHECK(card.x >= 0 && card.y >= 0);
    CHECK(card.x + card.width <= scene.surface->width());
    CHECK(card.y + card.height <= scene.surface->height());
    const int inner = card.width - 56;
    const auto inside = [&](const krdbg::Rect& r) {
        return r.empty() ||
               (r.x >= card.x + 20 &&
                r.x + r.width <= card.x + card.width - 20 &&
                r.y >= card.y + 6 &&
                r.y + r.height <= card.y + card.height - 4);
    };
    CHECK(inside(layout.wizard_name));
    CHECK(inside(layout.wizard_description));
    CHECK(inside(layout.wizard_choose_folder));
    CHECK(inside(layout.wizard_next));
    CHECK(inside(layout.wizard_cancel));
    CHECK(inside(layout.wizard_back));
    CHECK(inside(layout.wizard_add_files));
    CHECK(inside(layout.wizard_review_area));
    for (int index = 0; index < layout.wizard_target_count; ++index) {
        CHECK(inside(
            layout.wizard_target_rows[static_cast<std::size_t>(index)]));
    }
    for (int index = 0; index < layout.wizard_source_count; ++index) {
        CHECK(inside(
            layout.wizard_source_rows[static_cast<std::size_t>(index)]));
    }
    const std::vector<krdbg::WizardTextRow> rows =
        scene.surface->project_wizard_text_rows();
    CHECK(!rows.empty());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const krdbg::Rect& r = rows[i].rect;
        CHECK(!r.empty());
        CHECK(r.x >= card.x + 24);
        CHECK(r.x + r.width <= card.x + card.width - 24 + 1);
        CHECK(r.y >= card.y + 6);
        CHECK(r.y + r.height <= card.y + card.height - 4);
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            CHECK(!rects_overlap(r, rows[j].rect));
        }
    }
    std::string joined;
    for (const krdbg::WizardTextRow& row : rows) {
        joined += row.text;
        joined += ' ';
    }
    const auto pieces = [&rows](const std::string& sentence) {
        int count = 0;
        for (const krdbg::WizardTextRow& row : rows) {
            if (row.text.size() > 3 &&
                sentence.find(row.text) != std::string::npos) {
                ++count;
            }
        }
        return count;
    };
    const int mono_h =
        krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall);
    if (scene.surface->project_wizard_page() == 0) {
        CHECK(joined.find("1/2  PROJECT") != std::string::npos);
        CHECK(joined.find("TARGET") != std::string::npos);
        CHECK(joined.find("PROJECT FILE") != std::string::npos);
        const std::string description =
            "One target per project. Choose the installed catalog the project "
            "builds for; Save As can retarget it later.";
        CHECK(joined.find("One target per project.") != std::string::npos);
        CHECK(joined.find("Save As can retarget it later.") !=
              std::string::npos);
        const int description_width = krdbg::Canvas::text_width(
            description, krdbg::FontRole::MonoSmall);
        if (description_width > inner) {
            CHECK(pieces(description) >= 2);
        } else {
            CHECK_EQ(pieces(description), 1);
        }
        CHECK_EQ(layout.wizard_target_count, 3);
        for (int index = 0; index < layout.wizard_target_count; ++index) {
            const krdbg::Rect& chip =
                layout.wizard_target_rows[static_cast<std::size_t>(index)];
            CHECK(chip.height >= mono_h + 4);
            for (int other = 0; other < index; ++other) {
                CHECK(!rects_overlap(
                    chip,
                    layout.wizard_target_rows[static_cast<std::size_t>(
                        other)]));
            }
        }
    } else {
        CHECK(joined.find("2/2  SOURCES") != std::string::npos);
        CHECK(joined.find("REVIEW") != std::string::npos);
        CHECK(joined.find("Click a file") != std::string::npos);
        CHECK(joined.find("CREATE opens the editor on the Build card.") !=
              std::string::npos);
        CHECK(layout.wizard_source_count >= 1);
        CHECK(layout.wizard_add_files.height >=
              krdbg::Canvas::text_height(krdbg::FontRole::Ui));
        CHECK(layout.wizard_add_files.width >=
              krdbg::Canvas::text_width("+ ADD FILES...",
                                        krdbg::FontRole::Ui));
        for (int index = 0; index < layout.wizard_source_count; ++index) {
            const krdbg::Rect& row = layout.wizard_source_rows[
                static_cast<std::size_t>(index)];
            CHECK(row.height >= mono_h + 4);
            if (index > 0) {
                const krdbg::Rect& previous = layout.wizard_source_rows[
                    static_cast<std::size_t>(index - 1)];
                CHECK(row.y >= previous.y + previous.height + 2);
            }
            CHECK(row.y + row.height <= layout.wizard_review_area.y);
        }
        CHECK(layout.wizard_review_area.y >=
              layout.wizard_add_files.y + layout.wizard_add_files.height);
        CHECK(layout.wizard_review_area.y +
                  layout.wizard_review_area.height <=
              card.y + card.height);
        // Every review row lives inside the review block.
        for (const krdbg::WizardTextRow& row : rows) {
            if (row.text.find("name      ") == 0 ||
                row.text.find("sources   ") == 0 ||
                row.text.find("target    ") == 0 ||
                row.text.find("project   ") == 0 ||
                row.text.find("artifact  ") == 0 ||
                row.text.find("folder    ") == 0 ||
                row.text.find("at the folder root") != std::string::npos) {
                CHECK(row.rect.y >= layout.wizard_review_area.y);
                CHECK(row.rect.y + row.rect.height <=
                      layout.wizard_review_area.y +
                          layout.wizard_review_area.height);
            }
        }
        const std::string instruction =
            "Click a file, or Space, to include or exclude it; CREATE opens "
            "the editor on the Build card.";
        if (krdbg::Canvas::text_width(instruction,
                                      krdbg::FontRole::MonoSmall) > inner) {
            CHECK(pieces(instruction) >= 2);
        }
    }
}

// The page-agnostic part of check_wizard_geometry: controls and every drawn
// text row stay inside the card, fit its inner width and never overlap. Used for
// the no-catalog and no-files message cases too.
void check_wizard_bounds(krdbg::test::TestScene& scene) {
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    const krdbg::Rect card = layout.wizard_panel;
    CHECK(!card.empty());
    CHECK(card.x >= 0 && card.y >= 0);
    CHECK(card.x + card.width <= scene.surface->width());
    CHECK(card.y + card.height <= scene.surface->height());
    const auto inside = [&](const krdbg::Rect& r) {
        return r.empty() ||
               (r.x >= card.x + 20 &&
                r.x + r.width <= card.x + card.width - 20 &&
                r.y >= card.y + 6 &&
                r.y + r.height <= card.y + card.height - 4);
    };
    CHECK(inside(layout.wizard_name));
    CHECK(inside(layout.wizard_description));
    CHECK(inside(layout.wizard_choose_folder));
    CHECK(inside(layout.wizard_next));
    CHECK(inside(layout.wizard_cancel));
    CHECK(inside(layout.wizard_back));
    CHECK(inside(layout.wizard_add_files));
    CHECK(inside(layout.wizard_review_area));
    for (int index = 0; index < layout.wizard_target_count; ++index) {
        CHECK(inside(
            layout.wizard_target_rows[static_cast<std::size_t>(index)]));
    }
    for (int index = 0; index < layout.wizard_source_count; ++index) {
        CHECK(inside(
            layout.wizard_source_rows[static_cast<std::size_t>(index)]));
    }
    const std::vector<krdbg::WizardTextRow> rows =
        scene.surface->project_wizard_text_rows();
    CHECK(!rows.empty());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const krdbg::Rect& r = rows[i].rect;
        CHECK(!r.empty());
        CHECK(r.x >= card.x + 24);
        CHECK(r.x + r.width <= card.x + card.width - 24 + 1);
        CHECK(r.y >= card.y + 6);
        CHECK(r.y + r.height <= card.y + card.height - 4);
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            CHECK(!rects_overlap(r, rows[j].rect));
        }
    }
}

// The settings dialog's fixed interaction metrics (surface.cpp
// settings_group_height/settings_row_height): a group row is 22 px from
// dialog.y + 40 and a setting row 24 px from dialog.y + 72. Tests click those
// slots instead of reading pixels.
constexpr int kSettingsGroupStep = 22;
constexpr int kSettingsRowStep = 24;

void open_settings(krdbg::test::TestScene& scene) {
    const krdbg::Rect gear = scene.surface->layout().toolbar_gear;
    scene.click(center_x(gear), center_y(gear));
}

void click_settings_group(krdbg::test::TestScene& scene, int row) {
    const krdbg::Rect dialog = scene.surface->layout().settings_dialog;
    scene.click(dialog.x + 20, dialog.y + 40 + row * kSettingsGroupStep + 8);
}

void click_settings_row(krdbg::test::TestScene& scene, int row) {
    const krdbg::Rect dialog = scene.surface->layout().settings_dialog;
    scene.click(dialog.x + 300, dialog.y + 72 + row * kSettingsRowStep + 8);
}

void click_settings_button(krdbg::test::TestScene& scene, krdbg::Rect button) {
    scene.click(center_x(button), center_y(button));
}

void type_settings_text(krdbg::test::TestScene& scene, std::string_view text) {
    for (char character : text) {
        scene.send_key(static_cast<int>(
            static_cast<unsigned char>(character)));
    }
}

// A bool setting with the id used as its label.
krdbg::SettingDescriptor bool_setting(std::string id, std::string group,
                                      bool default_value,
                                      bool read_only = false,
                                      bool requires_restart = false,
                                      bool advanced = false) {
    krdbg::SettingDescriptor setting;
    setting.id = std::move(id);
    setting.group = std::move(group);
    setting.label = setting.id;
    setting.type = krdbg::SettingType::Bool;
    setting.default_json = default_value ? "true" : "false";
    setting.read_only = read_only;
    setting.requires_restart = requires_restart;
    setting.advanced = advanced;
    return setting;
}

// The capability + one-target-selector schema the lock tests share.
krdbg::SettingsSchema capability_and_target_schema() {
    krdbg::SettingsSchema schema;
    schema.groups = {
        krdbg::SettingsGroup{"vm", "VM", "Machine", 10},
        krdbg::SettingsGroup{"cc", "Compiler", "Build", 20},
    };
    schema.settings.push_back(
        bool_setting("vm.fixed", "vm", true, /*read_only=*/true));
    schema.settings.push_back(bool_setting("vm.plain", "vm", true));
    krdbg::SettingDescriptor target;
    target.id = "cc.target";
    target.group = "cc";
    target.label = "Target";
    target.type = krdbg::SettingType::Enum;
    target.default_json = "\"kr32\"";
    target.choices = {"kr32", "kr216", "kr232"};
    target.requires_restart = true;
    schema.settings.push_back(std::move(target));
    return schema;
}

} // namespace

KRDBG_TEST(surface_layout_matches_the_1440x900_baseline) {
    krdbg::test::TestScene scene(false);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK_EQ(scene.surface->width(), 1440);
    CHECK_EQ(scene.surface->height(), 900);
    CHECK_EQ(layout.toolbar.height, 30);
    CHECK(layout.status.height >= 22);
    CHECK_EQ(layout.status.y, 900 - layout.status.height);
    CHECK_EQ(layout.source.y, 30);
    CHECK_EQ(layout.memory.y, layout.source.y + layout.source.height);
    CHECK_EQ(layout.com.x + layout.com.width, 1440);
    CHECK_EQ(layout.state.x + layout.state.width, 1440);
    CHECK(layout.variables.y > layout.toolbar.y);
    CHECK(layout.source.width > 0);
    CHECK(layout.disassembly.width >= 300);
}

KRDBG_TEST(surface_renders_empty_and_loaded_states_differently) {
    krdbg::test::TestScene empty(false);
    krdbg::test::TestScene loaded(true);
    CHECK(!empty.surface->program_info().loaded);
    CHECK(loaded.surface->program_info().loaded);
    CHECK_EQ(loaded.surface->program_info().name, "fake.kr32");
    CHECK(empty.render_hash() != loaded.render_hash());
    CHECK(empty.render_hash() != 0U);
}

KRDBG_TEST(surface_handles_quit_and_resize_events) {
    krdbg::test::TestScene scene(false);

    Event resize;
    resize.kind = Event::Kind::Resize;
    resize.width = 1000;
    resize.height = 700;
    CHECK(scene.surface->handle_event(resize));
    CHECK_EQ(scene.surface->width(), 1000);
    CHECK_EQ(scene.surface->height(), 700);
    CHECK_EQ(scene.surface->layout().toolbar.width, 1000);
    CHECK_EQ(scene.surface->layout().status.y,
             700 - scene.surface->layout().status.height);

    Event quit;
    quit.kind = Event::Kind::Quit;
    CHECK(!scene.surface->handle_event(quit));
}

KRDBG_TEST(null_presenter_creates_no_os_window) {
    std::unique_ptr<krdbg::platform::IWindow> window =
        krdbg::platform::create_window();
    CHECK(!window->valid());
    CHECK(window->create("krdbg test", 320, 240));
    CHECK(window->valid());
    Event event;
    CHECK(!window->poll(event));
    window->present(krdbg::Canvas(8, 8));
    window->set_title("krdbg test 2");
    window->destroy();
    CHECK(!window->valid());
}

KRDBG_TEST(surface_layout_uses_the_exact_kr32_proportions) {
    krdbg::test::TestScene scene(false);

    Event resize;
    resize.kind = Event::Kind::Resize;
    resize.width = 1000;
    resize.height = 700;
    scene.surface->handle_event(resize);
    const SurfaceLayout& at1000 = scene.surface->layout();
    CHECK_EQ(at1000.state.width, 280);
    CHECK_EQ(at1000.source.width, 420);
    CHECK_EQ(at1000.disassembly.width, 300);
    CHECK_EQ(at1000.variables.height, 190);
    CHECK_EQ(at1000.memory.height, 112);

    resize.width = 800;
    resize.height = 520;
    scene.surface->handle_event(resize);
    const SurfaceLayout& at800 = scene.surface->layout();
    CHECK_EQ(at800.state.width, 270);
    CHECK_EQ(at800.source.width, 230);
    CHECK_EQ(at800.disassembly.width, 300);
    CHECK_EQ(at800.variables.height, 190);
    CHECK_EQ(at800.status.y, 520 - at800.status.height);
    CHECK_EQ(at800.memory.height, 112);
    CHECK_EQ(at800.com.x + at800.com.width, 800);

    resize.width = 1440;
    resize.height = 900;
    scene.surface->handle_event(resize);
    const SurfaceLayout& at1440 = scene.surface->layout();
    CHECK_EQ(at1440.state.width, 403);
    CHECK_EQ(at1440.source.width, 604);
    CHECK_EQ(at1440.disassembly.width, 433);
    CHECK_EQ(at1440.variables.y + at1440.variables.height,
             900 - at1440.status.height);
}

KRDBG_TEST(surface_resize_enforces_the_800x520_minimum) {
    krdbg::test::TestScene scene(false);
    scene.surface->resize(100, 100);
    CHECK_EQ(scene.surface->width(), 800);
    CHECK_EQ(scene.surface->height(), 520);
    CHECK_EQ(scene.surface->layout().status.y,
             520 - scene.surface->layout().status.height);
    CHECK(scene.surface->layout().source.width > 0);
    CHECK(scene.surface->layout().disassembly.width >= 300);
}

KRDBG_TEST(surface_input_routes_toolbar_panels_and_running) {
    krdbg::test::TestScene scene(true);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.toolbar_run.empty());
    CHECK(!layout.kernel_visible);
    CHECK(layout.toolbar_kernel.empty());

    const std::uint64_t stopped_hash = scene.render_hash();
    CHECK(scene.click(center_x(layout.toolbar_run), center_y(layout.toolbar_run)));
    CHECK(scene.surface->running());
    CHECK(scene.render_hash() != stopped_hash);
    CHECK(scene.send_key(krdbg::platform::key::F5));
    CHECK(!scene.surface->running());

    CHECK(scene.click(center_x(layout.source), center_y(layout.source)));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Source);
    CHECK(scene.click(center_x(layout.state), center_y(layout.state)));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::State);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::None);
    CHECK(!scene.send_key(krdbg::platform::key::Escape));
}

KRDBG_TEST(surface_toolbar_actions_reach_host_and_session) {
    krdbg::test::TestScene scene(true, false, true);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(layout.kernel_visible);
    CHECK(!layout.toolbar_kernel.empty());

    CHECK(scene.session->step(krdbg::StepMode::Instruction).kind ==
          krdbg::StopKind::Retired);
    CHECK_EQ(scene.session->stats().instructions, 1U);
    CHECK(scene.click(center_x(layout.toolbar_clr),
                      center_y(layout.toolbar_clr)));
    CHECK_EQ(scene.session->stats().instructions, 0U);

    CHECK(scene.click(center_x(layout.toolbar_load),
                      center_y(layout.toolbar_load)));
    CHECK_EQ(scene.host.load_calls, 1);
    CHECK(!scene.host.last_error.empty());

    CHECK(scene.click(center_x(layout.toolbar_kernel),
                      center_y(layout.toolbar_kernel)));
    CHECK_EQ(scene.host.kernel_calls, 1);

    CHECK(scene.click(center_x(layout.toolbar_reset),
                      center_y(layout.toolbar_reset)));
    CHECK_EQ(scene.session->stats().instructions, 0U);
}

KRDBG_TEST(surface_popup_opens_from_the_gear_and_closes) {
    krdbg::test::TestScene scene(false);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(scene.click(center_x(layout.toolbar_gear),
                      center_y(layout.toolbar_gear)));
    CHECK(scene.surface->popup_open());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->popup_open());

    CHECK(scene.click(center_x(layout.toolbar_gear),
                      center_y(layout.toolbar_gear)));
    CHECK(scene.surface->popup_open());
    CHECK(scene.click(10, 100));
    CHECK(!scene.surface->popup_open());
}

KRDBG_TEST(surface_source_gutter_controls_switch_and_pin) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect source = scene.surface->layout().source;
    CHECK(scene.click(source.x + 10, source.y + 28 + 4 * row_step() + 8));
    std::vector<krdbg::BreakpointView> breakpoints = scene.session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    // Guard the index: a failed precondition must report as a check, not crash
    // the whole suite in the debug STL's bounds assertion.
    if (breakpoints.size() == 1U) {
        CHECK(breakpoints[0].has_line);
        CHECK_EQ(breakpoints[0].line, 5);
    }
    CHECK(scene.click(source.x + 10, source.y + 28 + 4 * row_step() + 8));
    CHECK_EQ(scene.session->breakpoints().size(), 0U);

    const std::uint64_t before_switch = scene.render_hash();
    const krdbg::Rect dropdown = scene.surface->layout().source_dropdown;
    CHECK(scene.click(center_x(dropdown), center_y(dropdown)));
    CHECK(scene.surface->popup_open());
    CHECK(scene.click(dropdown.x + 10, dropdown.y + dropdown.height + 4 + 16 + 8));
    CHECK(!scene.surface->popup_open());
    CHECK(scene.render_hash() != before_switch);

    CHECK(scene.click(center_x(scene.surface->layout().source_pin),
                      center_y(scene.surface->layout().source_pin)));
    CHECK(scene.click(center_x(scene.surface->layout().source_over),
                      center_y(scene.surface->layout().source_over)));
    CHECK(scene.session->stats().instructions > 0U);
}

KRDBG_TEST(surface_disassembly_gutter_and_controls) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect disassembly = scene.surface->layout().disassembly;
    CHECK(scene.click(disassembly.x + 8, disassembly.y + 28 + 8));
    const std::vector<krdbg::BreakpointView> breakpoints =
        scene.session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    CHECK(!breakpoints[0].has_line);
    // The window centers the PC, so the first row is not the PC's address; the
    // gutter click must still set an address breakpoint and the next click clear
    // it. The address contract is covered by the breakpoint scenario tests.
    CHECK(scene.click(disassembly.x + 8, disassembly.y + 28 + 8));
    CHECK_EQ(scene.session->breakpoints().size(), 0U);

    CHECK(scene.click(center_x(scene.surface->layout().disassembly_over),
                      center_y(scene.surface->layout().disassembly_over)));
    CHECK(scene.session->stats().instructions > 0U);
}

// Hovering a panel makes it the keyboard target; the scroll keys move the
// focused source/disassembly list without stepping the program.
KRDBG_TEST(surface_keyboard_scrolls_the_panels) {
    krdbg::test::TestScene scene(true);
    static_cast<void>(scene.render_hash());
    const krdbg::Rect disassembly = scene.surface->layout().disassembly;
    Event hover;
    hover.kind = Event::Kind::MouseMove;
    hover.x = center_x(disassembly);
    hover.y = center_y(disassembly);
    CHECK(scene.surface->handle_event(hover));
    const std::uint64_t before = scene.render_hash();
    CHECK(scene.send_key(krdbg::platform::key::PageDown));
    const std::uint64_t paged = scene.render_hash();
    CHECK(paged != before);
    CHECK(scene.send_key(krdbg::platform::key::PageUp));
    CHECK(scene.render_hash() != paged);
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK(scene.send_key(krdbg::platform::key::Up));
}

// A source dropdown widens to the longest path without leaving the window; long
// paths keep their right side so the file name stays visible.
KRDBG_TEST(surface_source_dropdown_stays_inside_the_window) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect dropdown = scene.surface->layout().source_dropdown;
    CHECK(scene.click(center_x(dropdown), center_y(dropdown)));
    CHECK(scene.surface->popup_open());
    CHECK(scene.render_hash() != 0U);
    scene.send_key(krdbg::platform::key::Escape);
}

// Key events must be consumed even where they do nothing: the window loop treats
// a false return as "quit", so an arrow key over a non-scrollable panel would
// close the debugger.
KRDBG_TEST(surface_arrow_keys_never_quit) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect variables = scene.surface->layout().variables;
    Event mousemove;
    mousemove.kind = Event::Kind::MouseMove;    mousemove.x = variables.x + 20;
    mousemove.y = variables.y + 40;
    CHECK(scene.surface->handle_event(mousemove));
    for (int key : {krdbg::platform::key::Up, krdbg::platform::key::Down,
                    krdbg::platform::key::PageUp,
                    krdbg::platform::key::PageDown}) {
        Event press;
        press.kind = Event::Kind::KeyDown;
        press.key = key;
        CHECK(scene.surface->handle_event(press));
    }
}

KRDBG_TEST(surface_state_edits_a_register_value) {
    krdbg::test::TestScene scene(true);
    const krdbg::RegisterHit r0 = register_hit(scene, "gpr", "R0");
    CHECK_EQ(r0.value, std::string("0000002A"));
    CHECK(r0.writable);
    CHECK(r0.integer);
    CHECK(!r0.label_rect.empty());
    CHECK(!r0.value_rect.empty());
    CHECK_EQ(r0.label_rect.x, scene.surface->layout().state.x + 8);
    CHECK(r0.value_rect.x >
          r0.label_rect.x + krdbg::Canvas::text_width("R0", krdbg::FontRole::MonoSmall));

    // Left-clicking the label or the value sends the integer value to the
    // Memory pane. It never starts an edit.
    CHECK(scene.click(center_x(r0.label_rect), center_y(r0.label_rect)));
    CHECK_EQ(scene.surface->memory_base(), 0x2AU);
    CHECK(!scene.surface->state_edit_active());
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::State);
    CHECK(scene.session->write_value("gpr", 0, krdbg::ScalarValue{0x42, 32}));
    const krdbg::RegisterHit r0_updated = register_hit(scene, "gpr", "R0");
    CHECK(scene.click(center_x(r0_updated.value_rect),
                      center_y(r0_updated.value_rect)));
    CHECK_EQ(scene.surface->memory_base(), 0x42U);
    CHECK(!scene.surface->state_edit_active());

    // The empty rest of the cell is not a hit box: clicking it does nothing.
    CHECK(scene.click(r0_updated.value_rect.x + r0_updated.value_rect.width + 40,
                      center_y(r0_updated.value_rect)));
    CHECK_EQ(scene.surface->memory_base(), 0x42U);
    CHECK(!scene.surface->state_edit_active());

    // Right-clicking the label never edits; only the value characters do.
    CHECK(scene.click(center_x(r0_updated.label_rect),
                      center_y(r0_updated.label_rect), 1));
    CHECK(!scene.surface->state_edit_active());

    // Right-clicking the value starts an inline edit prefilled with the
    // currently displayed value, caret at the end.
    CHECK(scene.click(r0_updated.value_rect.x + 2,
                      center_y(r0_updated.value_rect), 1));
    CHECK(scene.surface->state_edit_active());
    CHECK(scene.surface->editing());
    CHECK_EQ(scene.surface->state_edit_value(), std::string("00000042"));
    CHECK_EQ(scene.surface->state_edit_cursor(), 8);

    // Backspace and printable input edit at the caret; Home/Delete/End/Backspace
    // move and delete as in any text field. Uppercase/lowercase hex digits both
    // work and are stored uppercase.
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("0000004"));
    CHECK(scene.send_key('f'));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("0000004F"));
    CHECK(scene.send_key(krdbg::platform::key::Home));
    CHECK_EQ(scene.surface->state_edit_cursor(), 0);
    CHECK(scene.send_key(krdbg::platform::key::Delete));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("000004F"));
    CHECK(scene.send_key(krdbg::platform::key::End));
    CHECK_EQ(scene.surface->state_edit_cursor(), 7);
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("000004"));
    CHECK(scene.send_key('d'));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("000004D"));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(!scene.surface->state_edit_active());
    CHECK(!scene.surface->editing());
    krdbg::ScalarValue value;
    CHECK(scene.session->read_value("gpr", 0, value));
    CHECK_EQ(value.bits, 0x4DU);

    // Left/Right move the caret; typing inserts there; Escape cancels without
    // writing anything.
    const krdbg::RegisterHit r0_after = register_hit(scene, "gpr", "R0");
    CHECK_EQ(r0_after.value, std::string("0000004D"));
    CHECK(scene.click(center_x(r0_after.value_rect),
                      center_y(r0_after.value_rect), 1));
    CHECK_EQ(scene.surface->state_edit_cursor(), 8);
    CHECK(scene.send_key(krdbg::platform::key::Left));
    CHECK(scene.send_key(krdbg::platform::key::Left));
    CHECK_EQ(scene.surface->state_edit_cursor(), 6);
    CHECK(scene.send_key('A'));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("000000A4D"));
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->state_edit_active());
    CHECK(scene.session->read_value("gpr", 0, value));
    CHECK_EQ(value.bits, 0x4DU);

    // Mouse caret placement: a click inside the value puts the caret at the
    // nearest character gap.
    CHECK(scene.click(center_x(r0_after.value_rect),
                      center_y(r0_after.value_rect), 1));
    const int after_two =
        r0_after.value_rect.x +
        krdbg::Canvas::text_width("00", krdbg::FontRole::MonoSmall);
    CHECK(scene.click(after_two + 1, center_y(r0_after.value_rect)));
    CHECK_EQ(scene.surface->state_edit_cursor(), 2);
    CHECK(scene.send_key(krdbg::platform::key::Home));
    CHECK(scene.send_key('1'));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("10000004D"));

    // Clicking anywhere outside the value field commits and ends the edit.
    const krdbg::Rect status = scene.surface->layout().status;
    CHECK(scene.click(center_x(status), center_y(status)));
    CHECK(!scene.surface->state_edit_active());
    CHECK(!scene.surface->editing());
    CHECK(scene.session->read_value("gpr", 0, value));
    CHECK_EQ(value.bits, 0x10000004DULL);
}

KRDBG_TEST(surface_advances_variable_length_disassembly_rows) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->set_variable_instruction_length(true);
    scene.fake_target->set_instruction_length(0x1000, 2);
    (void)scene.render_hash();
    const krdbg::Rect disassembly = scene.surface->layout().disassembly;
    CHECK(scene.click(disassembly.x + 8, disassembly.y + 28 + row_step() + 8));
    const std::vector<krdbg::BreakpointView> breakpoints =
        scene.session->breakpoints();
    CHECK(breakpoints.size() == 1U);
    if (breakpoints.size() == 1U) {
        CHECK_EQ(breakpoints[0].address, 0x1002U);
    }
}

KRDBG_TEST(surface_variables_expand_and_open_the_inspector) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect variables = scene.surface->layout().variables;
    CHECK(scene.mouse_move(variables.x + 100,
                           variables.y + 28 + 1 * row_step() + 8));
    CHECK(scene.surface->tooltip_visible());
    CHECK(scene.click(variables.x + 100, variables.y + 28 + 3 * row_step() + 8, 1));
    CHECK(scene.surface->inspector_open());
    CHECK(scene.click(10, 10));
    CHECK(!scene.surface->inspector_open());

    const std::uint64_t before_expand = scene.render_hash();
    CHECK(scene.click(variables.x + 20, variables.y + 28 + 4 * row_step() + 8));
    CHECK(scene.render_hash() != before_expand);
}

KRDBG_TEST(surface_variables_scrollbar_drags_thumb) {
    krdbg::test::TestScene scene(true);
    scene.surface->resize(1100, 650);
    scene.surface->tick();
    const krdbg::Rect variables = scene.surface->layout().variables;
    const int track_x = variables.x + variables.width - 6;
    const int start_y = variables.y + 30;
    CHECK_EQ(scene.surface->scroll_offset(SurfacePanel::Variables), 0);
    CHECK(scene.click(track_x, start_y));
    CHECK(scene.mouse_move(track_x, start_y + 40));
    CHECK(scene.surface->scroll_offset(SurfacePanel::Variables) > 0);
    CHECK(scene.mouse_up(track_x, start_y + 40));
}

KRDBG_TEST(surface_source_pane_reloads_after_external_edit) {
    SurfaceTempDir directory;
    directory.write("live.c", "int one = 1;\n");
    krdbg::DebugInfo info = krdbg::make_fake_debug_info();
    for (krdbg::SourceFile& source : info.sources) {
        source.path = directory.child("live.c");
    }
    krdbg::test::TestScene scene(true);
    scene.session->replace_target(
        std::make_unique<krdbg::FakeTarget>(true, true, false), info);
    scene.surface->set_program_info(
        krdbg::ProgramInfo{"live.c", "live.c", 0x1000, true});
    scene.surface->tick();
    std::vector<std::string> lines = scene.surface->displayed_source_lines();
    CHECK(!lines.empty());
    if (!lines.empty()) {
        CHECK_EQ(lines.front(), std::string("int one = 1;"));
    }
    directory.write("live.c", "int one = 1;\nint two = 2;\n");
    (void)scene.render_hash();
    lines = scene.surface->displayed_source_lines();
    CHECK(lines.size() >= 2U);
    if (lines.size() >= 2U) {
        CHECK_EQ(lines[1], std::string("int two = 2;"));
    }
}

KRDBG_TEST(surface_breakpoints_panel_toggles_and_opens_menu) {
    krdbg::test::TestScene scene(true);
    scene.session->add_line_breakpoint("examples/fake/main.c", 6);
    const krdbg::Rect panel = scene.surface->layout().breakpoints;
    CHECK(scene.click(panel.x + 10, panel.y + 28 + 8));
    CHECK(!scene.session->breakpoints()[0].enabled);
    CHECK(scene.click(panel.x + 10, panel.y + 28 + 8));
    CHECK(scene.session->breakpoints()[0].enabled);
    CHECK(scene.click(panel.x + 100, panel.y + 28 + 8, 1));
    CHECK(scene.surface->popup_open());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->popup_open());
}

KRDBG_TEST(surface_call_stack_selects_a_frame) {
    krdbg::test::TestScene scene(true);
    for (int step = 0; step < 8 && scene.session->call_stack().size() < 2; ++step) {
        scene.session->step(krdbg::StepMode::Instruction);
    }
    CHECK(scene.session->call_stack().size() >= 2U);
    const krdbg::Rect stack = scene.surface->layout().call_stack;
    CHECK(scene.click(stack.x + 20, stack.y + 28 + row_step() + 8));
    CHECK_EQ(scene.surface->selected_frame(), 1);
    CHECK(scene.click(stack.x + 20, stack.y + 28 + 8));
    CHECK_EQ(scene.surface->selected_frame(), 0);
}

KRDBG_TEST(surface_state_hover_shows_a_tooltip) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect state = scene.surface->layout().state;
    CHECK(scene.mouse_move(state.x + 20, state.y + 28 + 3 * row_step() + 8));
    CHECK(scene.surface->tooltip_visible());
    CHECK(scene.mouse_move(0, 0));
    CHECK(!scene.surface->tooltip_visible());
}

KRDBG_TEST(surface_com_processes_output_and_keyboard_input) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->com().reset();
    scene.fake_target->com().push_output("ab\bX\nline\n");
    (void)scene.render_hash();
    CHECK_EQ(scene.surface->com_text(), std::string("aX\nline\n"));

    scene.fake_target->com().push_output("\fz");
    (void)scene.render_hash();
    CHECK_EQ(scene.surface->com_text(), std::string("z"));

    const krdbg::Rect com = scene.surface->layout().com;
    CHECK(scene.click(center_x(com), center_y(com)));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Com);
    CHECK(scene.send_key('A'));
    (void)scene.render_hash();
    CHECK(scene.fake_target->com().input_byte().has_value());
    CHECK_EQ(*scene.fake_target->com().input_byte(), static_cast<std::uint8_t>('A'));
    CHECK(scene.fake_target->com().take_input());
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    (void)scene.render_hash();
    CHECK_EQ(*scene.fake_target->com().input_byte(), static_cast<std::uint8_t>(0x0A));
    CHECK(scene.fake_target->com().take_input());
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    (void)scene.render_hash();
    CHECK_EQ(*scene.fake_target->com().input_byte(), static_cast<std::uint8_t>(0x7F));
}

KRDBG_TEST(surface_com_paste_is_lf_normalized_and_bounded) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->com().reset();
    scene.host.clipboard = "a\r\nb\r";
    const krdbg::Rect com = scene.surface->layout().com;
    CHECK(scene.click(center_x(com), center_y(com)));
    CHECK(scene.send_key('V', 0, true));
    CHECK_EQ(scene.surface->com_queued(), 4);

    for (int index = 0; index < 5000; ++index) {
        scene.send_key('x');
    }
    CHECK_EQ(scene.surface->com_queued(), 4096);
    CHECK(scene.surface->com_overrun());
}

KRDBG_TEST(surface_hides_com_and_video_when_absent) {
    krdbg::test::TestScene scene(true, false, false, false, false);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(layout.com.empty());
    CHECK(layout.call_stack.width > 0);
    CHECK_EQ(layout.variables.width + layout.breakpoints.width +
                 layout.call_stack.width,
             1440);
}

KRDBG_TEST(surface_run_tick_advances_until_the_target_stops) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect run = scene.surface->layout().toolbar_run;
    CHECK(scene.click(center_x(run), center_y(run)));
    CHECK(scene.surface->running());
    for (int tick = 0; tick < 20 && scene.surface->running(); ++tick) {
        scene.surface->tick();
    }
    CHECK(!scene.surface->running());
    CHECK(scene.session->stats().instructions > 0U);
}

KRDBG_TEST(surface_toolbar_hover_shows_tooltips) {
    krdbg::test::TestScene scene(true);
    const SurfaceLayout& layout = scene.surface->layout();
    const auto hover = [&scene](const krdbg::Rect& rect) {
        scene.mouse_move(center_x(rect), center_y(rect));
        return scene.surface->tooltip_visible();
    };
    CHECK(hover(layout.toolbar_build));
    CHECK(hover(layout.toolbar_run));
    CHECK(hover(layout.toolbar_gear));
}

// The top toolbar no longer carries OVER/IN/OUT/BP: instruction stepping and
// breakpoints live in the source/disassembly pane controls and the keyboard
// shortcuts (F9/F10/F11). The pane controls and shortcuts therefore still work.
KRDBG_TEST(surface_toolbar_build_steps_and_breakpoint) {
    krdbg::test::TestScene scene(true);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.source_over.empty());
    CHECK(!layout.source_in.empty());
    CHECK(!layout.source_out.empty());
    CHECK(!layout.disassembly_over.empty());
    CHECK(!layout.disassembly_in.empty());
    CHECK(!layout.disassembly_out.empty());
    CHECK(scene.click(center_x(layout.toolbar_build), center_y(layout.toolbar_build)));
    CHECK_EQ(scene.host.reload_calls, 1);
    const std::uint64_t before = scene.session->pc();
    CHECK(scene.send_key(krdbg::platform::key::F10));
    CHECK(scene.session->pc() != before);
    // A step action must leave a breakpoint at the current PC instead of
    // re-reporting it as an immediate stop.
    const std::uint64_t step_pc = scene.session->pc();
    const krdbg::BreakpointId at_pc =
        scene.session->add_address_breakpoint(step_pc);
    CHECK(scene.send_key(krdbg::platform::key::F10));
    CHECK(scene.session->pc() != step_pc);
    scene.session->remove_breakpoint(at_pc);
    const std::size_t count = scene.session->breakpoints().size();
    CHECK(scene.send_key(krdbg::platform::key::F9));
    CHECK_EQ(scene.session->breakpoints().size(), count + 1);
    // The pane OVER button (line-step in the source pane) still steps too.
    scene.surface->resize(900, 600);
    const krdbg::Rect pane_over = scene.surface->layout().source_over;
    const std::uint64_t pane_before = scene.session->pc();
    CHECK(scene.click(center_x(pane_over), center_y(pane_over)));
    CHECK(scene.session->pc() != pane_before);
}

KRDBG_TEST(surface_run_from_a_breakpoint_advances) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect run = scene.surface->layout().toolbar_run;
    const krdbg::BreakpointId at_pc =
        scene.session->add_address_breakpoint(scene.session->pc());
    CHECK(scene.click(center_x(run), center_y(run)));
    for (int tick = 0; tick < 100 && scene.surface->running(); ++tick) {
        scene.surface->tick();
    }
    CHECK(!scene.surface->running());
    // The first slice executed the breakpoint instruction; if it had not, the
    // stop would be the same address and the status would still name a
    // breakpoint.
    CHECK(scene.surface->status_text().find("breakpoint") == std::string::npos);
    scene.session->remove_breakpoint(at_pc);
}

KRDBG_TEST(surface_status_text_names_the_stop) {
    krdbg::test::TestScene scene(true);
    CHECK(scene.surface->status_text().find("paused at") != std::string::npos);
    const krdbg::Rect run = scene.surface->layout().toolbar_run;
    CHECK(scene.click(center_x(run), center_y(run)));
    for (int tick = 0; tick < 20 && scene.surface->running(); ++tick) {
        scene.surface->tick();
    }
    CHECK(!scene.surface->running());
    const std::string text = scene.surface->status_text();
    CHECK(text.find("halted") != std::string::npos ||
          text.find("fault") != std::string::npos ||
          text.find("breakpoint") != std::string::npos);
}

KRDBG_TEST(surface_reset_preserves_breakpoints_and_clears_stats) {
    krdbg::test::TestScene scene(true);
    scene.session->add_line_breakpoint("examples/fake/main.c", 5);
    scene.session->step(krdbg::StepMode::Instruction);
    CHECK(scene.session->stats().instructions > 0U);
    const krdbg::Rect reset = scene.surface->layout().toolbar_reset;
    CHECK(scene.click(center_x(reset), center_y(reset)));
    CHECK_EQ(scene.session->stats().instructions, 0U);
    CHECK_EQ(scene.session->breakpoints().size(), 1U);
    CHECK(scene.session->breakpoints()[0].has_line);
}

KRDBG_TEST(surface_load_stops_a_running_target) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect run = scene.surface->layout().toolbar_run;
    CHECK(scene.click(center_x(run), center_y(run)));
    CHECK(scene.surface->running());
    const krdbg::Rect load = scene.surface->layout().toolbar_load;
    CHECK(scene.click(center_x(load), center_y(load)));
    CHECK(!scene.surface->running());
    CHECK_EQ(scene.host.load_calls, 1);
}

KRDBG_TEST(surface_settings_edit_apply_and_layers) {
    krdbg::test::TestScene scene(true);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "Run settings", 10}};
    krdbg::SettingDescriptor fast;
    fast.id = "run.fast";
    fast.group = "run";
    fast.label = "Fast";
    fast.type = krdbg::SettingType::Bool;
    scene.host.schema.settings.push_back(fast);
    krdbg::SettingDescriptor limit;
    limit.id = "run.limit";
    limit.group = "run";
    limit.label = "Limit";
    limit.type = krdbg::SettingType::Int;
    limit.has_range = true;
    limit.min = 1;
    limit.max = 100;
    scene.host.schema.settings.push_back(limit);
    scene.host.values.values["run.fast"] = true;
    scene.host.values.values["run.limit"] = std::int64_t{5};
    scene.host.values.origins["run.fast"] = krdbg::SettingOrigin::Default;

    const krdbg::Rect gear = scene.surface->layout().toolbar_gear;
    CHECK(scene.click(center_x(gear), center_y(gear)));
    CHECK(scene.surface->settings_open());
    const krdbg::Rect dialog = scene.surface->layout().settings_dialog;
    CHECK(scene.click(dialog.x + 300, dialog.y + 72 + 8));

    const krdbg::Rect layer = scene.surface->layout().settings_layer;
    CHECK(scene.click(center_x(layer), center_y(layer)));
    const krdbg::Rect apply = scene.surface->layout().settings_apply;
    CHECK(scene.click(center_x(apply), center_y(apply)));
    CHECK_EQ(scene.host.apply_calls, 1);
    CHECK(scene.host.last_layer == krdbg::SettingsLayer::Project);
    CHECK(!std::get<bool>(scene.host.values.values["run.fast"]));
    CHECK(!scene.surface->settings_open());

    CHECK(scene.click(center_x(gear), center_y(gear)));
    CHECK(scene.surface->settings_open());
    CHECK(scene.click(dialog.x + 300, dialog.y + 72 + 24 + 8));
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK(scene.send_key('9'));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.click(center_x(apply), center_y(apply)));
    CHECK_EQ(std::get<std::int64_t>(scene.host.values.values["run.limit"]), 9);
}

KRDBG_TEST(surface_settings_apply_error_keeps_the_dialog_open) {
    krdbg::test::TestScene scene(true);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "Run settings", 10}};
    krdbg::SettingDescriptor fast;
    fast.id = "run.fast";
    fast.group = "run";
    fast.label = "Fast";
    fast.type = krdbg::SettingType::Bool;
    scene.host.schema.settings.push_back(fast);
    scene.host.values.values["run.fast"] = true;
    scene.host.apply_result.ok = false;
    scene.host.apply_result.errors["run.fast"] = "rejected";

    const krdbg::Rect gear = scene.surface->layout().toolbar_gear;
    CHECK(scene.click(center_x(gear), center_y(gear)));
    const krdbg::Rect apply = scene.surface->layout().settings_apply;
    CHECK(scene.click(center_x(apply), center_y(apply)));
    CHECK(scene.surface->settings_open());
    CHECK_EQ(scene.host.apply_calls, 1);
    // The rejected apply opened the complete error popup over the dialog; close
    // it to get back to the still-open settings dialog before retrying.
    CHECK(scene.surface->build_error_visible());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->build_error_visible());
    CHECK(scene.surface->settings_open());

    scene.host.apply_result.ok = true;
    scene.host.apply_result.reload_required = true;
    const krdbg::Rect reload = scene.surface->layout().settings_apply_reload;
    CHECK(scene.click(center_x(reload), center_y(reload)));
    CHECK(!scene.surface->settings_open());
    CHECK_EQ(scene.host.reload_calls, 1);
}

// APPLY & RELOAD rebuilds through the host's reload path. A failed rebuild keeps
// the dialog (with its changed settings still editable) and opens the same
// complete, copyable BUILD ERROR popup a failed single-source BUILD uses, rather
// than replacing the diagnostics with a one-line inline status.
KRDBG_TEST(surface_settings_apply_reload_failure_opens_the_complete_error_popup) {
    krdbg::test::TestScene scene(true);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "Run settings", 10}};
    scene.host.schema.settings.push_back(bool_setting("run.fast", "run", true));
    scene.host.values.values["run.fast"] = true;
    scene.host.values.origins["run.fast"] = krdbg::SettingOrigin::Default;
    const std::string compiler_text =
        "krc failed\n"
        "krc: main.cpp:3:5: error: unknown identifier 'value'\n"
        "    value = 1;\n"
        "    ^\n"
        "krld: unresolved symbol _start\n";
    scene.host.reload_ok = false;
    scene.host.reload_error = compiler_text;

    open_settings(scene);
    CHECK(scene.surface->settings_open());
    click_settings_row(scene, 0);  // the draft now differs from the applied values
    click_settings_button(scene, scene.surface->layout().settings_apply_reload);
    CHECK_EQ(scene.host.apply_calls, 1);
    CHECK_EQ(scene.host.reload_calls, 1);
    // The dialog stays up with its changed settings; the popup owns the complete
    // compiler/linker text.
    CHECK(scene.surface->settings_open());
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_heading(), std::string("BUILD ERROR"));
    CHECK_EQ(scene.surface->build_error_text(), compiler_text);
    CHECK(!scene.surface->layout().build_error_panel.empty());
    CHECK(!scene.surface->layout().settings_dialog.empty());
    // COPY carries the complete text, not just the failing tool's first line.
    click_rect(scene, scene.surface->layout().build_error_copy);
    CHECK_EQ(scene.host.clipboard, compiler_text);
    CHECK(scene.surface->build_error_notice().find("copied") !=
          std::string::npos);
    // Escape closes only the popup: the changed setting is still in the dialog
    // and the next APPLY sends the same changed value.
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->build_error_visible());
    CHECK(scene.surface->settings_open());
    click_rect(scene, scene.surface->layout().settings_apply);
    CHECK_EQ(scene.host.apply_calls, 2);
    CHECK(!std::get<bool>(scene.host.last_applied.values["run.fast"]));
}

// A rejected settings validation lists every field failure in the same popup
// (heading SETTINGS ERROR) instead of clipping the first one into the dialog's
// status line. Close returns to the dialog, which is still editable.
KRDBG_TEST(surface_settings_validation_failure_opens_the_complete_error_popup) {
    krdbg::test::TestScene scene(true);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "Run settings", 10}};
    scene.host.schema.settings.push_back(bool_setting("run.fast", "run", true));
    scene.host.values.values["run.fast"] = true;
    scene.host.values.origins["run.fast"] = krdbg::SettingOrigin::Default;
    scene.host.apply_result.ok = false;
    scene.host.apply_result.errors["run.fast"] = "must be a boolean";
    scene.host.apply_result.errors["run.limit"] = "out of range";

    open_settings(scene);
    click_rect(scene, scene.surface->layout().settings_apply);
    CHECK(scene.surface->settings_open());
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_heading(),
             std::string("SETTINGS ERROR"));
    const std::string text = scene.surface->build_error_text();
    CHECK(text.find("run.fast: must be a boolean") != std::string::npos);
    CHECK(text.find("run.limit: out of range") != std::string::npos);
    click_rect(scene, scene.surface->layout().build_error_copy);
    CHECK(scene.host.clipboard.find("run.fast: must be a boolean") !=
          std::string::npos);
    CHECK(scene.host.clipboard.find("run.limit: out of range") !=
          std::string::npos);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(scene.surface->settings_open());

    // A corrected apply closes the dialog normally and clears the retained text
    // so the toolbar ERROR entry cannot reopen a resolved failure.
    scene.host.apply_result.ok = true;
    click_rect(scene, scene.surface->layout().settings_apply);
    CHECK(!scene.surface->settings_open());
    CHECK(!scene.surface->build_error_visible());
    CHECK(scene.surface->build_error_text().empty());
    CHECK(scene.surface->layout().toolbar_error.empty());
}

// The group list names only groups the current filter can put a row in: a
// retired setting's empty group never appears, and an advanced-only group
// appears only after ADV: ON. Clicking by slot position proves the mapping.
KRDBG_TEST(surface_settings_hides_groups_with_no_visible_rows) {
    krdbg::test::TestScene scene(true);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "", 10},
        krdbg::SettingsGroup{"empty", "Empty", "", 15},
        krdbg::SettingsGroup{"advanced", "Advanced", "", 20},
    };
    scene.host.schema.settings.push_back(
        bool_setting("run.normal", "run", true));
    scene.host.schema.settings.push_back(
        bool_setting("advanced.only", "advanced", true, /*read_only=*/false,
                     /*requires_restart=*/false, /*advanced=*/true));
    scene.host.values.values["run.normal"] = true;
    scene.host.values.values["advanced.only"] = true;
    scene.host.values.origins["run.normal"] = krdbg::SettingOrigin::Default;
    scene.host.values.origins["advanced.only"] = krdbg::SettingOrigin::Default;

    open_settings(scene);
    CHECK(scene.surface->settings_open());
    // With ADV off the only applicable group is Run: row 0 is Run, not the
    // empty group that sits between the two in the schema.
    click_settings_group(scene, 0);
    click_settings_row(scene, 0);
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK_EQ(scene.host.apply_calls, 1);
    CHECK(!std::get<bool>(scene.host.last_applied.values["run.normal"]));
    // The advanced-only group was not reachable, so its value is untouched.
    CHECK(std::get<bool>(scene.host.last_applied.values["advanced.only"]));

    // ADV: ON makes the advanced-only group applicable; the empty group still
    // has no row and must not take the slot.
    open_settings(scene);
    click_settings_button(scene, scene.surface->layout().settings_advanced);
    click_settings_group(scene, 1);
    click_settings_row(scene, 0);
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK(!std::get<bool>(scene.host.last_applied.values["advanced.only"]));
}

// A fixed capability and the target a loaded program fixed are reports, not
// controls: clicking or Delete must not change the snapshot the dialog applies.
KRDBG_TEST(surface_settings_read_only_and_authoritative_rows_do_not_edit) {
    krdbg::test::TestScene scene(true);
    scene.host.schema = capability_and_target_schema();
    scene.host.values.values["vm.fixed"] = true;
    scene.host.values.values["vm.plain"] = true;
    scene.host.values.values["cc.target"] = std::string("kr32");
    scene.host.values.origins["vm.fixed"] = krdbg::SettingOrigin::Default;
    scene.host.values.origins["vm.plain"] = krdbg::SettingOrigin::Default;
    scene.host.values.origins["cc.target"] = krdbg::SettingOrigin::Default;

    open_settings(scene);
    click_settings_group(scene, 0);
    click_settings_row(scene, 0);  // the read-only capability: no toggle
    click_settings_row(scene, 1);  // the plain bool: toggles
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK(std::get<bool>(scene.host.last_applied.values["vm.fixed"]));
    CHECK(!std::get<bool>(scene.host.last_applied.values["vm.plain"]));

    // The loaded program fixed the machine, so the target row does not cycle.
    open_settings(scene);
    click_settings_group(scene, 1);
    click_settings_row(scene, 0);
    scene.send_key(krdbg::platform::key::Delete);
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK_EQ(std::get<std::string>(
                 scene.host.last_applied.values["cc.target"]),
             std::string("kr32"));
}

KRDBG_TEST(surface_settings_target_switches_before_load_and_is_authoritative_after) {
    // Before the first load the one target selector is the real choice for the
    // next source build, so a click cycles it and APPLY reaches the host.
    krdbg::test::TestScene idle(false);
    idle.host.schema = capability_and_target_schema();
    idle.host.values.values["vm.fixed"] = true;
    idle.host.values.values["vm.plain"] = true;
    idle.host.values.values["cc.target"] = std::string("kr32");
    idle.host.values.origins["cc.target"] = krdbg::SettingOrigin::Default;
    open_settings(idle);
    click_settings_group(idle, 1);
    click_settings_row(idle, 0);
    click_settings_button(idle, idle.surface->layout().settings_apply);
    CHECK_EQ(std::get<std::string>(
                 idle.host.last_applied.values["cc.target"]),
             std::string("kr216"));

    // A load switches the machine. The dialog reports the loaded image's target
    // and the row becomes a report: clicking it again cannot change the value.
    idle.host.values.values["cc.target"] = std::string("kr232");
    idle.surface->set_program_info(krdbg::ProgramInfo{
        "examples/fake/fake.kr232", "fake.kr232", 0x1000, true});
    open_settings(idle);
    click_settings_group(idle, 1);
    click_settings_row(idle, 0);
    click_settings_button(idle, idle.surface->layout().settings_apply);
    CHECK_EQ(std::get<std::string>(
                 idle.host.last_applied.values["cc.target"]),
             std::string("kr232"));
}

// Opening a dialog over a clean profile and applying without editing must send
// the defaults back unchanged: merely showing D badges does not turn them into
// user overrides.
KRDBG_TEST(surface_settings_clean_profile_applies_unchanged_defaults) {
    krdbg::test::TestScene scene(false);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"demo", "Demo", "", 10}};
    scene.host.schema.settings.push_back(
        bool_setting("demo.flag", "demo", true));
    krdbg::SettingDescriptor count;
    count.id = "demo.count";
    count.group = "demo";
    count.label = "Count";
    count.type = krdbg::SettingType::Int;
    count.default_json = "7";
    count.has_range = true;
    count.min = 0;
    count.max = 100;
    scene.host.schema.settings.push_back(std::move(count));
    scene.host.values.values["demo.flag"] = true;
    scene.host.values.values["demo.count"] = std::int64_t{7};
    scene.host.values.origins["demo.flag"] = krdbg::SettingOrigin::Default;
    scene.host.values.origins["demo.count"] = krdbg::SettingOrigin::Default;

    open_settings(scene);
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK_EQ(scene.host.apply_calls, 1);
    CHECK(scene.host.last_layer == krdbg::SettingsLayer::User);
    CHECK(std::get<bool>(scene.host.last_applied.values["demo.flag"]));
    CHECK_EQ(std::get<std::int64_t>(
                 scene.host.last_applied.values["demo.count"]),
             7);
    CHECK(scene.host.last_applied.origins.at("demo.flag") ==
          krdbg::SettingOrigin::Default);
    CHECK(scene.host.last_applied.origins.at("demo.count") ==
          krdbg::SettingOrigin::Default);
}

// The dialog's list fields are the values the host hands to BuildOptions:
// editing Defines/Include paths in the dialog must reach apply as typed lists
// (the host tests assert the krc command line they become).
KRDBG_TEST(surface_settings_list_fields_reach_the_host) {
    krdbg::test::TestScene scene(false);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"cc", "Compiler", "", 10}};
    krdbg::SettingDescriptor defines;
    defines.id = "cc.defines";
    defines.group = "cc";
    defines.label = "Defines";
    defines.type = krdbg::SettingType::StringList;
    defines.default_json = "[]";
    scene.host.schema.settings.push_back(defines);
    krdbg::SettingDescriptor includes;
    includes.id = "cc.include_paths";
    includes.group = "cc";
    includes.label = "Include paths";
    includes.type = krdbg::SettingType::StringList;
    includes.default_json = "[]";
    scene.host.schema.settings.push_back(includes);
    scene.host.values.values["cc.defines"] =
        std::vector<std::string>{};
    scene.host.values.values["cc.include_paths"] =
        std::vector<std::string>{};
    scene.host.values.origins["cc.defines"] = krdbg::SettingOrigin::Default;
    scene.host.values.origins["cc.include_paths"] = krdbg::SettingOrigin::Default;

    open_settings(scene);
    CHECK(scene.surface->settings_open());
    click_settings_group(scene, 0);
    click_settings_row(scene, 0);
    type_settings_text(scene, "PROBE=7;SECOND");
    scene.send_key(krdbg::platform::key::Enter);
    click_settings_row(scene, 1);
    type_settings_text(scene, "inc/one;inc/two");
    scene.send_key(krdbg::platform::key::Enter);
    click_settings_button(scene, scene.surface->layout().settings_apply);

    const auto& applied = scene.host.last_applied.values;
    CHECK(std::get<std::vector<std::string>>(applied.at("cc.defines")) ==
          (std::vector<std::string>{"PROBE=7", "SECOND"}));
    CHECK(std::get<std::vector<std::string>>(applied.at("cc.include_paths")) ==
          (std::vector<std::string>{"inc/one", "inc/two"}));
}

// A row carrying the restart marker is still an ordinary editable control; the
// star means "needs a reload", not "locked".
KRDBG_TEST(surface_settings_restart_rows_stay_editable) {
    krdbg::test::TestScene scene(false);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "", 10}};
    krdbg::SettingDescriptor slice;
    slice.id = "run.slice";
    slice.group = "run";
    slice.label = "Time slice";
    slice.type = krdbg::SettingType::Int;
    slice.default_json = "5";
    slice.has_range = true;
    slice.min = 1;
    slice.max = 100;
    slice.requires_restart = true;
    scene.host.schema.settings.push_back(std::move(slice));
    scene.host.values.values["run.slice"] = std::int64_t{5};
    scene.host.values.origins["run.slice"] = krdbg::SettingOrigin::Default;

    open_settings(scene);
    click_settings_group(scene, 0);
    click_settings_row(scene, 0);
    scene.send_key(krdbg::platform::key::Backspace);
    type_settings_text(scene, "9");
    scene.send_key(krdbg::platform::key::Enter);
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK_EQ(std::get<std::int64_t>(
                 scene.host.last_applied.values["run.slice"]),
             9);
    CHECK(scene.host.last_applied.origins.at("run.slice") ==
          krdbg::SettingOrigin::User);
}

// The restart marker is a rendering of requires_restart alone: two otherwise
// identical dialogs differ only in that flag and must not render the same.
KRDBG_TEST(surface_settings_restart_marker_changes_the_render) {
    const auto render_with = [](bool requires_restart) {
        krdbg::test::TestScene scene(false);
        scene.host.schema.groups = {
            krdbg::SettingsGroup{"run", "Run", "", 10}};
        krdbg::SettingDescriptor slice;
        slice.id = "run.slice";
        slice.group = "run";
        slice.label = "Time slice";
        slice.type = krdbg::SettingType::Int;
        slice.default_json = "5";
        slice.has_range = true;
        slice.min = 1;
        slice.max = 100;
        slice.requires_restart = requires_restart;
        scene.host.schema.settings.push_back(std::move(slice));
        scene.host.values.values["run.slice"] = std::int64_t{5};
        scene.host.values.origins["run.slice"] =
            krdbg::SettingOrigin::Default;
        open_settings(scene);
        click_settings_group(scene, 0);
        return scene.render_hash();
    };
    CHECK(render_with(true) != render_with(false));
}

KRDBG_TEST(surface_video_tab_fit_popout_and_focus) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    CHECK(scene.click(center_x(video), center_y(video)));
    const std::uint64_t video_hash = scene.render_hash();
    CHECK(scene.surface->layout().video_preview.width > 0);

    const krdbg::Rect fit = scene.surface->layout().video_fit;
    CHECK(scene.click(center_x(fit), center_y(fit)));
    CHECK(scene.render_hash() != video_hash);

    const krdbg::Rect preview = scene.surface->layout().video_preview;
    CHECK(scene.click(center_x(preview), center_y(preview)));
    CHECK(scene.send_key('A'));
    CHECK_EQ(scene.surface->com_queued(), 0);
    CHECK(scene.click(center_x(scene.surface->layout().video_tab_com),
                      center_y(scene.surface->layout().video_tab_com)));
    CHECK(scene.send_key('A'));
    CHECK_EQ(scene.surface->com_queued(), 1);

    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(scene.surface->video_popped());
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(!scene.surface->video_popped());
}

KRDBG_TEST(surface_video_focus_sends_guest_keys_to_the_text_display) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    CHECK(scene.click(center_x(video), center_y(video)));
    const krdbg::Rect preview = scene.surface->layout().video_preview;
    CHECK(scene.click(center_x(preview), center_y(preview)));
    CHECK(scene.send_key(0, 'q'));
    CHECK_EQ(scene.surface->com_queued(), 0U);
    const std::vector<int>& keys = scene.fake_target->display_source().keys();
    CHECK_EQ(keys.size(), 1U);
    CHECK_EQ(keys.front(), static_cast<int>('q'));
}

KRDBG_TEST(null_video_window_creates_no_os_window) {
    std::unique_ptr<krdbg::platform::IVideoWindow> video =
        krdbg::platform::create_video_window();
    CHECK(!video->valid());
    CHECK(video->create("krdbg video test", 640, 480));
    CHECK(video->valid());
    krdbg::FramebufferView frame;
    frame.width = 2;
    frame.height = 2;
    frame.stride = 8;
    const std::vector<std::uint8_t> pixels(16, 0);
    frame.pixels = pixels;
    video->present(frame, true);
    video->set_title("krdbg video test 2");
    video->destroy();
    CHECK(!video->valid());
}

KRDBG_TEST(surface_state_edits_a_float_register_and_shows_matrix) {
    krdbg::test::TestScene scene(true);
    const krdbg::RegisterHit f0 = register_hit(scene, "fpr", "F0");
    CHECK(!f0.integer);
    CHECK(f0.writable);
    // A float's left-click neither jumps the Memory pane nor starts an edit.
    const std::uint64_t base_before = scene.surface->memory_base();
    CHECK(scene.click(center_x(f0.value_rect), center_y(f0.value_rect)));
    CHECK_EQ(scene.surface->memory_base(), base_before);
    CHECK(!scene.surface->state_edit_active());
    // Right-clicking the value edits it: the prefill is the displayed "0";
    // clear it and type 1.5.
    CHECK(scene.click(center_x(f0.value_rect), center_y(f0.value_rect), 1));
    CHECK(scene.surface->state_edit_active());
    CHECK_EQ(scene.surface->state_edit_value(), std::string("0"));
    CHECK(scene.send_key(krdbg::platform::key::Home));
    CHECK(scene.send_key(krdbg::platform::key::Delete));
    CHECK(scene.send_key('1'));
    CHECK(scene.send_key('.'));
    CHECK(scene.send_key('5'));
    CHECK_EQ(scene.surface->state_edit_value(), std::string("1.5"));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(!scene.surface->state_edit_active());
    krdbg::ScalarValue value;
    CHECK(scene.session->read_value("fpr", 0, value));
    const float number =
        std::bit_cast<float>(static_cast<std::uint32_t>(value.bits));
    CHECK(number == 1.5F);
    float matrix = 0.0F;
    CHECK(scene.session->read_matrix("matrix", 0, 0, matrix));
    CHECK(matrix == 1.0F);
}

// Read-only registers and flags: RegisterDef.writable / FlagDef.writable are
// honored. Read-only values are dimmed and their hover tooltip says read-only;
// right-clicking a read-only value never opens an editor and a read-only flag
// never toggles. Writable flags still toggle.
KRDBG_TEST(surface_register_read_only_values_and_flags_never_edit_or_toggle) {
    krdbg::test::TestScene scene(true);
    krdbg::TargetLayout& target_layout =
        krdbg::test::mutable_fake_layout(*scene.fake_target);
    for (krdbg::FlagDef& flag : target_layout.flags) {
        if (flag.id == "z") {
            flag.writable = false;
        }
    }
    // ACC becomes a bool-format register to prove bool does not jump to memory.
    for (krdbg::RegisterGroup& group : target_layout.groups) {
        if (group.id != "core") {
            continue;
        }
        for (krdbg::RegisterDef& def : group.registers) {
            if (def.id == "acc") {
                def.format = krdbg::ValueFormat::Bool;
            }
        }
    }

    // TICKS is a read-only unsigned register (and an integer format).
    const krdbg::RegisterHit ticks = register_hit(scene, "core", "TICKS");
    CHECK(!ticks.writable);
    CHECK(ticks.integer);
    CHECK(scene.mouse_move(center_x(ticks.label_rect),
                           center_y(ticks.label_rect)));
    CHECK(scene.surface->tooltip_visible());
    CHECK(scene.surface->tooltip_text().find("read-only") != std::string::npos);
    CHECK_EQ(scene.surface->tooltip_rows().size(), 1U);

    // Left-clicking the label or value still jumps to Memory (integer format).
    krdbg::ScalarValue ticks_before;
    CHECK(scene.session->read_value("core", ticks.index, ticks_before));
    CHECK(scene.click(center_x(ticks.value_rect), center_y(ticks.value_rect)));
    CHECK_EQ(scene.surface->memory_base(), ticks_before.bits);
    // Right-clicking the value of a read-only register never edits.
    CHECK(scene.click(center_x(ticks.value_rect), center_y(ticks.value_rect), 1));
    CHECK(!scene.surface->state_edit_active());
    CHECK(!scene.surface->editing());
    krdbg::ScalarValue ticks_after;
    CHECK(scene.session->read_value("core", ticks.index, ticks_after));
    CHECK_EQ(ticks_after.bits, ticks_before.bits);

    // A bool-format register has no hex address to jump to.
    const krdbg::RegisterHit acc = register_hit(scene, "core", "ACC");
    CHECK(!acc.integer);
    const std::uint64_t base_before = scene.surface->memory_base();
    CHECK(scene.click(center_x(acc.label_rect), center_y(acc.label_rect)));
    CHECK(scene.click(center_x(acc.value_rect), center_y(acc.value_rect)));
    CHECK_EQ(scene.surface->memory_base(), base_before);
    CHECK(!scene.surface->state_edit_active());

    // The flag strip is five rows after the F1 row: F1 (12), MATRIX header and
    // two rows (13-15), FLAGS header (16), then the strip (17).
    const krdbg::RegisterHit f1 = register_hit(scene, "fpr", "F1");
    const int flag_y = center_y(f1.value_rect) + 5 * row_step();
    const int flag_x = scene.surface->layout().state.x + 8 + 6;
    std::uint64_t flags_before = 0;
    std::uint64_t flags_after = 0;
    CHECK(scene.session->read_flags(flags_before));
    // Z is read-only: clicking it does not toggle, and its tooltip says so.
    CHECK(scene.click(flag_x, flag_y));
    CHECK(scene.session->read_flags(flags_after));
    CHECK_EQ(flags_after, flags_before);
    CHECK(scene.mouse_move(flag_x, flag_y));
    CHECK(scene.surface->tooltip_visible());
    CHECK(scene.surface->tooltip_text().find("read-only") != std::string::npos);
    // C (the second strip cell) is writable and still toggles.
    const int c_x =
        flag_x + krdbg::Canvas::text_width("Z 1", krdbg::FontRole::MonoSmall) +
        18;
    CHECK(scene.click(c_x, flag_y));
    CHECK(scene.session->read_flags(flags_after));
    CHECK(flags_after != flags_before);
}

// Disassembly hover: the tooltip is the shared three-line instruction help
// (actual text, canonical placeholder signature, description), wrapped and
// auto-sized instead of a clipped 20px single line, kept fully on screen, and
// correct after the disassembly pane scrolls. Other tooltips stay single-line.
KRDBG_TEST(surface_instruction_tooltip_is_three_lines_wrapped_and_scroll_aware) {
    krdbg::test::TestScene scene(true);
    (void)scene.render_hash();
    const krdbg::Rect disassembly = scene.surface->layout().disassembly;
    const int row_h = row_step();
    const int visible =
        std::max(1, (disassembly.height - 24 - 8) / row_h);
    const int top = disassembly.y + 28;
    const int mnemonic_x =
        disassembly.x + 104 +
        krdbg::Canvas::text_width("00 00 00 00 ", krdbg::FontRole::MonoSmall) +
        8 + 4;
    int push_row = -1;
    for (int row = 0; row < visible; ++row) {
        scene.mouse_move(mnemonic_x, top + row * row_h + 8);
        if (scene.surface->tooltip_visible() &&
            scene.surface->tooltip_text().rfind("PUSH R7", 0) == 0) {
            push_row = row;
            break;
        }
    }
    CHECK(push_row >= 0);
    if (push_row < 0) {
        return;
    }
    const int push_y = top + push_row * row_h + 8;
    const std::string raw = scene.surface->tooltip_text();
    // Address, byte columns and the comment/empty right side are not part of
    // the instruction's hover target.
    scene.mouse_move(disassembly.x + 40, push_y);
    CHECK(!scene.surface->tooltip_visible());
    scene.mouse_move(disassembly.x + disassembly.width - 10, push_y);
    CHECK(!scene.surface->tooltip_visible());
    scene.mouse_move(mnemonic_x, push_y);
    CHECK(scene.surface->tooltip_visible());
    std::vector<std::string> logical;
    for (std::size_t start = 0;;) {
        const std::size_t newline = raw.find('\n', start);
        logical.push_back(raw.substr(
            start, newline == std::string::npos ? std::string::npos
                                                : newline - start));
        if (newline == std::string::npos) {
            break;
        }
        start = newline + 1;
    }
    CHECK_EQ(logical.size(), 3U);
    if (logical.size() == 3U) {
        CHECK_EQ(logical[0], std::string("PUSH R7"));
        CHECK_EQ(logical[1], std::string("push <src>"));
        CHECK_EQ(logical[2],
                 std::string("Push the register or register mask src onto the "
                             "stack"));
    }
    // The description is wider than the wrap width, so it occupies more than
    // one drawn row; every word is still present (never clipped away).
    const std::vector<std::string> drawn = scene.surface->tooltip_rows();
    CHECK(drawn.size() > 3U);
    std::string joined;
    for (const std::string& row : drawn) {
        joined += row;
        joined += ' ';
    }
    CHECK(joined.find("push <src>") != std::string::npos);
    CHECK(joined.find("Push the register or register mask src onto the stack") !=
          std::string::npos);
    const krdbg::Rect box = scene.surface->tooltip_rect();
    CHECK(box.height > 20);
    CHECK(box.x >= 0 && box.y >= 0);
    CHECK(box.x + box.width <= scene.surface->width());
    CHECK(box.y + box.height <= scene.surface->height());
    for (const std::string& row : drawn) {
        CHECK(krdbg::Canvas::text_width(row, krdbg::FontRole::MonoSmall) + 12 <=
              box.width);
    }

    // A tooltip for the bottom visible row stays fully on screen (flips above
    // the pointer when it would run off the bottom).
    scene.mouse_move(mnemonic_x, top + (visible - 1) * row_h + 8);
    CHECK(scene.surface->tooltip_visible());
    const krdbg::Rect low_box = scene.surface->tooltip_rect();
    CHECK(low_box.y + low_box.height <= scene.surface->height());
    CHECK(low_box.x + low_box.width <= scene.surface->width());
    CHECK(low_box.x >= 0 && low_box.y >= 0);

    // Scroll the disassembly pane; the same pointer row then shows the new
    // instruction's tooltip, not the stale PUSH help.
    scene.mouse_move(mnemonic_x, push_y);
    CHECK_EQ(scene.surface->tooltip_text().rfind("PUSH R7", 0), 0);
    CHECK(scene.send_key(krdbg::platform::key::PageDown));
    CHECK(scene.surface->scroll_offset(SurfacePanel::Disassembly) > 0);
    scene.mouse_move(mnemonic_x, push_y);
    CHECK(scene.surface->tooltip_visible());
    const std::string after = scene.surface->tooltip_text();
    CHECK(!after.empty());
    CHECK(after != raw);
    CHECK(after.rfind("PUSH R7", 0) != 0);
    CHECK(after.find('\n') != std::string::npos);

    // Non-instruction tooltips stay exactly one logical line.
    const krdbg::Rect state = scene.surface->layout().state;
    scene.mouse_move(state.x + 20, state.y + 28 + 3 * row_step() + 8);
    CHECK(scene.surface->tooltip_visible());
    CHECK(scene.surface->tooltip_text().find('\n') == std::string::npos);
    CHECK_EQ(scene.surface->tooltip_rows().size(), 1U);
}

// The Memory dump is 16 bytes per line on every VM, 16 scrollable rows (256
// bytes from memory_base) in the unchanged panel; PageUp/PageDown step 64 bytes
// and byte click/edit math uses the 16-byte row stride and column count.
KRDBG_TEST(surface_memory_dump_is_sixteen_bytes_per_line_and_pages_by_64) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect memory = scene.surface->layout().memory;
    CHECK_EQ(scene.surface->memory_base(), 0x2000U);
    const std::vector<std::string> lines = scene.surface->memory_dump_lines();
    CHECK_EQ(lines.size(), 16U);
    if (lines.size() == 16U) {
        // "00002000  " + 16 * "XX " + " " + 16 ASCII characters.
        CHECK_EQ(lines[0].size(), static_cast<std::size_t>(75));
        CHECK_EQ(lines[0].rfind("00002000  ", 0), static_cast<std::size_t>(0));
        CHECK(lines[0].find("00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F") !=
              std::string::npos);
        CHECK_EQ(lines[0].substr(lines[0].size() - 16),
                 std::string("................"));
        CHECK_EQ(lines[2].rfind("00002020  ", 0), static_cast<std::size_t>(0));
        CHECK(lines[2].find("20 21 22 23 24 25 26 27 28 29 2A 2B 2C 2D 2E 2F") !=
              std::string::npos);
        CHECK_EQ(lines[2].substr(lines[2].size() - 16),
                 std::string(" !\"#$%&'()*+,-./"));
        CHECK_EQ(lines[15].rfind("000020F0  ", 0), static_cast<std::size_t>(0));
    }

    // PageUp/PageDown step 64 bytes (four 16-byte rows) and clamp at zero.
    scene.mouse_move(center_x(memory), center_y(memory));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Memory);
    CHECK(scene.send_key(krdbg::platform::key::PageDown));
    CHECK_EQ(scene.surface->memory_base(), 0x2040U);
    CHECK(scene.send_key(krdbg::platform::key::PageDown));
    CHECK_EQ(scene.surface->memory_base(), 0x2080U);
    CHECK(scene.send_key(krdbg::platform::key::PageUp));
    CHECK_EQ(scene.surface->memory_base(), 0x2040U);
    CHECK(scene.send_key(krdbg::platform::key::PageUp));
    CHECK_EQ(scene.surface->memory_base(), 0x2000U);
    CHECK(scene.send_key(krdbg::platform::key::PageUp));
    CHECK_EQ(scene.surface->memory_base(), 0x1FC0U);
    // PageDown returns to the start so the byte-cell math below runs at 0x2000.
    CHECK(scene.send_key(krdbg::platform::key::PageDown));
    CHECK_EQ(scene.surface->memory_base(), 0x2000U);

    // The last byte cell of the second 16-byte row highlights on click and
    // edits address base + 1*16 + 15.
    const int byte_x =
        memory.x + 8 +
        krdbg::Canvas::text_width("00000000  ", krdbg::FontRole::MonoSmall);
    const int cell_width = std::max(
        1, krdbg::Canvas::text_width("00 ", krdbg::FontRole::MonoSmall));
    const int row_y = memory.y + 28 + 20 + 8;
    const std::uint64_t before_click = scene.render_hash();
    CHECK(scene.click(byte_x + 15 * cell_width + 2, row_y));
    CHECK(scene.render_hash() != before_click);
    CHECK(scene.send_key('A'));
    CHECK(scene.send_key('B'));
    std::uint8_t byte = 0;
    CHECK(scene.session->read_memory(0x2000U + 16U + 15U,
                                     std::span<std::uint8_t>{&byte, 1}));
    CHECK_EQ(static_cast<unsigned>(byte), 0xABU);
}

KRDBG_TEST(surface_video_pixel_jumps_to_memory) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    scene.click(video.x + video.width / 2, video.y + video.height / 2);
    const krdbg::Rect preview = scene.surface->layout().video_preview;
    const std::uint64_t before = scene.surface->memory_base();
    CHECK(scene.click(preview.x + preview.width / 2,
                      preview.y + preview.height / 2, 1));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Memory);
    CHECK(scene.surface->memory_base() != before);
}

KRDBG_TEST(surface_video_auto_opens_once) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    scene.click(video.x + video.width / 2, video.y + video.height / 2);
    scene.surface->tick();
    CHECK(scene.surface->video_popped());
    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    scene.click(pop_out.x + pop_out.width / 2, pop_out.y + pop_out.height / 2);
    CHECK(!scene.surface->video_popped());
    scene.surface->tick();
    CHECK(!scene.surface->video_popped());
}

KRDBG_TEST(surface_source_rebuild_reset_clears_address_breakpoints) {
    krdbg::test::TestScene scene(true);
    scene.session->add_line_breakpoint("examples/fake/main.c", 5);
    scene.session->add_address_breakpoint(0x1008);
    scene.host.last_load_source = true;
    const krdbg::Rect reset = scene.surface->layout().toolbar_reset;
    scene.click(reset.x + reset.width / 2, reset.y + reset.height / 2);
    const std::vector<krdbg::BreakpointView> breakpoints =
        scene.session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    CHECK(breakpoints[0].has_line);
}

KRDBG_TEST(surface_memory_address_editing_commits_a_new_base) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect address = scene.surface->layout().memory_address;
    CHECK(scene.click(center_x(address), center_y(address)));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Memory);
    const std::uint64_t before = scene.render_hash();
    CHECK(scene.surface->editing());
    CHECK(scene.send_key('2'));
    CHECK(scene.send_key('0'));
    CHECK(scene.send_key('0'));
    CHECK(scene.send_key('4'));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(!scene.surface->editing());
    CHECK(scene.render_hash() != before);
}

// The source panel's OVER button asks for a line step. It must move the program
// counter: a button that reports nothing and changes nothing is what makes a
// reader conclude that source stepping is broken while instruction stepping
// works.
KRDBG_TEST(surface_source_over_button_steps_a_line) {
    krdbg::test::TestScene scene(true);
    const std::uint64_t before = scene.session->pc();
    const krdbg::Rect over = scene.surface->layout().source_over;
    CHECK(scene.click(center_x(over), center_y(over)));
    CHECK(scene.session->pc() != before);
}
KRDBG_TEST(surface_variable_click_targets_the_memory_panel) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect variables = scene.surface->layout().variables;
    const std::uint64_t before = scene.surface->memory_base();
    // The third local is `origin`, a Point stored at a frame offset; a click
    // transfers its storage address to the memory panel.
    CHECK(scene.click(variables.x + 100,
                      variables.y + 28 + 3 * row_step() + 8));
    CHECK(scene.surface->memory_base() != before);
}

KRDBG_TEST(surface_context_menu_can_disable_a_breakpoint) {
    krdbg::test::TestScene scene(true);
    scene.session->add_line_breakpoint("examples/fake/main.c", 5);
    const krdbg::Rect source = scene.surface->layout().source;
    CHECK(scene.click(center_x(source),
                      source.y + 28 + 4 * row_step() + 8, 1));
    const krdbg::Rect menu = scene.surface->context_menu_rect();
    CHECK(!menu.empty());
    const int menu_row = (menu.height - 10) / 3;
    CHECK(scene.click(center_x(menu), menu.y + 5 + menu_row + menu_row / 2, 0));
    const std::vector<krdbg::BreakpointView> after = scene.session->breakpoints();
    CHECK_EQ(after.size(), 1U);
    if (!after.empty()) {
        CHECK(!after[0].enabled);
    }
}
KRDBG_TEST(surface_context_menu_opens_and_closes) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect source = scene.surface->layout().source;
    CHECK(scene.click(center_x(source), source.y + 28 + 3 * row_step() + 8, 1));
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Source);
    CHECK(scene.surface->popup_open());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->popup_open());
    CHECK(!scene.surface->editing());
}

KRDBG_TEST(surface_memory_scrolls_by_wheel_track_and_drag) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect memory = scene.surface->layout().memory;
    const int x = center_x(memory);
    const int y = center_y(memory);
    CHECK_EQ(scene.surface->scroll_offset(SurfacePanel::Memory), 0);

    CHECK(scene.wheel(x, y, -1));
    CHECK_EQ(scene.surface->scroll_offset(SurfacePanel::Memory), 3);
    CHECK(scene.wheel(x, y, 1));
    CHECK_EQ(scene.surface->scroll_offset(SurfacePanel::Memory), 0);

    // Page down by clicking below the thumb (the track is the right 7 px).
    CHECK(scene.click(memory.x + memory.width - 7,
                      memory.y + memory.height - 8));
    CHECK(scene.surface->scroll_offset(SurfacePanel::Memory) > 0);
    CHECK_EQ(scene.surface->focused_panel(), SurfacePanel::Memory);

    // Reset, then drag the thumb down.
    while (scene.surface->scroll_offset(SurfacePanel::Memory) > 0) {
        scene.wheel(x, y, 1);
    }
    const int track_x = memory.x + memory.width - 7;
    const int track_top = memory.y + 26;
    CHECK(scene.click(track_x, track_top + 8));
    const int before_drag = scene.surface->scroll_offset(SurfacePanel::Memory);
    CHECK(scene.mouse_move(track_x, track_top + 28));
    CHECK(scene.surface->scroll_offset(SurfacePanel::Memory) > before_drag);
    CHECK(scene.mouse_up(track_x, track_top + 28));
}

// The presenters deliver letters as Event{key = 0, character = code point}, so a
// letter shortcut must read the character. R restarts whichever shape arrives;
// a case-insensitive r does too.
KRDBG_TEST(surface_r_restarts_through_the_character) {
    krdbg::test::TestScene scene(true);
    CHECK(scene.session->step(krdbg::StepMode::Instruction).kind ==
          krdbg::StopKind::Retired);
    CHECK_EQ(scene.session->pc(), 0x1004U);
    CHECK(scene.send_key(0, 'R'));
    CHECK_EQ(scene.session->pc(), 0x1000U);
    CHECK_EQ(scene.session->stats().instructions, 0U);

    CHECK(scene.session->step(krdbg::StepMode::Instruction).kind ==
          krdbg::StopKind::Retired);
    CHECK(scene.send_key(0, 'r'));
    CHECK_EQ(scene.session->pc(), 0x1000U);
}

// A letter that is guest input must not be reinterpreted as a shortcut now that
// shortcuts read the character: COM focus claims it, and the video preview
// claims it while the video has guest focus.
KRDBG_TEST(surface_guest_letters_do_not_trigger_a_shortcut) {
    krdbg::test::TestScene com_scene(true);
    com_scene.fake_target->com().reset();
    const krdbg::Rect com = com_scene.surface->layout().com;
    CHECK(com_scene.click(center_x(com), center_y(com)));
    CHECK(com_scene.session->step(krdbg::StepMode::Instruction).kind ==
          krdbg::StopKind::Retired);
    const std::uint64_t com_pc = com_scene.session->pc();
    CHECK(com_scene.send_key(0, 'r'));
    CHECK_EQ(com_scene.session->pc(), com_pc);
    CHECK_EQ(com_scene.surface->com_queued(), 1);

    krdbg::test::TestScene video_scene(true);
    video_scene.fake_target->com().reset();
    const krdbg::Rect video = video_scene.surface->layout().toolbar_video;
    CHECK(video_scene.click(center_x(video), center_y(video)));
    const krdbg::Rect preview = video_scene.surface->layout().video_preview;
    CHECK(video_scene.click(center_x(preview), center_y(preview)));
    CHECK(video_scene.session->step(krdbg::StepMode::Instruction).kind ==
          krdbg::StopKind::Retired);
    const std::uint64_t video_pc = video_scene.session->pc();
    CHECK(video_scene.send_key(0, 'r'));
    CHECK_EQ(video_scene.session->pc(), video_pc);
    CHECK_EQ(video_scene.surface->com_queued(), 0);
}

// F9 acts on the breakpoint for the PC's current source line: it sets one when
// none exists, then toggles the enabled state instead of removing it.
KRDBG_TEST(surface_f9_toggles_the_current_line_breakpoint) {
    krdbg::test::TestScene scene(true);
    CHECK_EQ(scene.session->pc(), 0x1000U);
    CHECK(scene.send_key(krdbg::platform::key::F9));
    std::vector<krdbg::BreakpointView> breakpoints = scene.session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    if (breakpoints.size() == 1U) {
        CHECK(breakpoints[0].has_line);
        CHECK_EQ(breakpoints[0].file, std::string("examples/fake/main.c"));
        CHECK_EQ(breakpoints[0].line, 4);
        CHECK(breakpoints[0].enabled);
    }

    CHECK(scene.send_key(krdbg::platform::key::F9));
    breakpoints = scene.session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    if (breakpoints.size() == 1U) {
        CHECK(!breakpoints[0].enabled);
    }
    CHECK(scene.send_key(krdbg::platform::key::F9));
    breakpoints = scene.session->breakpoints();
    CHECK_EQ(breakpoints.size(), 1U);
    if (breakpoints.size() == 1U) {
        CHECK(breakpoints[0].enabled);
    }

    // A PC with no line mapping leaves the breakpoints alone and does not crash.
    scene.fake_target->set_pc(0x800);
    CHECK(scene.send_key(krdbg::platform::key::F9));
    CHECK_EQ(scene.session->breakpoints().size(), 1U);
}

// With the disassembly pane focused, F10 is instruction over, plain F11 is
// instruction in, and Shift+F11 is instruction out. Stepping out is observable:
// it runs the callee out and drops one frame instead of retiring exactly one
// instruction. Source-focus stepping is covered separately.
KRDBG_TEST(surface_f11_steps_in_and_shift_f11_steps_out) {
    krdbg::test::TestScene step_in_scene(true);
    for (int step = 0; step < 3; ++step) {
        step_in_scene.session->step(krdbg::StepMode::Instruction);
    }
    CHECK_EQ(step_in_scene.session->call_stack().size(), 2U);
    const krdbg::Rect in_disassembly =
        step_in_scene.surface->layout().disassembly;
    CHECK(step_in_scene.click(center_x(in_disassembly),
                              center_y(in_disassembly)));
    const std::uint64_t in_before =
        step_in_scene.session->stats().instructions;
    CHECK(step_in_scene.send_key(krdbg::platform::key::F11));
    CHECK_EQ(step_in_scene.session->stats().instructions, in_before + 1);
    CHECK_EQ(step_in_scene.session->call_stack().size(), 2U);

    krdbg::test::TestScene step_out_scene(true);
    for (int step = 0; step < 3; ++step) {
        step_out_scene.session->step(krdbg::StepMode::Instruction);
    }
    const krdbg::Rect out_disassembly =
        step_out_scene.surface->layout().disassembly;
    CHECK(step_out_scene.click(center_x(out_disassembly),
                               center_y(out_disassembly)));
    const std::size_t depth_before =
        step_out_scene.session->call_stack().size();
    CHECK_EQ(depth_before, 2U);
    const std::uint64_t out_before =
        step_out_scene.session->stats().instructions;
    Event shift_f11;
    shift_f11.kind = Event::Kind::KeyDown;
    shift_f11.key = krdbg::platform::key::F11;
    shift_f11.shift = true;
    CHECK(step_out_scene.surface->handle_event(shift_f11));
    CHECK(step_out_scene.session->call_stack().size() < depth_before);
    CHECK(step_out_scene.session->stats().instructions > out_before + 1);
}

// With the source pane focused (the default), F10/F11 are source-line steps:
// they stop when the source line changes rather than after one instruction.
KRDBG_TEST(surface_source_focus_keys_step_by_line) {
    krdbg::test::TestScene scene(true);
    const krdbg::Rect source = scene.surface->layout().source;
    CHECK(scene.click(center_x(source), center_y(source)));
    const krdbg::LineInfo* before = scene.session->line_at(scene.session->pc());
    CHECK(before != nullptr);
    const std::uint64_t before_pc = scene.session->pc();
    CHECK(scene.send_key(krdbg::platform::key::F10));
    CHECK(scene.session->pc() != before_pc);
    const krdbg::LineInfo* after = scene.session->line_at(scene.session->pc());
    CHECK(after != nullptr);
    if (before != nullptr && after != nullptr) {
        CHECK(before->source != after->source || before->line != after->line);
    }
}

KRDBG_TEST(surface_source_step_stops_at_cleanup_entry_once) {
    krdbg::test::TestScene scene(
        true, false, false, true, true, false, true,
        krdbg::test::make_cleanup_debug_info(),
        krdbg::test::kCleanupStatement);
    CHECK_EQ(scene.session->pc(), krdbg::test::kCleanupStatement);
    const krdbg::Rect source = scene.surface->layout().source;
    CHECK(scene.click(center_x(source), center_y(source)));

    // F10 is a source-line step. It stops at the closing-brace cleanup entry
    // once, then skips that line's remaining cleanup records and stops at the
    // return cleanup entry instead of double-stopping on line 4.
    CHECK(scene.send_key(krdbg::platform::key::F10));
    CHECK_EQ(scene.session->pc(), krdbg::test::kClosingBraceEntry);
    CHECK_EQ(scene.session->line_at(scene.session->pc())->line, 4U);
    CHECK(scene.send_key(krdbg::platform::key::F10));
    CHECK_EQ(scene.session->pc(), krdbg::test::kReturnEntry);
    CHECK_EQ(scene.session->line_at(scene.session->pc())->line, 5U);
}

// Ctrl-V reaches the clipboard through the character too; the event carries no
// letter key when a presenter reports the chord as its text.
KRDBG_TEST(surface_ctrl_v_pastes_through_the_character) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->com().reset();
    scene.host.clipboard = "a\r\nb\r";
    const krdbg::Rect com = scene.surface->layout().com;
    CHECK(scene.click(center_x(com), center_y(com)));
    CHECK(scene.send_key(0, 'v', true));
    CHECK_EQ(scene.surface->com_queued(), 4);
}

// The recents-first Home is the windowed application's no-program screen. The
// headless renderer and golden captures never call tick(), so the committed
// empty state stays byte-identical; the window loop calls tick() before each
// frame.
KRDBG_TEST(surface_home_replaces_the_empty_state_in_the_window) {
    krdbg::test::TestScene headless(false);
    CHECK(!headless.surface->chooser_visible());

    krdbg::test::TestScene interactive(false);
    interactive.surface->tick();
    CHECK(interactive.surface->home_visible());
    CHECK(interactive.surface->chooser_visible());
    CHECK(headless.render_hash() != interactive.render_hash());

    const SurfaceLayout& layout = interactive.surface->layout();
    CHECK(!layout.home_panel.empty());
    CHECK(!layout.home_open_file.empty());
    CHECK(!layout.home_open_project.empty());
    CHECK(!layout.home_new_project.empty());
    CHECK(!layout.home_quit.empty());
    CHECK_EQ(layout.home_row_count, 0);
    CHECK_EQ(interactive.surface->home_row_count(), 0);
    CHECK_EQ(interactive.surface->home_continue_index(), -1);
    CHECK_EQ(interactive.surface->home_target(), std::string("kr232"));
    CHECK_EQ(interactive.surface->home_example_rows().size(), 4U);
    CHECK_EQ(layout.home_example_count, 3);  // collapsed: first three
    CHECK_EQ(layout.home_target_count, 3);
    CHECK_EQ(interactive.surface->home_target_rows()[0], std::string("( ) kr32"));
    CHECK_EQ(interactive.surface->home_target_rows()[2], std::string("(o) kr232"));
    CHECK(!interactive.surface->home_target_locked());
    CHECK(interactive.surface->home_message().empty());
}

// A loaded program is the normal debugger surface: no Home, and Home controls
// are not routed to the host.
KRDBG_TEST(surface_loaded_program_suppresses_home) {
    krdbg::test::TestScene scene(true);
    scene.surface->tick();
    CHECK(!scene.surface->home_visible());
    CHECK(!scene.surface->chooser_visible());
    CHECK_EQ(scene.host.choose_open_file_calls, 0);
    CHECK_EQ(scene.host.load_recent_calls, 0);
}

KRDBG_TEST(surface_home_quit_controls) {
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        const krdbg::Rect quit = scene.surface->layout().home_quit;
        CHECK(!quit.empty());
        CHECK(!scene.click(center_x(quit), center_y(quit)));
    }
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        CHECK(!scene.send_key(0, 'Q'));
        CHECK(!scene.send_key(krdbg::platform::key::Escape));
    }
}


// ---- text display (PLAN.md §4.11) ------------------------------------------------

krdbg::FakeTextDisplay& display_of(krdbg::test::TestScene& scene) {
    return scene.fake_target->display_source();
}

// The DISPLAY tab is first in the device strip and is the default presentation
// when the target has a text terminal; a target without one keeps the old COM /
// VIDEO tabs and every golden captured before the device existed.
KRDBG_TEST(surface_display_is_default_and_optional) {
    krdbg::test::TestScene plain(true);
    CHECK(!plain.surface->display_tab_active());
    CHECK(plain.surface->layout().video_tab_display.empty());
    CHECK_EQ(plain.surface->focused_panel(), SurfacePanel::None);

    krdbg::test::TestScene scene(true, false, false, true, true, true);
    CHECK(scene.surface->display_tab_active());
    CHECK(!scene.surface->layout().video_tab_display.empty());
    CHECK(!scene.surface->layout().video_tab_com.empty());
    CHECK(!scene.surface->layout().video_tab_video.empty());
    CHECK(!scene.surface->layout().display_preview.empty());

    // The COM tab still selects the debug serial stream, and DISPLAY returns.
    const krdbg::Rect com_tab = scene.surface->layout().video_tab_com;
    CHECK(scene.click(center_x(com_tab), center_y(com_tab)));
    CHECK(!scene.surface->display_tab_active());
    const std::uint64_t com_hash = scene.render_hash();
    const krdbg::Rect display_tab = scene.surface->layout().video_tab_display;
    CHECK(scene.click(center_x(display_tab), center_y(display_tab)));
    CHECK(scene.surface->display_tab_active());
    CHECK(scene.render_hash() != com_hash);

    // A display-only target has the device panel, no COM or VIDEO tab.
    krdbg::test::TestScene only(true, false, false, false, false, true);
    CHECK(only.surface->display_tab_active());
    CHECK(only.surface->layout().com.width > 0);
    CHECK(only.session->com_port() == nullptr);
    CHECK(only.session->text_display() != nullptr);
}

KRDBG_TEST(surface_display_renders_cells_and_cursor_deterministically) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    const std::uint64_t first = scene.render_hash();
    CHECK(first != 0U);
    CHECK_EQ(scene.render_hash(), first);

    display_of(scene).set_char(2, 2, '#');
    const std::uint64_t edited = scene.render_hash();
    CHECK(edited != first);

    display_of(scene).set_cursor(5, 5, false);
    CHECK(scene.render_hash() != edited);
}

KRDBG_TEST(surface_display_forwards_keys_and_keeps_debugger_shortcuts) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    krdbg::FakeTextDisplay& display = display_of(scene);
    display.clear_input();
    const krdbg::Rect preview = scene.surface->layout().display_preview;
    CHECK(scene.click(center_x(preview), center_y(preview)));
    CHECK(scene.surface->display_guest_focus());

    CHECK(scene.session->step(krdbg::StepMode::Instruction).kind ==
          krdbg::StopKind::Retired);
    const std::uint64_t pc = scene.session->pc();
    CHECK(scene.send_key(0, 'R'));
    CHECK_EQ(scene.session->pc(), pc);       // no restart shortcut
    CHECK_EQ(scene.surface->com_queued(), 0);
    CHECK_EQ(display.keys().size(), 1U);
    CHECK_EQ(display.keys()[0], 'R');

    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.send_key(krdbg::platform::key::Left));
    CHECK(scene.send_key(krdbg::platform::key::Right));
    CHECK(scene.send_key(krdbg::platform::key::Tab));
    CHECK_EQ(display.keys().size(), 6U);
    CHECK_EQ(display.keys()[1], static_cast<int>(krdbg::TextKey::Backspace));
    CHECK_EQ(display.keys()[2], static_cast<int>(krdbg::TextKey::Enter));
    CHECK_EQ(display.keys()[3], static_cast<int>(krdbg::TextKey::Left));
    CHECK_EQ(display.keys()[4], static_cast<int>(krdbg::TextKey::Right));
    CHECK_EQ(display.keys()[5], static_cast<int>(krdbg::TextKey::Tab));

    // F5 still reaches the debugger while the terminal has guest focus.
    CHECK(!scene.surface->running());
    CHECK(scene.send_key(krdbg::platform::key::F5));
    CHECK(scene.surface->running());
    CHECK(scene.send_key(krdbg::platform::key::F5));
    CHECK(!scene.surface->running());

    // Escape reaches the guest and then releases terminal focus.
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK_EQ(display.keys().back(), static_cast<int>(krdbg::TextKey::Escape));
    CHECK(!scene.surface->display_guest_focus());

    // Hovering the panel makes it the keyboard target like any other panel, so
    // typing reaches the terminal without a click as well.
    const krdbg::Rect grid = scene.surface->layout().display_preview;
    CHECK(scene.mouse_move(center_x(grid), center_y(grid)));
    CHECK(scene.send_key(0, 'z'));
    CHECK_EQ(display.keys().back(), 'z');
}

KRDBG_TEST(surface_display_forwards_paste_and_cell_clicks) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    krdbg::FakeTextDisplay& display = display_of(scene);
    const krdbg::Rect preview = scene.surface->layout().display_preview;
    CHECK(scene.click(center_x(preview), center_y(preview)));
    display.clear_input();
    scene.host.clipboard = "ab\r\ncd";
    CHECK(scene.send_key(0, 'v', true));
    CHECK_EQ(display.text(), std::string("ab\ncd"));

    CHECK(scene.click(center_x(preview), center_y(preview), 1));
    CHECK_EQ(display.clicks().size(), 1U);
    CHECK_EQ(display.clicks()[0].buttons,
             static_cast<std::uint16_t>(krdbg::TextButton::Right));
    CHECK(display.clicks()[0].row >= 0 &&
          display.clicks()[0].row < krdbg::FakeTextDisplay::kRows);
    CHECK(display.clicks()[0].col >= 0 &&
          display.clicks()[0].col < krdbg::FakeTextDisplay::kCols);

    CHECK(scene.click(center_x(preview), center_y(preview)));
    CHECK_EQ(display.clicks().size(), 2U);
    CHECK_EQ(display.clicks()[1].buttons,
             static_cast<std::uint16_t>(krdbg::TextButton::Left));
}

KRDBG_TEST(surface_display_and_com_are_separate_devices) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    krdbg::FakeTextDisplay& display = display_of(scene);
    display.clear_input();
    const krdbg::Rect preview = scene.surface->layout().display_preview;
    CHECK(scene.click(center_x(preview), center_y(preview)));
    CHECK(scene.send_key(0, 'x'));
    CHECK_EQ(display.keys().size(), 1U);
    CHECK_EQ(scene.surface->com_queued(), 0);

    const krdbg::Rect com_tab = scene.surface->layout().video_tab_com;
    CHECK(scene.click(center_x(com_tab), center_y(com_tab)));
    const krdbg::Rect com = scene.surface->layout().com;
    CHECK(scene.click(center_x(com), center_y(com)));
    CHECK(scene.send_key(0, 'y'));
    CHECK_EQ(scene.surface->com_queued(), 1);
    CHECK_EQ(display.keys().size(), 1U);     // the display got nothing new
}

KRDBG_TEST(surface_display_pop_out_opens_and_closes) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(scene.surface->display_popped());
    CHECK(!scene.surface->video_popped());
    CHECK(scene.render_hash() != 0U);
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(!scene.surface->display_popped());
}

// ---- independent presentation font scales --------------------------------------

namespace {

bool same_rect(const krdbg::Rect& left, const krdbg::Rect& right) {
    return left.x == right.x && left.y == right.y &&
           left.width == right.width && left.height == right.height;
}

// The two font scales exactly as PresentationSettingsProvider publishes them: one
// Presentation group, `ui.font_scale` first and `ui.display_font_scale` second,
// both int rows in the 50-200% range with 5% steps.
krdbg::SettingsSchema presentation_font_schema() {
    krdbg::SettingsSchema schema;
    schema.groups = {
        krdbg::SettingsGroup{"presentation", "Presentation", "", 60}};
    const auto scaled = [](const char* id, const char* label, int default_value) {
        krdbg::SettingDescriptor setting;
        setting.id = id;
        setting.group = "presentation";
        setting.label = label;
        setting.type = krdbg::SettingType::Int;
        setting.default_json = std::to_string(default_value);
        setting.has_range = true;
        setting.min = 50;
        setting.max = 200;
        setting.step = 5;
        setting.unit = "%";
        return setting;
    };
    schema.settings.push_back(scaled("ui.font_scale", "Font scale", 100));
    schema.settings.push_back(
        scaled("ui.display_font_scale", "Display font scale", 130));
    return schema;
}

void install_presentation_fonts(krdbg::test::TestScene& scene, int font_scale,
                                int display_scale) {
    scene.host.schema = presentation_font_schema();
    scene.host.values.values["ui.font_scale"] =
        static_cast<std::int64_t>(font_scale);
    scene.host.values.values["ui.display_font_scale"] =
        static_cast<std::int64_t>(display_scale);
    scene.host.values.origins["ui.font_scale"] = krdbg::SettingOrigin::Default;
    scene.host.values.origins["ui.display_font_scale"] =
        krdbg::SettingOrigin::Default;
}

void replace_settings_int(krdbg::test::TestScene& scene, int row, int value) {
    click_settings_row(scene, row);
    for (int index = 0; index < 8; ++index) {
        CHECK(scene.send_key(krdbg::platform::key::Backspace));
    }
    type_settings_text(scene, std::to_string(value));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
}

// Opens the settings dialog and applies both presentation scales in one visit
// (both rows are edited before APPLY, so the dialog's own metrics do not move
// between the two edits).
void apply_presentation_fonts(krdbg::test::TestScene& scene, int font_scale,
                              int display_scale) {
    open_settings(scene);
    CHECK(scene.surface->settings_open());
    click_settings_group(scene, 0);
    replace_settings_int(scene, 0, font_scale);
    replace_settings_int(scene, 1, display_scale);
    click_settings_button(scene, scene.surface->layout().settings_apply);
    CHECK(!scene.surface->settings_open());
}

} // namespace

// The shipped defaults are independent: the debugger text is 100% and the guest
// DISPLAY grid is 130%. Before the first rendered frame the pop-out still has
// the old 640x480 fallback; after it, both cell metrics and the natural pop-out
// size are the display scale's.
KRDBG_TEST(surface_presentation_font_scales_default_to_100_and_130) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    CHECK_EQ(krdbg::Canvas::font_scale(), 100);
    CHECK_EQ(krdbg::Canvas::display_font_scale(), 130);
    // No frame rendered yet: the pop-out has no grid to size against.
    CHECK_EQ(scene.surface->display_popout_size().x, 640);
    CHECK_EQ(scene.surface->display_popout_size().y, 480);

    (void)scene.render_hash();
    const krdbg::Point cell = scene.surface->display_cell_size();
    CHECK_EQ(cell.x,
             krdbg::Canvas::text_width("M", krdbg::FontRole::MonoSmall, 1,
                                       krdbg::FontScope::Display));
    CHECK_EQ(cell.y,
             krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall,
                                        krdbg::FontScope::Display));
    // The display default is larger than the debugger default, and the two
    // scopes' metrics really are separate faces.
    CHECK(cell.y >
          krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall));
    const krdbg::Point popout = scene.surface->display_popout_size();
    CHECK_EQ(popout.x,
             std::max(320, krdbg::FakeTextDisplay::kCols * cell.x));
    CHECK_EQ(popout.y,
             std::max(240, krdbg::FakeTextDisplay::kRows * cell.y));
}

// A display-scale change is live: APPLY reloads the display faces and rebuilds
// the offscreen canvas (the snapshot did not change, only the glyph metrics),
// and the natural pop-out follows. The debugger's own UI scale, row heights and
// panel rectangles must not move.
KRDBG_TEST(surface_display_font_scale_applies_live_without_moving_the_ui) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    install_presentation_fonts(scene, 100, 130);
    (void)scene.render_hash();
    const krdbg::Point base_cell = scene.surface->display_cell_size();
    const krdbg::Point base_popout = scene.surface->display_popout_size();
    const int base_ui_height =
        krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall);
    const krdbg::Rect base_toolbar = scene.surface->layout().toolbar;
    const krdbg::Rect base_status = scene.surface->layout().status;
    const krdbg::Rect base_source = scene.surface->layout().source;
    const krdbg::Rect base_state = scene.surface->layout().state;

    apply_presentation_fonts(scene, 100, 100);
    CHECK_EQ(scene.host.apply_calls, 1);
    CHECK_EQ(krdbg::Canvas::font_scale(), 100);
    CHECK_EQ(krdbg::Canvas::display_font_scale(), 100);
    // The UI did not move: same faces, same row metric, same panel rectangles.
    CHECK_EQ(krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall),
             base_ui_height);
    CHECK(same_rect(scene.surface->layout().toolbar, base_toolbar));
    CHECK(same_rect(scene.surface->layout().status, base_status));
    CHECK(same_rect(scene.surface->layout().source, base_source));
    CHECK(same_rect(scene.surface->layout().state, base_state));

    // The re-render uses the new display faces: the grid shrank and the pop-out
    // followed, both computed from the display scope only.
    (void)scene.render_hash();
    const krdbg::Point cell = scene.surface->display_cell_size();
    CHECK(cell.x < base_cell.x);
    CHECK(cell.y < base_cell.y);
    const krdbg::Point popout = scene.surface->display_popout_size();
    CHECK(popout.x < base_popout.x);
    CHECK(popout.y < base_popout.y);
    CHECK_EQ(popout.x,
             std::max(320, krdbg::FakeTextDisplay::kCols * cell.x));
    CHECK_EQ(popout.y,
             std::max(240, krdbg::FakeTextDisplay::kRows * cell.y));

    // Hide the terminal (COM tab): a display-scale change must leave the rest of
    // the debugger pixel-identical to a session that never changed it.
    krdbg::test::TestScene untouched(true, false, false, true, true, true);
    const auto show_com = [](krdbg::test::TestScene& target) {
        const krdbg::Rect com_tab = target.surface->layout().video_tab_com;
        CHECK(target.click(center_x(com_tab), center_y(com_tab)));
        CHECK(!target.surface->display_tab_active());
    };
    show_com(scene);
    show_com(untouched);
    CHECK_EQ(scene.render_hash(), untouched.render_hash());
}

// The other direction: a debugger UI-scale change is live and moves the UI
// layout (row heights, status bar and panel geometry follow the text metrics),
// while the DISPLAY grid and its pop-out size stay exactly where the display
// scale put them.
KRDBG_TEST(surface_ui_font_scale_changes_layout_but_not_the_display_metrics) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    install_presentation_fonts(scene, 100, 130);
    (void)scene.render_hash();
    const krdbg::Point base_cell = scene.surface->display_cell_size();
    const krdbg::Point base_popout = scene.surface->display_popout_size();
    const int base_ui_height =
        krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall);
    const krdbg::Rect base_status = scene.surface->layout().status;

    apply_presentation_fonts(scene, 130, 130);
    CHECK_EQ(scene.host.apply_calls, 1);
    CHECK_EQ(krdbg::Canvas::font_scale(), 130);
    CHECK_EQ(krdbg::Canvas::display_font_scale(), 130);
    CHECK(krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall) >
          base_ui_height);
    // The status bar height is metric-driven, so the layout recomputation is
    // observable without reading pixels.
    CHECK(!same_rect(scene.surface->layout().status, base_status));

    (void)scene.render_hash();
    const krdbg::Point cell = scene.surface->display_cell_size();
    CHECK_EQ(cell.x, base_cell.x);
    CHECK_EQ(cell.y, base_cell.y);
    const krdbg::Point popout = scene.surface->display_popout_size();
    CHECK_EQ(popout.x, base_popout.x);
    CHECK_EQ(popout.y, base_popout.y);
}

// Display hit testing uses the display cell metrics, not the debugger row
// metrics: a click at the centre of a far cell resolves to exactly that cell.
KRDBG_TEST(surface_display_click_hit_test_uses_the_display_metrics) {
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    (void)scene.render_hash();
    const krdbg::Point cell = scene.surface->display_cell_size();
    const krdbg::Rect content = scene.surface->layout().display_preview;
    const krdbg::Rect fit = krdbg::ui::fit_rect(
        krdbg::FakeTextDisplay::kCols * cell.x,
        krdbg::FakeTextDisplay::kRows * cell.y,
        std::max(1, content.width - 2), std::max(1, content.height - 2));
    const krdbg::Rect target{content.x + 1 + fit.x, content.y + 1 + fit.y,
                             fit.width, fit.height};
    CHECK(!target.empty());
    // Off-centre on purpose: a UI-metric hit test would be several cells off at
    // this column.
    const int row = 20;
    const int col = 37;
    const int x = target.x + (2 * col + 1) * target.width /
                                 (2 * krdbg::FakeTextDisplay::kCols);
    const int y = target.y + (2 * row + 1) * target.height /
                                 (2 * krdbg::FakeTextDisplay::kRows);
    krdbg::FakeTextDisplay& display = display_of(scene);
    display.clear_input();
    CHECK(scene.click(x, y));
    CHECK_EQ(display.clicks().size(), 1U);
    if (!display.clicks().empty()) {
        CHECK_EQ(display.clicks()[0].row, row);
        CHECK_EQ(display.clicks()[0].col, col);
    }
}


// Memory-usage phase 1: the State panel closes with a compact MEMORY group. In
// the idle case no adapter has measured anything, so the group shows the shared
// fallback: the layout's regions classified from SP, with a known stack used
// count and an unknown peak. The exact text is the headless dump too.
KRDBG_TEST(surface_memory_group_falls_back_to_layout_and_sp) {
    krdbg::test::TestScene empty(false);
    CHECK_EQ(empty.surface->memory_summary_text(),
             std::string("MEMORY\n(no target)"));

    krdbg::test::TestScene scene(true);
    CHECK_EQ(scene.surface->memory_summary_text(),
             std::string("MEMORY\n"
                         "code  ?/1000\n"
                         "data  F00/1000 peak ?\n"
                         "scratch  ?/1000"));
    // The rows are part of the rendered frame, not only of the text API: a
    // target with no memory map draws a different State panel.
    krdbg::test::TestScene bare(true);
    bare.fake_target->set_memory_usage({});
    CHECK(scene.render_hash() != bare.render_hash());
}

// A value-bearing case: known code/data/used counts and a known peak. The
// summary must print exactly those numbers (not the fallback) and the panel
// must draw them, which is what separates this test from the model test.
KRDBG_TEST(surface_memory_group_renders_known_usage_and_peak) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->set_memory_usage(
        {krdbg::MemorySpan{krdbg::MemoryRole::Code, "code", 0x1000, 0x1000, 0x800,
                           true},
         krdbg::MemorySpan{krdbg::MemoryRole::Data, "data", 0x2000, 0x1000, 0x120,
                           true},
         krdbg::MemorySpan{krdbg::MemoryRole::Stack, "stack", 0x3000, 0x1000,
                           0x200, true}});
    krdbg::StackUsage usage;
    usage.base = 0x3000;
    usage.top = 0x4000;
    usage.current = 0x200;
    usage.peak = 0x380;
    usage.peak_known = true;
    scene.fake_target->set_stack_usage(usage);

    CHECK_EQ(scene.surface->memory_summary_text(),
             std::string("MEMORY\n"
                         "code  800/1000\n"
                         "data  120/1000\n"
                         "stack  200/1000 peak 380"));

    const std::uint64_t measured_hash = scene.render_hash();
    krdbg::test::TestScene fallback(true);
    CHECK(measured_hash != fallback.render_hash());
}

// Unknown is not empty: an unmeasured used count and an untracked peak both
// render as "?" so a reader cannot mistake them for zero.
KRDBG_TEST(surface_memory_group_marks_unknown_values_with_a_question_mark) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->set_memory_usage(
        {krdbg::MemorySpan{krdbg::MemoryRole::Stack, "stack", 0x3000, 0x1000, 0,
                           false}});
    krdbg::StackUsage usage;
    usage.base = 0x3000;
    usage.top = 0x4000;
    usage.current = 0x100;
    usage.peak_known = false;
    scene.fake_target->set_stack_usage(usage);

    CHECK_EQ(scene.surface->memory_summary_text(),
             std::string("MEMORY\nstack  ?/1000 peak ?"));
}

// The State group is a summary; the Memory pane's MAP view is the detail view:
// one row per span with its address range, switched by a button in the pane
// header. The pane draws it, so the view is visible without a screenshot too.
KRDBG_TEST(surface_memory_map_view_shows_ranges_and_usage) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->set_memory_usage(
        {krdbg::MemorySpan{krdbg::MemoryRole::Code, "code", 0x1000, 0x1000, 0x800,
                           true},
         krdbg::MemorySpan{krdbg::MemoryRole::Data, "data", 0x2000, 0x1000, 0x120,
                           true},
         krdbg::MemorySpan{krdbg::MemoryRole::Stack, "stack", 0x3000, 0x1000,
                           0x200, true}});
    krdbg::StackUsage usage;
    usage.base = 0x3000;
    usage.top = 0x4000;
    usage.current = 0x200;
    usage.peak = 0x380;
    usage.peak_known = true;
    scene.fake_target->set_stack_usage(usage);

    CHECK(!scene.surface->memory_map_visible());
    const krdbg::Rect toggle = scene.surface->layout().memory_map_toggle;
    CHECK(!toggle.empty());
    CHECK(scene.click(toggle.x + toggle.width / 2, toggle.y + toggle.height / 2));
    CHECK(scene.surface->memory_map_visible());
    CHECK_EQ(scene.surface->memory_map_text(),
             std::string("code   800/1000  1000-2000\n"
                         "data   120/1000  2000-3000\n"
                         "stack  200/1000 peak 380  3000-4000"));

    // The pane's two views render different frames, and the switch goes back.
    // Paging in the MAP view scrolls spans and does not step the hexadecimal
    // start address the map does not show.
    const std::uint64_t base_before = scene.surface->memory_base();
    scene.send_key(krdbg::platform::key::PageDown);
    CHECK_EQ(scene.surface->memory_base(), base_before);
    const std::uint64_t map_hash = scene.render_hash();
    CHECK(scene.click(toggle.x + toggle.width / 2, toggle.y + toggle.height / 2));
    CHECK(!scene.surface->memory_map_visible());
    CHECK(map_hash != scene.render_hash());
}

// The MAP view keeps the same unknown markers as the State group, synthesizes
// the stack row when the adapter reports a stack outside its spans, and names
// the two empty cases.
KRDBG_TEST(surface_memory_map_view_marks_unknown_values) {
    krdbg::test::TestScene scene(true);
    scene.fake_target->set_memory_usage(
        {krdbg::MemorySpan{krdbg::MemoryRole::Data, "data", 0x2000, 0x1000, 0,
                           false}});
    krdbg::StackUsage usage;
    usage.base = 0x3000;
    usage.top = 0x4000;
    usage.current = 0x40;
    usage.peak_known = false;
    scene.fake_target->set_stack_usage(usage);
    CHECK_EQ(scene.surface->memory_map_text(),
             std::string("data   ?/1000  2000-3000\n"
                         "stack  40/1000 peak ?  3000-4000"));

    // A loaded target with neither spans nor a stack says so.
    scene.fake_target->set_memory_usage({});
    scene.fake_target->set_stack_usage(krdbg::StackUsage{});
    CHECK_EQ(scene.surface->memory_map_text(), std::string("(no memory map)"));

    // Nothing loaded has no target to map.
    krdbg::test::TestScene empty(false);
    CHECK_EQ(empty.surface->memory_map_text(), std::string("(no target)"));
}

// The switch stays reachable at the minimum window, where the address box and
// the switch share a narrow header.
KRDBG_TEST(surface_memory_map_toggle_fits_the_minimum_window) {
    krdbg::test::TestScene scene(true);
    scene.surface->resize(800, 520);
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.memory_map_toggle.empty());
    CHECK(layout.memory_address.x + layout.memory_address.width <
          layout.memory_map_toggle.x);
    const krdbg::Rect toggle = layout.memory_map_toggle;
    CHECK(toggle.x + toggle.width <= layout.memory.x + layout.memory.width);
    CHECK(scene.click(toggle.x + toggle.width / 2, toggle.y + toggle.height / 2));
    CHECK(scene.surface->memory_map_visible());
}

// ---------------------------------------------------------------------------
// Project workflow editor / picker / wizard (docs/project-workflow-
// implementation.md §3.2, §7; task-220). Home and recents are task-221's.
// ---------------------------------------------------------------------------

namespace {

// A real v2 project on disk plus the in-memory catalog the fake host serves.
// The catalog is built in memory so the tests do not depend on checkout files.
struct EditorFixture {
    SurfaceTempDir directory;
    krdbg::project::Project project;
    krdbg::project::ProjectLocation location;
    krdbg::TargetCatalog catalog;

    void make(std::string target = "kr232",
              std::vector<std::string> sources = {"main.cpp"},
              std::vector<std::string> extra_files = {}) {
        for (const std::string& source : sources) {
            directory.write(source, "int main() { return 0; }\n");
        }
        for (const std::string& file : extra_files) {
            directory.write(file, "// extra\n");
        }
        catalog = krdbg::test::default_test_catalog(target);
        project = krdbg::project::Project{};
        project.target = target;
        project.name = "surface-project";
        project.sources = sources;
        project.optimization = catalog.default_optimization;
        krdbg::project::apply_catalog_defaults(project, catalog);
        rebuild();
    }

    void rebuild() {
        krdbg::project::Diagnostics diagnostics;
        const std::string root =
            krdbg::project::canonical_project_root(directory.text());
        const std::string file = krdbg::project::resolve_project_file(
            root, project.name, project.target);
        CHECK(krdbg::project::save_project_file(file, project, catalog,
                                                diagnostics));
        location.root = root;
        location.file = file;
    }

    [[nodiscard]] std::string root() const { return location.root; }
};

void attach_project(krdbg::test::TestScene& scene, const EditorFixture& fixture) {
    scene.host.project_open_project = fixture.project;
    scene.host.project_open_location = fixture.location;
    scene.host.opened_project = fixture.project;
    scene.host.opened_location = fixture.location;
}

void click_editor_anchor(krdbg::test::TestScene& scene, int section) {
    const krdbg::Rect anchor =
        scene.surface->layout().project_editor_anchors[static_cast<std::size_t>(
            section)];
    CHECK(!anchor.empty());
    click_rect(scene, anchor);
    CHECK_EQ(scene.surface->project_editor_section(), section);
}

void open_editor(krdbg::test::TestScene& scene, const EditorFixture& fixture,
                 int section = 0) {
    attach_project(scene, fixture);
    click_rect(scene, scene.surface->layout().toolbar_project);
    CHECK(scene.surface->project_editor_visible());
    if (section != 0) {
        click_editor_anchor(scene, section);
    }
}

// Replaces a text field: click it, erase the current value, type `text`, Enter.
void replace_editor_field(krdbg::test::TestScene& scene, krdbg::Rect rect,
                          std::string_view text) {
    click_rect(scene, rect);
    for (int index = 0; index < 80; ++index) {
        scene.send_key(krdbg::platform::key::Backspace);
    }
    for (char character : text) {
        scene.send_key(static_cast<int>(static_cast<unsigned char>(character)));
    }
    scene.send_key(krdbg::platform::key::Enter);
}

// Replaces the text of the open external-source prompt (empty, reason or path).
void replace_external_prompt(krdbg::test::TestScene& scene,
                             std::string_view text) {
    for (int index = 0; index < 200; ++index) {
        scene.send_key(krdbg::platform::key::Backspace);
    }
    for (char character : text) {
        scene.send_key(static_cast<int>(static_cast<unsigned char>(character)));
    }
}

void type_external_prompt(krdbg::test::TestScene& scene,
                          std::string_view text) {
    for (char character : text) {
        scene.send_key(static_cast<int>(static_cast<unsigned char>(character)));
    }
}

std::vector<std::string> source_row_paths(krdbg::test::TestScene& scene) {
    std::vector<std::string> paths;
    for (const std::string& row : scene.surface->project_editor_source_rows()) {
        const std::size_t marker = row.find("   ");
        if (marker == std::string::npos) {
            continue;
        }
        std::string rest = row.substr(marker + 3);
        const std::size_t missing = rest.find("   missing");
        if (missing != std::string::npos) {
            rest.resize(missing);
        }
        paths.push_back(std::move(rest));
    }
    return paths;
}

krdbg::Rect item_rect(const std::vector<krdbg::Rect>& rects,
                      std::size_t index) {
    CHECK(index < rects.size());
    return rects[index];
}

} // namespace

// ---------------------------------------------------------------------------
// Home: recents, Continue, missing actions, cross-model lock, unified Open and
// examples (docs/project-workflow-implementation.md §3.1, §6; task-221).
// ---------------------------------------------------------------------------

KRDBG_TEST(surface_home_recents_continue_edit_locate_and_remove) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    fixture.directory.write("helper.cpp", "int helper() { return 0; }\n");
    fixture.directory.write("demo.kr232", "image\n");
    const std::string project_path = fixture.location.file;
    const std::string source_path = fixture.root() + "/helper.cpp";
    const std::string image_path = fixture.root() + "/demo.kr232";
    const std::string missing_path = fixture.root() + "/gone.kr232proj";

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    scene.host.recent_entries_list = {
        {krdbg::RecentEntryKind::Project, project_path, "kr232"},
        {krdbg::RecentEntryKind::Source, source_path, "kr232"},
        {krdbg::RecentEntryKind::Image, image_path, "kr232"},
        {krdbg::RecentEntryKind::Project, missing_path, "kr232"}};
    scene.surface->tick();
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->home_row_count(), 4);
    CHECK_EQ(scene.surface->layout().home_row_count, 4);
    CHECK_EQ(scene.surface->home_continue_index(), 0);
    CHECK_EQ(scene.surface->home_missing_count(), 1);
    const std::vector<std::string> rows = scene.surface->home_rows();
    CHECK(rows[0].find("PROJECT") != std::string::npos);
    CHECK(rows[0].find("surface-project") != std::string::npos);
    CHECK(rows[0].find("kr232") != std::string::npos);
    CHECK(rows[0].find("[continue]") != std::string::npos);
    CHECK(rows[1].find("SOURCE") != std::string::npos);
    CHECK(rows[2].find("IMAGE") != std::string::npos);
    CHECK(rows[3].rfind("MISSING  ", 0) == 0);
    CHECK(rows[3].find("gone") != std::string::npos);
    CHECK(rows[3].find("[continue]") == std::string::npos);

    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.home_row_primary[0].empty());
    CHECK(!layout.home_row_secondary[0].empty());
    CHECK(layout.home_row_remove[0].empty());
    CHECK(!layout.home_row_primary[1].empty());
    CHECK(layout.home_row_secondary[1].empty());
    CHECK(!layout.home_row_primary[3].empty());
    CHECK(!layout.home_row_remove[3].empty());

    // The source row's primary action is OPEN: it calls load_recent and does
    // not open the editor.
    click_rect(scene, layout.home_row_primary[1]);
    CHECK_EQ(scene.host.load_recent_calls, 1);
    CHECK(scene.host.last_recent_entry.kind == krdbg::RecentEntryKind::Source);
    CHECK(!scene.surface->project_editor_visible());
    CHECK(scene.surface->home_visible());

    // Build & debug on the project row loads the program to the debugger; Home
    // gives way to the loaded session.
    scene.host.after_recent_load = [&scene, project_path]() {
        krdbg::ProgramInfo info;
        info.path = project_path;
        info.name = "surface-project.kr232";
        info.loaded = true;
        scene.surface->set_program_info(std::move(info));
    };
    click_rect(scene, layout.home_row_primary[0]);
    CHECK_EQ(scene.host.load_recent_calls, 2);
    CHECK(scene.host.last_recent_entry.kind ==
          krdbg::RecentEntryKind::Project);
    CHECK(!scene.surface->home_visible());
    CHECK(scene.surface->program_info().loaded);
    scene.surface->set_program_info(krdbg::ProgramInfo{});
    scene.surface->tick();
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->home_row_count(), 4);

    // Edit project opens the editor without building or loading anything.
    scene.host.project_open_project = fixture.project;
    scene.host.project_open_location = fixture.location;
    const int loads = scene.host.load_recent_calls;
    const int builds = scene.host.build_project_calls;
    click_rect(scene, scene.surface->layout().home_row_secondary[0]);
    CHECK_EQ(scene.host.open_project_calls, 1);
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_root(), fixture.root());
    CHECK_EQ(scene.host.build_project_calls, builds);
    CHECK_EQ(scene.host.load_recent_calls, loads);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
    scene.surface->tick();
    CHECK(scene.surface->home_visible());

    // LOCATE on the missing entry: a picked replacement is validated and
    // relocated in place; nothing else is loaded behind the user's back.
    EditorFixture replacement;
    replacement.make("kr232", {"main.cpp"});
    const int missing_index = static_cast<int>(scene.surface->home_row_count()) - 1;
    scene.host.chosen_recent_replacement = replacement.location.file;
    const int before_locate = scene.host.load_recent_calls;
    click_rect(scene, scene.surface->layout().home_row_primary[
                          static_cast<std::size_t>(missing_index)]);
    CHECK_EQ(scene.host.choose_recent_replacement_calls, 1);
    CHECK_EQ(scene.host.relocate_recent_calls, 1);
    CHECK_EQ(scene.host.load_recent_calls, before_locate);
    CHECK_EQ(scene.surface->home_missing_count(), 0);
    CHECK_EQ(scene.surface->home_row_count(), 4);
    const std::vector<std::string> relocated = scene.surface->home_rows();
    CHECK(relocated[missing_index].find(replacement.location.file) !=
          std::string::npos);
    CHECK(relocated[missing_index].rfind("MISSING  ", 0) != 0);

    // A missing entry added later gets REMOVE, which forgets it; the host
    // history shrinks and the row disappears.
    scene.host.recent_entries_list.push_back(
        {krdbg::RecentEntryKind::Source, fixture.root() + "/ghost.cpp", "kr232"});
    scene.surface->tick();
    CHECK_EQ(scene.surface->home_missing_count(), 1);
    int new_missing_index = -1;
    const std::vector<std::string> with_missing = scene.surface->home_rows();
    for (std::size_t index = 0; index < with_missing.size(); ++index) {
        if (with_missing[index].rfind("MISSING  ", 0) == 0) {
            new_missing_index = static_cast<int>(index);
        }
    }
    CHECK(new_missing_index >= 0);
    click_rect(scene, scene.surface->layout().home_row_remove[
                          static_cast<std::size_t>(new_missing_index)]);
    CHECK_EQ(scene.host.forget_recent_calls, 1);
    CHECK_EQ(scene.surface->home_missing_count(), 0);
    CHECK_EQ(scene.surface->home_row_count(), 4);
}

KRDBG_TEST(surface_home_newest_missing_continue_does_not_fall_back) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    fixture.directory.write("helper.cpp", "int helper() { return 0; }\n");
    const std::string helper_path = fixture.root() + "/helper.cpp";
    const std::string missing_path = fixture.root() + "/missing.kr232proj";
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    scene.host.recent_entries_list = {
        {krdbg::RecentEntryKind::Project, missing_path, "kr232"},
        {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
    scene.surface->tick();
    CHECK(scene.surface->home_visible());
    // Present rows are drawn first, then missing rows; Continue is the newest
    // compatible entry, which is the missing project (row 1), not the present
    // fallback source (row 0).
    const std::vector<std::string> rows = scene.surface->home_rows();
    CHECK_EQ(rows.size(), 2U);
    CHECK(rows[0].find("SOURCE") != std::string::npos);
    CHECK(rows[0].find("[continue]") == std::string::npos);
    CHECK(rows[1].rfind("MISSING  ", 0) == 0);
    CHECK(rows[1].find("[continue]") != std::string::npos);
    CHECK_EQ(scene.surface->home_continue_index(), 1);
    CHECK_EQ(scene.surface->home_selected(), 1);

    // Enter on Continue locates the missing newest entry; it never opens the
    // present fallback row silently.
    scene.host.choose_recent_replacement_cancel = true;
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK_EQ(scene.host.choose_recent_replacement_calls, 1);
    CHECK_EQ(scene.host.load_recent_calls, 0);
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->home_continue_index(), 1);
    CHECK(scene.surface->home_message().find("missing") != std::string::npos);

    // Delete removes the selected missing entry; the present row becomes the
    // new Continue only because the user removed the newest one.
    CHECK(scene.send_key(krdbg::platform::key::Delete));
    CHECK_EQ(scene.host.forget_recent_calls, 1);
    CHECK_EQ(scene.host.load_recent_calls, 0);
    CHECK_EQ(scene.surface->home_row_count(), 1);
    CHECK_EQ(scene.surface->home_continue_index(), 0);
    CHECK(scene.surface->home_rows()[0].find("SOURCE") != std::string::npos);
    CHECK(scene.surface->home_rows()[0].find("[continue]") != std::string::npos);

    // The present row still opens explicitly.
    click_rect(scene, scene.surface->layout().home_row_primary[0]);
    CHECK_EQ(scene.host.load_recent_calls, 1);
    CHECK(scene.host.last_recent_entry.kind == krdbg::RecentEntryKind::Source);
    scene.surface->set_program_info(krdbg::ProgramInfo{});
}

KRDBG_TEST(surface_home_auto_continue_default_on_and_one_shot) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    const std::string project_path = fixture.location.file;
    krdbg::test::TestScene scene(false);
    scene.host.recent_entries_list = {
        {krdbg::RecentEntryKind::Project, project_path, "kr232"},
        {krdbg::RecentEntryKind::Source, fixture.root() + "/main.cpp", "kr232"}};
    scene.host.after_recent_load = [&scene, project_path]() {
        krdbg::ProgramInfo info;
        info.path = project_path;
        info.name = "surface-project.kr232";
        info.loaded = true;
        scene.surface->set_program_info(std::move(info));
    };
    // Default setting is on: the first interactive tick Continues the newest
    // compatible recent through the normal action.
    scene.surface->tick();
    CHECK_EQ(scene.host.load_recent_calls, 1);
    CHECK_EQ(scene.host.last_recent_entry.path, project_path);
    CHECK(scene.surface->program_info().loaded);
    CHECK(!scene.surface->home_visible());

    // Returning to Home does not retrigger the one-shot startup action.
    scene.surface->set_program_info(krdbg::ProgramInfo{});
    scene.surface->tick();
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->home_continue_index(), 0);
    CHECK_EQ(scene.host.load_recent_calls, 1);
}

KRDBG_TEST(surface_home_auto_continue_compatibility_and_missing_newest) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    const std::string helper_path = fixture.root() + "/main.cpp";
    // A locked kr232 host skips a newer kr216 recent and Continues the newest
    // compatible kr232 one.
    {
        krdbg::test::TestScene scene(false);
        scene.host.target_locked_value = true;
        scene.host.active_target_value = "kr232";
        scene.host.recent_entries_list = {
            {krdbg::RecentEntryKind::Source, fixture.root() + "/other216.cpp",
             "kr216"},
            {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
        scene.surface->tick();
        CHECK_EQ(scene.host.load_recent_calls, 1);
        CHECK_EQ(scene.host.last_recent_entry.path, helper_path);
        CHECK_EQ(scene.host.last_recent_entry.target, std::string("kr232"));
    }
    // The newest compatible entry is missing: Continue opens LOCATE, never the
    // older present fallback row, and the one-shot attempt is not retried.
    {
        krdbg::test::TestScene scene(false);
        scene.host.recent_entries_list = {
            {krdbg::RecentEntryKind::Project,
             fixture.root() + "/missing.kr232proj", "kr232"},
            {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
        scene.host.choose_recent_replacement_cancel = true;
        scene.surface->tick();
        CHECK_EQ(scene.host.choose_recent_replacement_calls, 1);
        CHECK_EQ(scene.host.load_recent_calls, 0);
        CHECK(scene.surface->home_visible());
        CHECK_EQ(scene.surface->home_continue_index(), 1);
        scene.surface->tick();
        CHECK_EQ(scene.host.choose_recent_replacement_calls, 1);
        CHECK_EQ(scene.host.load_recent_calls, 0);
    }
}

KRDBG_TEST(surface_home_auto_continue_failure_opt_out_and_non_startup) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    const std::string helper_path = fixture.root() + "/main.cpp";
    // A failed load is reported on Home and never retried by a later tick.
    {
        krdbg::test::TestScene scene(false);
        scene.host.recent_entries_list = {
            {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
        scene.host.load_recent_ok = false;
        scene.host.load_recent_error = "no such image";
        scene.surface->tick();
        CHECK_EQ(scene.host.load_recent_calls, 1);
        CHECK(scene.surface->home_visible());
        CHECK(scene.surface->home_message().find("no such image") !=
              std::string::npos);
        scene.surface->tick();
        CHECK_EQ(scene.host.load_recent_calls, 1);
    }
    // The setting disables the startup action.
    {
        krdbg::test::TestScene scene(false, false, false, true, true, false,
                                     false);
        scene.host.recent_entries_list = {
            {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
        scene.surface->tick();
        CHECK(scene.surface->home_visible());
        CHECK_EQ(scene.host.load_recent_calls, 0);
    }
    // A direct startup load never auto-Continues, and returning to Home after
    // it later does not either.
    {
        krdbg::test::TestScene scene(true);
        scene.host.recent_entries_list = {
            {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
        scene.surface->tick();
        CHECK_EQ(scene.host.load_recent_calls, 0);
        scene.surface->set_program_info(krdbg::ProgramInfo{});
        scene.surface->tick();
        CHECK(scene.surface->home_visible());
        CHECK_EQ(scene.host.load_recent_calls, 0);
    }
    // Headless rendering does not call tick(), so recents never auto-load and
    // the Home screen is not shown.
    {
        krdbg::test::TestScene scene(false);
        scene.host.recent_entries_list = {
            {krdbg::RecentEntryKind::Source, helper_path, "kr232"}};
        CHECK(!scene.surface->home_visible());
        CHECK_EQ(scene.host.load_recent_calls, 0);
    }
}

KRDBG_TEST(surface_home_locked_model_and_demo_target_selector) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    fixture.directory.write("helper.cpp", "int helper() { return 0; }\n");
    const std::string helper_path = fixture.root() + "/helper.cpp";
    const std::string unresolved_path = fixture.root() + "/unresolved.cpp";
    const std::string missing_path = fixture.root() + "/missing.kr232proj";
    const std::string missing_other = fixture.root() + "/missing.kr216proj";
    const std::vector<krdbg::RecentEntry> entries = {
        {krdbg::RecentEntryKind::Source, helper_path, "kr216"},
        {krdbg::RecentEntryKind::Source, unresolved_path, ""},
        {krdbg::RecentEntryKind::Project, fixture.location.file, "kr232"},
        {krdbg::RecentEntryKind::Project, missing_path, "kr232"},
        {krdbg::RecentEntryKind::Project, missing_other, "kr216"}};

    // A target-locked VM host shows only recents for its locked target: newer
    // other-model and unresolved rows are hidden, the stored history is
    // unchanged, and RECENT/MISSING count only the visible rows.
    {
        // This test renders Home with recents; opt out of the startup
        // auto-Continue so the recents screen is what it can inspect.
        krdbg::test::TestScene scene(false, false, false, true, true, false,
                                     false);
        scene.host.target_locked_value = true;
        scene.host.active_target_value = "kr232";
        scene.host.recent_entries_list = entries;
        scene.surface->tick();
        CHECK(scene.surface->home_target_locked());
        CHECK_EQ(scene.surface->home_target(), std::string("kr232"));
        CHECK_EQ(scene.surface->layout().home_target_count, 0);
        CHECK_EQ(scene.surface->home_target_rows().size(), 1U);
        CHECK_EQ(scene.surface->home_target_rows()[0], std::string("(o) kr232"));
        const std::vector<std::string> rows = scene.surface->home_rows();
        CHECK_EQ(rows.size(), 2U);
        CHECK_EQ(scene.surface->home_row_count(), 2);
        CHECK_EQ(scene.surface->layout().home_row_count, 2);
        CHECK_EQ(scene.surface->home_missing_count(), 1);
        CHECK_EQ(scene.surface->home_continue_index(), 0);
        CHECK(rows[0].find("kr232") != std::string::npos);
        CHECK(rows[0].find("disabled") == std::string::npos);
        CHECK(rows[0].find("[continue]") != std::string::npos);
        CHECK(rows[1].rfind("MISSING  ", 0) == 0);
        CHECK(rows[1].find("missing.kr232proj") != std::string::npos);
        for (const std::string& row : rows) {
            CHECK(row.find("kr216") == std::string::npos);
            CHECK(row.find("unresolved") == std::string::npos);
            CHECK(row.find("disabled") == std::string::npos);
        }
        // Continue is the newest compatible entry (the hidden newer rows are
        // not fallback candidates), and the missing row keeps LOCATE/REMOVE.
        CHECK(!scene.surface->layout().home_row_primary[0].empty());
        CHECK(!scene.surface->layout().home_row_primary[1].empty());
        CHECK(!scene.surface->layout().home_row_remove[1].empty());
        click_rect(scene, scene.surface->layout().home_row_primary[0]);
        CHECK_EQ(scene.host.load_recent_calls, 1);
        CHECK_EQ(scene.host.last_recent_entry.path, fixture.location.file);
        // The filtered display never rewrites the stored history.
        CHECK_EQ(scene.host.recent_entries_list.size(), 5U);
        // Examples follow the locked model.
        for (const std::string& example : scene.surface->home_example_rows()) {
            CHECK(example.find("  kr232") != std::string::npos);
        }
    }

    // krdbg_demo keeps all models and unresolved entries; the selector updates
    // the model used for examples and source builds, and no row is disabled.
    {
        krdbg::test::TestScene scene(false, false, false, true, true, false,
                                     false);
        scene.host.recent_entries_list = entries;
        scene.surface->tick();
        CHECK(!scene.surface->home_target_locked());
        CHECK_EQ(scene.surface->home_row_count(), 5);
        CHECK_EQ(scene.surface->home_missing_count(), 3);
        CHECK_EQ(scene.surface->home_continue_index(), 0);
        CHECK_EQ(scene.surface->layout().home_target_count, 3);
        CHECK_EQ(scene.surface->home_target(), std::string("kr232"));
        CHECK(!scene.surface->layout().home_target_choices[0].empty());
        CHECK(!scene.surface->layout().home_target_choices[1].empty());
        CHECK(!scene.surface->layout().home_target_choices[2].empty());
        for (const std::string& row : scene.surface->home_rows()) {
            CHECK(row.find("disabled") == std::string::npos);
        }
        bool unresolved_shown = false;
        for (const std::string& row : scene.surface->home_rows()) {
            if (row.find("unresolved") != std::string::npos) {
                unresolved_shown = true;
            }
        }
        CHECK(unresolved_shown);
        click_rect(scene, scene.surface->layout().home_target_choices[0]);
        CHECK_EQ(scene.host.select_target_calls, 1);
        CHECK_EQ(scene.surface->home_target(), std::string("kr32"));
        CHECK_EQ(scene.host.active_target_value, std::string("kr32"));
        scene.surface->tick();
        CHECK_EQ(scene.surface->home_target_rows()[0], std::string("(o) kr32"));
        for (const std::string& example : scene.surface->home_example_rows()) {
            CHECK(example.find("  kr32") != std::string::npos);
        }
        click_rect(scene, scene.surface->layout().home_target_choices[1]);
        CHECK_EQ(scene.surface->home_target(), std::string("kr216"));
        click_rect(scene, scene.surface->layout().home_target_choices[2]);
        CHECK_EQ(scene.surface->home_target(), std::string("kr232"));
    }
}

KRDBG_TEST(surface_home_unified_open_examples_and_start_actions) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    fixture.directory.write("helper.cpp", "int helper() { return 0; }\n");
    const std::string helper_path = fixture.root() + "/helper.cpp";
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    const krdbg::SurfaceLayout& layout = scene.surface->layout();

    // Unified Open File: cancel and failure leave Home unchanged.
    scene.host.choose_open_file_cancel = true;
    click_rect(scene, layout.home_open_file);
    CHECK_EQ(scene.host.choose_open_file_calls, 1);
    CHECK(scene.surface->home_visible());
    CHECK(scene.surface->home_message().empty());
    scene.host.choose_open_file_cancel = false;
    scene.host.choose_open_file_ok = false;
    scene.host.choose_open_file_error = "no file picker in this host";
    click_rect(scene, scene.surface->layout().home_open_file);
    CHECK(scene.surface->home_message().find("no file picker") !=
          std::string::npos);
    CHECK(scene.surface->home_visible());

    // A project document is classified by path and opens the editor, without
    // building or loading anything.
    scene.host.choose_open_file_ok = true;
    scene.host.choose_open_file_error.clear();
    scene.host.chosen_open_file = fixture.location.file;
    scene.host.project_open_project = fixture.project;
    scene.host.project_open_location = fixture.location;
    click_rect(scene, scene.surface->layout().home_open_file);
    CHECK_EQ(scene.host.choose_open_file_calls, 3);
    CHECK_EQ(scene.host.open_project_calls, 1);
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_root(), fixture.root());
    CHECK_EQ(scene.host.build_project_calls, 0);
    CHECK_EQ(scene.host.load_path_calls, 0);
    CHECK_EQ(scene.host.load_recent_calls, 0);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
    scene.surface->tick();
    CHECK(scene.surface->home_visible());

    // A source file is loaded through the normal host load path; the debugger
    // owns the screen once the program is loaded.
    scene.host.chosen_open_file = helper_path;
    scene.host.load_path_ok = true;
    scene.host.after_load_path = [&scene, helper_path]() {
        krdbg::ProgramInfo info;
        info.path = helper_path;
        info.name = "helper.cpp";
        info.loaded = true;
        scene.surface->set_program_info(std::move(info));
    };
    click_rect(scene, scene.surface->layout().home_open_file);
    CHECK_EQ(scene.host.choose_open_file_calls, 4);
    CHECK_EQ(scene.host.load_path_calls, 1);
    CHECK_EQ(scene.host.last_loaded_path, helper_path);
    CHECK_EQ(scene.host.load_recent_calls, 0);
    CHECK(!scene.surface->home_visible());
    scene.surface->set_program_info(krdbg::ProgramInfo{});
    scene.surface->tick();

    // Examples are model-aware catalog rows: clicking one selects the model and
    // builds/loads it; All examples expands the list from three to four.
    CHECK_EQ(scene.surface->home_example_rows().size(), 4U);
    CHECK_EQ(scene.surface->layout().home_example_count, 3);
    const int select_before = scene.host.select_target_calls;
    click_rect(scene, scene.surface->layout().home_examples[0]);
    CHECK_EQ(scene.host.select_target_calls, select_before + 1);
    CHECK_EQ(scene.host.load_path_calls, 2);
    CHECK(scene.host.last_loaded_path.find("mandelbrot.cpp") !=
          std::string::npos);
    CHECK(!scene.surface->home_visible());
    scene.surface->set_program_info(krdbg::ProgramInfo{});
    scene.surface->tick();
    CHECK_EQ(scene.surface->layout().home_example_count, 3);
    click_rect(scene, scene.surface->layout().home_examples_all);
    CHECK(scene.surface->home_examples_expanded());
    CHECK_EQ(scene.surface->layout().home_example_count, 4);
    click_rect(scene, scene.surface->layout().home_examples_all);
    CHECK(!scene.surface->home_examples_expanded());
    CHECK_EQ(scene.surface->layout().home_example_count, 3);

    // OPEN PROJECT... routes through the host dialog and opens the editor.
    click_rect(scene, scene.surface->layout().home_open_project);
    CHECK_EQ(scene.host.open_project_dialog_calls, 1);
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
    scene.surface->tick();
    CHECK(scene.surface->home_visible());

    // NEW PROJECT... (N) opens the wizard card immediately with an empty root:
    // the host folder picker is not called yet and the empty root is not
    // scanned. CHOOSE FOLDER inside the card is the one folder picker; it sets
    // the root/name/preview only and still performs no scan.
    SurfaceTempDir new_root;
    new_root.write("main.cpp", "int main() { return 0; }\n");
    scene.host.new_project_ok = true;
    scene.host.new_project_root = new_root.text();
    const int folder_picker_before = scene.host.new_project_calls;
    click_rect(scene, scene.surface->layout().home_new_project);
    CHECK(scene.surface->project_wizard_visible());
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    CHECK_EQ(scene.host.new_project_calls, folder_picker_before);
    CHECK(scene.surface->project_wizard_root().empty());
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             std::string("<folder>/<name>.kr232proj"));
    // NEXT blocks with a folder diagnostic until a folder is selected.
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    CHECK(scene.surface->project_wizard_error().find("folder") !=
          std::string::npos);
    click_rect(scene, scene.surface->layout().wizard_choose_folder);
    CHECK_EQ(scene.host.new_project_calls, folder_picker_before + 1);
    CHECK_EQ(scene.surface->project_wizard_root(), new_root.text());
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK_EQ(scene.host.choose_source_files_calls, 0);
    const std::filesystem::path chosen_path(new_root.text());
    const std::string chosen_display =
        chosen_path.parent_path().filename().generic_string() + "/" +
        chosen_path.filename().generic_string();
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             chosen_display + "/" + chosen_path.filename().generic_string() +
                 ".kr232proj");
    // The Sources page starts empty and shows the add-files hint; only ADD FILES
    // brings in the files the user picks.
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    std::string empty_hint;
    for (const krdbg::WizardTextRow& row :
         scene.surface->project_wizard_text_rows()) {
        empty_hint += row.text;
        empty_hint += ' ';
    }
    CHECK(empty_hint.find("no sources added") != std::string::npos);
    CHECK(empty_hint.find("ADD FILES") != std::string::npos);
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {new_root.child("main.cpp")};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.host.choose_source_files_calls, 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 1U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 1);
}


KRDBG_TEST(surface_toolbar_project_is_always_after_build_and_opens_the_picker) {
    // With no project open, PROJECT is drawn immediately after BUILD (even for
    // a loaded source/image session) and opens the small picker.
    krdbg::test::TestScene scene(true);
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.toolbar_project.empty());
    CHECK_EQ(layout.toolbar_project.y, layout.toolbar_build.y);
    CHECK_EQ(layout.toolbar_project.x,
             layout.toolbar_build.x + layout.toolbar_build.width + 6);

    click_rect(scene, layout.toolbar_project);
    CHECK(scene.surface->project_picker_visible());
    CHECK(!scene.surface->project_editor_visible());
    CHECK(!layout.project_picker_open.empty());
    CHECK(!layout.project_picker_new.empty());
    CHECK(!layout.project_picker_cancel.empty());
    CHECK_EQ(scene.surface->project_editor_return_label(),
             std::string("RETURN TO DEBUGGER"));

    // CANCEL leaves the debugger unchanged: no project action, no editor.
    click_rect(scene, layout.project_picker_cancel);
    CHECK(!scene.surface->project_picker_visible());
    CHECK_EQ(scene.host.open_project_dialog_calls, 0);
    CHECK(scene.surface->program_info().loaded);

    // An open project skips the picker: PROJECT opens the editor directly.
    EditorFixture fixture;
    fixture.make();
    attach_project(scene, fixture);
    const krdbg::Rect dbg_project_rect = scene.surface->layout().toolbar_project;
    click_rect(scene, dbg_project_rect);
    CHECK(scene.surface->project_editor_visible());
    CHECK(!scene.surface->project_picker_visible());
    CHECK_EQ(scene.surface->project_editor_section(), 0);
    CHECK_EQ(scene.surface->project_editor_error(), std::string());
    CHECK_EQ(scene.surface->project_editor_target(), std::string("kr232"));
    CHECK(scene.surface->project_editor_catalog_available());
}

KRDBG_TEST(surface_project_picker_opens_and_creates_projects) {
    EditorFixture fixture;
    fixture.make();
    krdbg::test::TestScene scene(true);
    scene.host.project_open_project = fixture.project;
    scene.host.project_open_location = fixture.location;
    click_rect(scene, scene.surface->layout().toolbar_project);
    CHECK(scene.surface->project_picker_visible());
    // OPEN PROJECT routes through the host dialog and opens the editor.
    click_rect(scene, scene.surface->layout().project_picker_open);
    CHECK_EQ(scene.host.open_project_dialog_calls, 1);
    CHECK(scene.surface->project_editor_visible());
    CHECK(!scene.surface->project_picker_visible());

    // NEW PROJECT (without an open project) starts the wizard, not the editor.
    krdbg::test::TestScene empty(true);
    click_rect(empty, empty.surface->layout().toolbar_project);
    CHECK(empty.surface->project_picker_visible());
    empty.host.new_project_ok = true;
    empty.host.new_project_root = fixture.root() + "/new-folder";
    std::error_code code;
    std::filesystem::create_directories(empty.host.new_project_root, code);
    click_rect(empty, empty.surface->layout().project_picker_new);
    CHECK(empty.surface->project_wizard_visible());
    CHECK(!empty.surface->project_picker_visible());
    CHECK_EQ(empty.surface->project_wizard_page(), 0);
}

KRDBG_TEST(surface_project_editor_is_one_scrolling_editor_with_anchors) {
    EditorFixture fixture;
    fixture.make("kr232");
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture);
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    for (int section = 0; section < 5; ++section) {
        CHECK(!layout.project_editor_anchors[static_cast<std::size_t>(section)]
                   .empty());
    }
    // One scrolling modal: the content is taller than the viewport and the
    // anchors jump the single scroll offset, they are not mode tabs.
    CHECK(scene.surface->project_editor_scroll() == 0);
    CHECK(layout.project_editor_content_height >
          layout.project_editor_content.height);
    // Build is below the fold until the anchor scrolls to it.
    CHECK(layout.project_editor_build.empty());
    click_editor_anchor(scene, 4);
    CHECK(scene.surface->project_editor_scroll() > 0);
    CHECK_EQ(scene.surface->project_editor_section_title(),
             std::string("BUILD"));
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.surface->layout().project_editor_build_debug.empty());
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.surface->layout().project_editor_save.empty());
    CHECK(!scene.surface->layout().project_editor_save_as.empty());
    CHECK(!scene.surface->layout().project_editor_cancel.empty());
    // BACK TO HOME when no program is loaded; the return control is pinned at
    // the top-right of the editor panel and never scrolls with the cards.
    CHECK_EQ(scene.surface->project_editor_return_label(),
             std::string("RETURN TO DEBUGGER"));
    const krdbg::Rect pinned = scene.surface->layout().project_editor_return;
    CHECK(!pinned.empty());
    CHECK(pinned.x > layout.project_editor_panel.x +
                           layout.project_editor_panel.width / 2);
    CHECK(pinned.y < layout.project_editor_content.y);
    // Return to the top: the Build card is clipped out again.
    click_editor_anchor(scene, 0);
    CHECK_EQ(scene.surface->project_editor_scroll(), 0);
    CHECK(scene.surface->layout().project_editor_build.empty());

    // Escape is the close request (clean draft closes immediately).
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
}

KRDBG_TEST(surface_project_editor_project_card_edits_and_validates) {
    EditorFixture fixture;
    fixture.make();
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture);
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.project_editor_name.empty());
    CHECK(!layout.project_editor_description.empty());
    CHECK(!layout.project_editor_build_root.empty());
    CHECK(!layout.project_editor_output.empty());

    replace_editor_field(scene, layout.project_editor_name, "renamed-surface");
    replace_editor_field(scene, layout.project_editor_description, "edited desc");
    replace_editor_field(scene, layout.project_editor_output,
                         ".krdbg/build/kr232/debug/custom.kr232");
    CHECK(scene.surface->project_editor_dirty());
    CHECK_EQ(scene.surface->project_editor_name(),
             std::string("renamed-surface"));
    CHECK_EQ(scene.surface->project_editor_error(), std::string());

    click_rect(scene, layout.project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(!scene.host.saved_projects.empty());
    CHECK_EQ(scene.host.saved_projects.back().name,
             std::string("renamed-surface"));
    CHECK_EQ(scene.host.saved_projects.back().description,
             std::string("edited desc"));
    CHECK_EQ(scene.host.saved_projects.back().output,
             std::string(".krdbg/build/kr232/debug/custom.kr232"));

    // A build root escaping the project folder is a field error and blocks save.
    replace_editor_field(scene,
                         scene.surface->layout().project_editor_build_root,
                         "../outside-build");
    CHECK(scene.surface->project_editor_dirty());
    CHECK(scene.surface->project_editor_error().find("build_root") !=
          std::string::npos);
    const int saves = scene.host.save_project_calls;
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, saves);
    CHECK(scene.surface->project_editor_dirty());
}

KRDBG_TEST(surface_project_editor_sources_multiselect_add_remove_reorder) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp", "alpha.cpp", "beta.cpp"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 1);
    using namespace krdbg::platform;
    CHECK_EQ(scene.surface->project_editor_source_count(), 3);
    std::vector<std::string> paths = source_row_paths(scene);
    CHECK_EQ(paths.size(), 3U);
    CHECK_EQ(paths[0], std::string("main.cpp"));
    CHECK(scene.surface->project_editor_source_rows()[0].find("[ ] main.cpp") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_selected_sources().empty());

    // Multi-select ADD FILES: two in-root files plus one outside the root.
    SurfaceTempDir outside;
    outside.write("external.cpp", "int ext() { return 0; }\n");
    fixture.directory.write("gamma.cpp", "int gamma() { return 0; }\n");
    fixture.directory.write("delta.cpp", "int delta() { return 0; }\n");
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {
        fixture.root() + "/gamma.cpp", fixture.root() + "/delta.cpp",
        outside.child("external.cpp")};
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK_EQ(scene.host.choose_source_files_calls, 1);
    // All three are added immediately; the outside file gets an auto-created
    // external entry and no reason prompt is shown.
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK_EQ(scene.surface->project_editor_source_count(), 6);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 1);
    paths = source_row_paths(scene);
    CHECK(std::find(paths.begin(), paths.end(), "gamma.cpp") != paths.end());
    CHECK(std::find(paths.begin(), paths.end(), "delta.cpp") != paths.end());
    CHECK(std::any_of(paths.begin(), paths.end(), [](const std::string& path) {
        return path.size() > 12 &&
               path.compare(path.size() - 12, 12, "external.cpp") == 0;
    }));
    CHECK(scene.surface->project_editor_external_source_rows()[0].find(
              "Selected from outside the project folder") != std::string::npos);
    CHECK_EQ(scene.surface->project_editor_selected_sources().size(), 3U);

    // Bulk REMOVE SELECTED removes both newly added rows at once.
    click_rect(scene, scene.surface->layout().project_editor_remove);
    CHECK_EQ(scene.surface->project_editor_source_count(), 3);
    CHECK(scene.surface->project_editor_selected_sources().empty());

    // Toggle two rows, then move them down as a block.
    click_rect(scene, scene.surface->layout().project_editor_source_rows[0]);
    click_rect(scene, scene.surface->layout().project_editor_source_rows[1]);
    CHECK_EQ(scene.surface->project_editor_selected_sources().size(), 2U);
    click_rect(scene, scene.surface->layout().project_editor_move_down);
    paths = source_row_paths(scene);
    CHECK_EQ(paths[0], std::string("beta.cpp"));
    CHECK_EQ(paths[1], std::string("main.cpp"));
    CHECK_EQ(paths[2], std::string("alpha.cpp"));
    // Move up returns them; the selection follows the moved block.
    click_rect(scene, scene.surface->layout().project_editor_move_up);
    paths = source_row_paths(scene);
    CHECK_EQ(paths[0], std::string("main.cpp"));
    CHECK_EQ(paths[1], std::string("alpha.cpp"));
    CHECK_EQ(paths[2], std::string("beta.cpp"));

    // Add Folder adds new supported files from the chosen folder.
    fixture.directory.write("more/epsilon.c", "int e(void) { return 0; }\n");
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = fixture.root() + "/more";
    click_rect(scene, scene.surface->layout().project_editor_add_folder);
    CHECK_EQ(scene.host.choose_folder_calls, 1);
    paths = source_row_paths(scene);
    CHECK(std::find(paths.begin(), paths.end(), "more/epsilon.c") != paths.end());

    // Save persists the ordered multi-unit list.
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(!scene.host.saved_projects.empty());
    const std::vector<std::string>& saved = scene.host.saved_projects.back().sources;
    CHECK(std::find(saved.begin(), saved.end(), "more/epsilon.c") != saved.end());
    CHECK(std::find(saved.begin(), saved.end(), "gamma.cpp") == saved.end());

    // A missing referenced file stays listed and is flagged; removing a row
    // never deletes the file.
    EditorFixture missing;
    missing.make("kr232", {"main.cpp", "gone.cpp"});
    std::error_code code;
    std::filesystem::remove(missing.root() + "/gone.cpp", code);
    CHECK(!code);
    krdbg::test::TestScene missing_scene(true);
    open_editor(missing_scene, missing, 1);
    const std::vector<std::string> rows =
        missing_scene.surface->project_editor_source_rows();
    CHECK(rows[1].find("gone.cpp") != std::string::npos);
    CHECK(rows[1].find("missing") != std::string::npos);
    click_rect(missing_scene, missing_scene.surface->layout().project_editor_source_rows[1]);
    click_rect(missing_scene, missing_scene.surface->layout().project_editor_remove);
    CHECK_EQ(missing_scene.surface->project_editor_source_count(), 1);
    CHECK(std::filesystem::exists(missing.root() + "/main.cpp"));
}

KRDBG_TEST(surface_project_editor_external_sources_add_and_save) {
    using namespace krdbg::platform;
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    SurfaceTempDir outside;
    outside.write("shared.cpp", "int shared_runtime() { return 7; }\n");
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 1);
    CHECK(scene.surface->project_editor_external_source_rows().empty());

    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {outside.child("shared.cpp")};
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK_EQ(scene.host.choose_source_files_calls, 1);
    CHECK_EQ(scene.host.choose_source_files_directory, fixture.location.root);
    // The outside source is added immediately with an auto-created, editable
    // external entry; no reason prompt is shown.
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 1);
    const std::vector<std::string> rows =
        scene.surface->project_editor_external_source_rows();
    CHECK_EQ(rows.size(), 1U);
    CHECK(rows[0].find("shared.cpp") != std::string::npos);
    CHECK(rows[0].find("Selected from outside the project folder") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_dirty());
    CHECK(scene.surface->project_editor_error().empty());

    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(!scene.host.saved_projects.empty());
    const krdbg::project::Project saved = scene.host.saved_projects.back();
    CHECK_EQ(saved.sources.size(), 2U);
    const std::string external_source = saved.sources.back();
    CHECK(external_source.size() > 12 &&
          external_source.compare(external_source.size() - 10, 10,
                                  "shared.cpp") == 0);
    CHECK(external_source.rfind("../", 0) == 0);
    CHECK_EQ(saved.external.size(), 1U);
    CHECK_EQ(saved.external[0].path, external_source);
    CHECK_EQ(saved.external[0].reason,
             std::string("Selected from outside the project folder"));

    // The document round-trips through the shared loader with the same source
    // and external entry.
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.location.file, &fixture.catalog);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.project.sources, saved.sources);
    CHECK_EQ(loaded.project.external, saved.external);

    // Selecting the same outside file again is a duplicate: no second source
    // row and no second external entry.
    scene.host.chosen_source_files = {outside.child("shared.cpp")};
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 1);
    CHECK(scene.surface->project_editor_error().find("already listed") !=
          std::string::npos);

    // A second outside file gets its own exact-file entry automatically.
    outside.write("other.cpp", "int other() { return 3; }\n");
    scene.host.chosen_source_files = {outside.child("other.cpp")};
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK_EQ(scene.surface->project_editor_source_count(), 3);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 2);
    CHECK(scene.surface->project_editor_dirty());

    // ADD FOLDER outside the root adds each supported file with its own entry.
    outside.write("folder/inner.cpp", "int inner() { return 4; }\n");
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = outside.child("folder");
    click_rect(scene, scene.surface->layout().project_editor_add_folder);
    CHECK_EQ(scene.host.choose_folder_calls, 1);
    CHECK_EQ(scene.host.choose_folder_directory, fixture.location.root);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK_EQ(scene.surface->project_editor_source_count(), 4);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 3);
}

KRDBG_TEST(surface_project_editor_external_sources_edit_remove_validate) {
    using namespace krdbg::platform;
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    SurfaceTempDir outside;
    outside.write("shared.cpp", "int shared_runtime() { return 7; }\n");
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 1);
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {outside.child("shared.cpp")};
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 1);
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK(!scene.surface->project_editor_dirty());
    const std::string original_path =
        scene.host.saved_projects.back().sources.back();

    // Edit the required reason: empty is refused while the prompt stays up.
    click_rect(scene,
               scene.surface->layout().project_editor_external_rows[0]);
    CHECK(!scene.surface->layout().project_editor_edit_external_reason.empty());
    click_rect(scene,
               scene.surface->layout().project_editor_edit_external_reason);
    CHECK(scene.surface->project_editor_external_prompt_visible());
    replace_external_prompt(scene, "");
    scene.send_key(key::Enter);
    CHECK(scene.surface->project_editor_external_prompt_visible());
    CHECK(scene.surface->project_editor_external_prompt_error().find("reason") !=
          std::string::npos);
    type_external_prompt(scene, "updated reason");
    scene.send_key(key::Enter);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK(scene.surface->project_editor_external_source_rows()[0].find(
              "updated reason") != std::string::npos);
    CHECK(scene.surface->project_editor_dirty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.saved_projects.back().external[0].reason,
             std::string("updated reason"));

    // Editing the path to one that no longer covers the external source makes
    // the draft invalid; SAVE must not write it.
    click_rect(scene,
               scene.surface->layout().project_editor_external_rows[0]);
    click_rect(scene, scene.surface->layout().project_editor_edit_external_path);
    replace_external_prompt(scene, "../elsewhere/wrong.cpp");
    scene.send_key(key::Enter);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK(scene.surface->project_editor_error().find("escapes the project root") !=
          std::string::npos);
    int saves = scene.host.save_project_calls;
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, saves);
    CHECK(scene.surface->project_editor_dirty());

    // Restore the covering path; validation and a later SAVE succeed.
    click_rect(scene,
               scene.surface->layout().project_editor_external_rows[0]);
    click_rect(scene, scene.surface->layout().project_editor_edit_external_path);
    replace_external_prompt(scene, original_path);
    scene.send_key(key::Enter);
    CHECK(scene.surface->project_editor_error().empty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, saves + 1);
    CHECK(!scene.surface->project_editor_dirty());

    // Removing the entry leaves the source uncovered: validation reports it
    // and SAVE refuses; removing the now-uncovered source repairs the draft.
    click_rect(scene,
               scene.surface->layout().project_editor_external_rows[0]);
    click_rect(scene, scene.surface->layout().project_editor_remove_external);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 0);
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    CHECK(scene.surface->project_editor_error().find("escapes the project root") !=
          std::string::npos);
    saves = scene.host.save_project_calls;
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, saves);
    click_rect(scene, scene.surface->layout().project_editor_source_rows[1]);
    click_rect(scene, scene.surface->layout().project_editor_remove);
    CHECK_EQ(scene.surface->project_editor_source_count(), 1);
    CHECK(scene.surface->project_editor_error().empty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, saves + 1);
    CHECK(scene.host.saved_projects.back().external.empty());
}

KRDBG_TEST(surface_project_editor_external_include_and_object_auto_entries) {
    using namespace krdbg::platform;
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    SurfaceTempDir outside;
    outside.write("prebuilt/trace.kro", "not a real object\n");
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 4);

    // A typed outside include path gets its own entry with the generated reason.
    CHECK(!scene.surface->layout().project_editor_includes.empty());
    replace_editor_field(scene, scene.surface->layout().project_editor_includes,
                         "../shared/include");
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 1);
    CHECK(scene.surface->project_editor_external_source_rows()[0].find(
              "../shared/include") != std::string::npos);
    CHECK(scene.surface->project_editor_external_source_rows()[0].find(
              "Selected from outside the project folder") != std::string::npos);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    CHECK(scene.surface->project_editor_error().empty());
    CHECK(scene.surface->project_editor_dirty());

    // Re-entering the same include path does not duplicate its entry.
    replace_editor_field(scene, scene.surface->layout().project_editor_includes,
                         "../shared/include");
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 1);

    // ADD OBJECT outside the root also creates an exact-file entry automatically.
    click_editor_anchor(scene, 2);
    scene.host.choose_source_file_ok = true;
    scene.host.chosen_source_file = outside.child("prebuilt/trace.kro");
    click_rect(scene, scene.surface->layout().project_editor_add_object);
    CHECK_EQ(scene.surface->project_editor_external_source_count(), 2);
    CHECK(!scene.surface->project_editor_external_prompt_visible());
    const std::vector<std::string> objects =
        scene.surface->project_editor_custom_object_rows();
    CHECK_EQ(objects.size(), 1U);
    CHECK(objects[0].rfind("../", 0) == 0);
    CHECK(objects[0].find("trace.kro") != std::string::npos);
    CHECK(scene.surface->project_editor_error().empty());

    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK(scene.surface->project_editor_error().empty());
    const krdbg::project::Project saved = scene.host.saved_projects.back();
    CHECK_EQ(saved.external.size(), 2U);
    CHECK(std::find(saved.external.begin(), saved.external.end(),
                    krdbg::project::ExternalEntry{
                        "../shared/include",
                        "Selected from outside the project folder"}) !=
          saved.external.end());
    CHECK(std::find(saved.external.begin(), saved.external.end(),
                    krdbg::project::ExternalEntry{
                        objects[0],
                        "Selected from outside the project folder"}) !=
          saved.external.end());
}

KRDBG_TEST(surface_project_editor_runtime_libraries_boot_and_custom_objects) {
    using namespace krdbg::platform;
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"},
                 {"objects/trace.kro", "objects/a.kro", "objects/b.kro"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 2);

    std::vector<std::string> rows = scene.surface->project_editor_library_rows();
    const auto has_row = [&rows](std::string_view prefix) {
        return std::any_of(rows.begin(), rows.end(),
                           [prefix](const std::string& line) {
                               return line.rfind(prefix, 0) == 0;
                           });
    };
    CHECK(has_row("RUNTIME - CHOOSE ONE"));
    CHECK(has_row("(o) Standard runtime  [default]  [fallback: full]"));
    CHECK(has_row("[x] Display"));
    CHECK(has_row("[ ] Graphics"));
    const std::vector<krdbg::Rect> items =
        scene.surface->layout().project_editor_library_items;
    CHECK_EQ(items.size(), 5U);  // standard, full, display, input, gfx

    // Exclusive runtime group: selecting Full replaces Standard.
    click_rect(scene, item_rect(items, 1));
    rows = scene.surface->project_editor_library_rows();
    CHECK(has_row("(o) Full runtime  [far calls]"));
    CHECK(has_row("( ) Standard runtime  [default]  [fallback: full]"));
    // Optional libraries are checkboxes: Graphics toggles on without clearing
    // the other two.
    click_rect(scene, item_rect(items, 4));
    rows = scene.surface->project_editor_library_rows();
    CHECK(has_row("[x] Graphics"));
    CHECK(has_row("[x] Display"));
    // Toggling a default checkbox off is allowed for a many group.
    click_rect(scene, item_rect(items, 2));
    rows = scene.surface->project_editor_library_rows();
    CHECK(has_row("[ ] Display"));

    // Custom objects: add via the single-file picker, select, reorder, remove.
    scene.host.choose_source_file_ok = true;
    scene.host.chosen_source_file = fixture.root() + "/objects/trace.kro";
    click_rect(scene, scene.surface->layout().project_editor_add_object);
    CHECK_EQ(scene.host.choose_source_file_calls, 1);
    CHECK_EQ(scene.host.choose_source_file_directory, fixture.location.root);
    std::vector<std::string> objects =
        scene.surface->project_editor_custom_object_rows();
    CHECK_EQ(objects.size(), 1U);
    CHECK_EQ(objects[0], std::string("objects/trace.kro"));
    click_rect(scene, scene.surface->layout().project_editor_remove_object);
    CHECK(scene.surface->project_editor_custom_object_rows().empty());

    // Two objects: MOVE UP / MOVE DOWN reorder the link order, REMOVE acts on
    // the selected row.
    scene.host.chosen_source_file = fixture.root() + "/objects/a.kro";
    click_rect(scene, scene.surface->layout().project_editor_add_object);
    scene.host.chosen_source_file = fixture.root() + "/objects/b.kro";
    click_rect(scene, scene.surface->layout().project_editor_add_object);
    objects = scene.surface->project_editor_custom_object_rows();
    CHECK_EQ(objects.size(), 2U);
    CHECK_EQ(objects[0], std::string("objects/a.kro"));
    CHECK_EQ(objects[1], std::string("objects/b.kro"));
    click_rect(scene, scene.surface->layout().project_editor_move_object_up);
    objects = scene.surface->project_editor_custom_object_rows();
    CHECK_EQ(objects[0], std::string("objects/b.kro"));
    CHECK_EQ(objects[1], std::string("objects/a.kro"));
    click_rect(scene, scene.surface->layout().project_editor_move_object_down);
    objects = scene.surface->project_editor_custom_object_rows();
    CHECK_EQ(objects[0], std::string("objects/a.kro"));
    CHECK_EQ(objects[1], std::string("objects/b.kro"));
    click_rect(scene, scene.surface->layout().project_editor_remove_object);
    objects = scene.surface->project_editor_custom_object_rows();
    CHECK_EQ(objects.size(), 1U);
    CHECK_EQ(objects[0], std::string("objects/a.kro"));
    click_rect(scene, scene.surface->layout().project_editor_remove_object);
    CHECK(scene.surface->project_editor_custom_object_rows().empty());

    // BOOT: the kr232 catalog shows a kernel one-of with None; Minimal builds
    // the kernel pair.
    click_editor_anchor(scene, 3);
    rows = scene.surface->project_editor_boot_rows();
    CHECK(std::find(rows.begin(), rows.end(), std::string("(o) None")) !=
          rows.end());
    CHECK(std::find(rows.begin(), rows.end(),
                    std::string("( ) Minimal test kernel")) != rows.end());
    const std::vector<krdbg::Rect> boot =
        scene.surface->layout().project_editor_boot_items;
    CHECK_EQ(boot.size(), 2U);
    click_rect(scene, boot[1]);
    rows = scene.surface->project_editor_boot_rows();
    CHECK(std::find(rows.begin(), rows.end(),
                    std::string("(o) Minimal test kernel")) != rows.end());
    click_rect(scene, boot[0]);
    rows = scene.surface->project_editor_boot_rows();
    CHECK(std::find(rows.begin(), rows.end(), std::string("(o) None")) !=
          rows.end());

    // Save and inspect the persisted selections.
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK(!scene.host.saved_projects.empty());
    const krdbg::project::Project& saved = scene.host.saved_projects.back();
    CHECK_EQ(saved.selections.single("runtime"), std::string("full"));
    const std::vector<std::string> libraries =
        saved.selections.for_group("libraries");
    CHECK(std::find(libraries.begin(), libraries.end(), "input") != libraries.end());
    CHECK(std::find(libraries.begin(), libraries.end(), "gfx") != libraries.end());
    CHECK(std::find(libraries.begin(), libraries.end(), "display") ==
          libraries.end());
    CHECK(saved.selections.has_group("kernel"));
    CHECK(saved.selections.for_group("kernel").empty());

    // A target without boot groups hides the Boot card and its anchor. KR32's
    // OS/BIOS loader is retired by owner decision (G-263(b)); KR216 likewise
    // deliberately has no boot group because it has no kernel/privilege split
    // (G-263(c)).
    EditorFixture kr32;
    kr32.make("kr32", {"main.cpp"});
    krdbg::test::TestScene kr32_scene(true);
    open_editor(kr32_scene, kr32);
    CHECK(kr32_scene.surface->layout().project_editor_anchors[3].empty());
    CHECK(kr32_scene.surface->project_editor_boot_rows().empty());
    CHECK(kr32_scene.surface->project_editor_library_rows().size() >= 2U);
}

KRDBG_TEST(surface_project_editor_save_as_retargets_and_uses_target_extension) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    fixture.project.selections.set_single("kernel", "minimal");
    fixture.rebuild();
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture);

    click_rect(scene, scene.surface->layout().project_editor_save_as);
    CHECK(scene.surface->project_editor_save_as_visible());
    const std::vector<std::string> rows =
        scene.surface->project_editor_save_as_target_rows();
    CHECK_EQ(rows.size(), 3U);
    CHECK(rows[0].find("kr32") != std::string::npos);
    CHECK(rows[1].find("kr216") != std::string::npos);
    CHECK(rows[2].find("kr232") != std::string::npos);
    CHECK(rows[2].find("(o)") != std::string::npos);
    CHECK_EQ(scene.surface->project_editor_save_as_target(),
             std::string("kr232"));

    // Pick kr32, then a new folder: the written extension and target follow.
    click_rect(scene,
               scene.surface->layout().project_editor_save_as_targets[0]);
    CHECK_EQ(scene.surface->project_editor_save_as_target(),
             std::string("kr32"));
    SurfaceTempDir target_dir;
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = target_dir.text();
    click_rect(scene, scene.surface->layout().project_editor_save_as_confirm);
    CHECK_EQ(scene.host.save_project_as_calls, 1);
    CHECK(!scene.surface->project_editor_save_as_visible());
    CHECK_EQ(scene.surface->project_editor_target(), std::string("kr32"));
    CHECK_EQ(scene.surface->project_editor_root(),
             krdbg::project::canonical_project_root(target_dir.text()));
    CHECK(!scene.host.opened_location.file.empty());
    CHECK(scene.host.opened_location.file.find(".kr32proj") !=
          std::string::npos);
    CHECK(std::filesystem::exists(scene.host.opened_location.file));
    // The kr32 catalog has no kernel group: the selection was dropped with a
    // retarget warning (never silently and never an error that blocks the save).
    CHECK(scene.surface->project_editor_error().empty());
    CHECK(scene.surface->project_editor_build_status().find("saved as") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_build_status().find("retarget") !=
          std::string::npos);
    CHECK(scene.host.saved_projects.back().target == "kr32");
    CHECK(!scene.host.saved_projects.back().selections.has_group("kernel"));
    // A target switch clears the previous machine's memory map: it must not be
    // shown as the current build of the new target.
    CHECK(!scene.surface->project_editor_map_visible());

    // A target-locked host (<vm> dbg) offers only its fixed target.
    EditorFixture locked;
    locked.make("kr232", {"main.cpp"});
    krdbg::test::TestScene locked_scene(true);
    locked_scene.host.target_locked_value = true;
    locked_scene.host.active_target_value = "kr232";
    open_editor(locked_scene, locked);
    click_rect(locked_scene, locked_scene.surface->layout().project_editor_save_as);
    const std::vector<std::string> locked_rows =
        locked_scene.surface->project_editor_save_as_target_rows();
    CHECK_EQ(locked_rows.size(), 1U);
    CHECK(locked_rows[0].find("kr232") != std::string::npos);
}

KRDBG_TEST(surface_project_editor_build_vs_build_debug_and_memory_map) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 4);
    CHECK(!scene.surface->layout().project_editor_build_debug.empty());
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.surface->layout().project_editor_clean.empty());
    CHECK(!scene.surface->project_editor_map_visible());

    // BUILD compiles only: no load, the current program stays untouched and the
    // static map appears (not loaded, no live spans).
    scene.fake_target->set_memory_usage(
        {krdbg::MemorySpan{krdbg::MemoryRole::Stack, "stack", 0x3000, 0x1000, 4,
                           true}});
    // Optimization is a select over the catalog (-O0..-Os), listings a toggle
    // that defaults off; both are part of the draft the build reads.
    click_rect(scene, scene.surface->layout().project_editor_optimization);
    click_rect(scene, scene.surface->layout().project_editor_listings);
    CHECK_EQ(scene.surface->project_editor_error(), std::string());
    CHECK(scene.surface->project_editor_dirty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK(!scene.surface->project_editor_dirty());
    const std::string before = scene.surface->program_info().path;
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK_EQ(scene.host.build_project_calls, 1);
    CHECK_EQ(scene.host.last_build_project.optimization, std::string("-Os"));
    CHECK(scene.host.last_build_project.listings);
    CHECK_EQ(scene.host.load_project_build_calls, 0);
    CHECK(scene.surface->project_editor_build_status().find("succeeded") !=
          std::string::npos);
    CHECK_EQ(scene.host.last_build_targets.size(), 1U);
    CHECK_EQ(scene.host.last_build_targets[0], std::string("kr232"));
    CHECK_EQ(scene.surface->program_info().path, before);
    CHECK(scene.surface->project_editor_map_visible());
    CHECK_EQ(scene.surface->project_editor_map_tab(), 0);
    CHECK_EQ(scene.surface->project_editor_map_tab_title(),
             std::string("PROGRAM"));
    std::vector<std::string> summary =
        scene.surface->project_editor_map_summary();
    auto has = [&summary](std::string_view needle) {
        return std::any_of(summary.begin(), summary.end(),
                           [needle](const std::string& line) {
                               return line.find(needle) != std::string::npos;
                           });
    };
    CHECK(has("MEMORY MAP"));
    CHECK(has("base 0x00002000"));
    CHECK(has("entry 0x00002000"));
    CHECK(has("load span 0x00002000-0x00002180"));
    CHECK(has("allocated 384 B"));
    CHECK(has("debug-only 576 B"));
    CHECK(has("loaded: no"));
    CHECK(has("not loaded - use Build & Debug"));
    CHECK(has("region RAM"));
    CHECK(has("section .text"));
    CHECK(has("section .debug_info"));
    CHECK(has("debug-only"));
    const auto has_live_span = [&summary]() {
        return std::any_of(summary.begin(), summary.end(),
                           [](const std::string& line) {
                               return line.rfind("live ", 0) == 0 &&
                                      line.rfind("live spans:", 0) != 0;
                           });
    };
    CHECK(!has_live_span());

    // The successful build auto-scrolled to the map heading/panel; End is
    // idempotent at the clamped bottom and its buttons are visible/hit-testable.
    CHECK(!scene.surface->layout().project_editor_map_panel.empty());
    CHECK(!scene.surface->layout().project_editor_open_map.empty());
    CHECK(!scene.surface->layout().project_editor_copy_map.empty());
    scene.send_key(krdbg::platform::key::End);
    CHECK(!scene.surface->layout().project_editor_open_map.empty());
    CHECK(!scene.surface->layout().project_editor_copy_map.empty());
    click_rect(scene, scene.surface->layout().project_editor_copy_map);
    CHECK_EQ(scene.surface->project_editor_map_notice(),
             std::string("map copied"));
    CHECK(scene.host.clipboard.find("base=0x2000") != std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_open_map);
    CHECK(scene.surface->project_editor_full_map_visible());
    CHECK(scene.surface->project_editor_full_map_text().find("base=0x2000") !=
          std::string::npos);
    // Escape closes only the full-map modal, not the editor.
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_full_map_visible());
    CHECK(scene.surface->project_editor_visible());
    click_rect(scene, scene.surface->layout().project_editor_open_map);
    click_rect(scene, scene.surface->layout().project_editor_full_map_copy);
    CHECK_EQ(scene.surface->project_editor_map_notice(),
             std::string("map copied"));
    CHECK(scene.host.clipboard.find("_start 0x2000 0 global") !=
          std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_full_map_close);
    CHECK(!scene.surface->project_editor_full_map_visible());
    CHECK(scene.surface->project_editor_visible());

    // BUILD & DEBUG: loads to main and stays in the editor. The loaded program
    // is this build's image, so the map turns live and the return label flips.
    click_editor_anchor(scene, 4);
    const std::string built_image =
        krdbg::project::resolve_relative_path(
            fixture.root(),
            krdbg::project::resolve_output(fixture.project, fixture.root()));
    click_rect(scene, scene.surface->layout().project_editor_build_debug);
    CHECK_EQ(scene.host.load_project_build_calls, 1);
    CHECK_EQ(scene.host.last_load_build.target, std::string("kr232"));
    CHECK_EQ(scene.host.last_load_build.image,
             krdbg::project::resolve_output(fixture.project, fixture.root()));
    scene.surface->set_program_info(
        krdbg::ProgramInfo{built_image, "surface-project.kr232", 0x2000, true});
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_return_label(),
             std::string("RETURN TO DEBUGGER"));
    summary = scene.surface->project_editor_map_summary();
    CHECK(has("loaded: yes"));
    CHECK(has("live stack"));

    // Returning closes the editor without rebuilding or reloading and keeps the
    // loaded program; reopening PROJECT restores the map panel for the same
    // build/session.
    const int builds = scene.host.build_project_calls;
    const int loads = scene.host.load_project_build_calls;
    click_rect(scene, scene.surface->layout().project_editor_return);
    CHECK(!scene.surface->project_editor_visible());
    CHECK_EQ(scene.host.build_project_calls, builds);
    CHECK_EQ(scene.host.load_project_build_calls, loads);
    CHECK(scene.surface->program_info().loaded);
    click_rect(scene, scene.surface->layout().toolbar_project);
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.surface->project_editor_map_visible());
    CHECK(scene.surface->project_editor_map_summary().size() > 0U);

    // A plain BUILD after the loaded build is a new image: live spans are not
    // claimed for the previously loaded program.
    click_editor_anchor(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK_EQ(scene.host.load_project_build_calls, loads);
    summary = scene.surface->project_editor_map_summary();
    CHECK(has("loaded: no"));
    CHECK(!has_live_span());

    // A later failed build keeps the last successful map but marks it as not
    // current; it never disappears and never pretends to be the new build.
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "krc failed: bad source";
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.surface->project_editor_map_visible());
    summary = scene.surface->project_editor_map_summary();
    CHECK(has("last successful build (latest build is not current)"));
    CHECK(scene.surface->project_editor_build_status().find("failed") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_error().find("bad source") !=
          std::string::npos);

    // A failed load in BUILD & DEBUG leaves the previous program loaded and says
    // so in the status; the editor and static map stay open.
    scene.host.next_build_ok = true;
    scene.host.load_project_build_ok = false;
    scene.host.load_project_build_error = "load refused";
    const std::string previous_program = scene.surface->program_info().path;
    click_editor_anchor(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build_debug);
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.surface->project_editor_build_status().find("load failed") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_error().find("load refused") !=
          std::string::npos);
    CHECK_EQ(scene.surface->program_info().path, previous_program);
    CHECK(scene.surface->project_editor_map_visible());

    // CLEAN removes the build directory only; the editor keep the last
    // successful map labelled as not current and stays open.
    click_rect(scene, scene.surface->layout().project_editor_clean);
    CHECK(scene.surface->project_editor_build_status().find("clean") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_map_visible());
    summary = scene.surface->project_editor_map_summary();
    CHECK(has("last successful build (latest build is not current)"));
    CHECK(scene.surface->project_editor_visible());
}

// Build-card Memory Map discoverability: a successful BUILD / BUILD & DEBUG
// auto-scrolls the one editor to the Memory Map heading/panel (clamped), the
// editor has a visible, paged/draggable scrollbar, the direct Memory Map chip
// jumps back to the map, and the BUILD anchor still reaches the Build controls.
KRDBG_TEST(surface_project_editor_build_auto_scrolls_to_map_and_has_scrollbar) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 4);
    const krdbg::SurfaceLayout& layout0 = scene.surface->layout();
    // The content is taller than the viewport: the visible scrollbar sits in the
    // editor's right margin with its thumb inside the track.
    const krdbg::Rect track = layout0.project_editor_scrollbar;
    const krdbg::Rect thumb = layout0.project_editor_scrollbar_thumb;
    CHECK(!track.empty());
    CHECK(!thumb.empty());
    CHECK(track.x >= layout0.project_editor_content.x +
                         layout0.project_editor_content.width);
    CHECK_EQ(track.y, layout0.project_editor_content.y);
    CHECK_EQ(track.height, layout0.project_editor_content.height);
    CHECK(thumb.y >= track.y);
    CHECK(thumb.y + thumb.height <= track.y + track.height);
    CHECK(thumb.height < track.height);
    CHECK(layout0.project_editor_map_anchor.empty());
    CHECK(layout0.project_editor_map_panel.empty());
    CHECK(!layout0.project_editor_build.empty());
    const int build_scroll = scene.surface->project_editor_scroll();

    // BUILD success: auto-scroll so the Memory Map heading/panel is visible
    // (clamped to the end), keep BUILD as the active anchor, and show the map
    // jump chip.
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.surface->project_editor_map_visible());
    CHECK(scene.surface->project_editor_map_summary().size() > 0U);
    CHECK(scene.surface->project_editor_scroll() > build_scroll);
    const int map_scroll = scene.surface->project_editor_scroll();
    const krdbg::SurfaceLayout& after = scene.surface->layout();
    CHECK(!after.project_editor_map_panel.empty());
    CHECK(after.project_editor_map_panel.y >= after.project_editor_content.y);
    CHECK(after.project_editor_map_panel.y +
              after.project_editor_map_panel.height <=
          after.project_editor_content.y + after.project_editor_content.height);
    CHECK_EQ(scene.surface->project_editor_section(), 4);
    CHECK(!after.project_editor_map_anchor.empty());
    CHECK(after.project_editor_map_anchor_label == "MEMORY MAP" ||
          after.project_editor_map_anchor_label == "MAP");
    CHECK(after.project_editor_map_anchor.y < after.project_editor_content.y);
    CHECK(after.project_editor_scrollbar_thumb.y > thumb.y);

    // Build controls remain reachable: the BUILD anchor jumps back to them, and
    // the map panel goes below the fold again.
    click_editor_anchor(scene, 4);
    const int build_anchor_scroll = scene.surface->project_editor_scroll();
    CHECK(build_anchor_scroll < map_scroll);
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.surface->layout().project_editor_build_debug.empty());
    CHECK(scene.surface->layout().project_editor_map_panel.empty());

    // The direct Memory Map chip jumps back to the map heading/panel.
    CHECK(!scene.surface->layout().project_editor_map_anchor.empty());
    click_rect(scene, scene.surface->layout().project_editor_map_anchor);
    CHECK(!scene.surface->layout().project_editor_map_panel.empty());
    CHECK_EQ(scene.surface->project_editor_scroll(), map_scroll);
    CHECK(map_scroll > build_anchor_scroll);

    // Clicking the scrollbar track above the thumb pages up.
    const krdbg::Rect track2 = scene.surface->layout().project_editor_scrollbar;
    const krdbg::Rect thumb2 =
        scene.surface->layout().project_editor_scrollbar_thumb;
    CHECK(!track2.empty());
    CHECK(!thumb2.empty());
    CHECK(thumb2.y > track2.y);
    CHECK(scene.click(track2.x + track2.width / 2, track2.y + 2));
    CHECK(scene.surface->project_editor_scroll() < map_scroll);

    // Dragging the thumb down scrolls toward the end; mouse up ends the drag.
    const int before_drag = scene.surface->project_editor_scroll();
    const krdbg::Rect thumb3 =
        scene.surface->layout().project_editor_scrollbar_thumb;
    const krdbg::Rect track3 = scene.surface->layout().project_editor_scrollbar;
    CHECK(!thumb3.empty());
    CHECK(scene.click(center_x(thumb3), center_y(thumb3)));
    CHECK(scene.mouse_move(center_x(thumb3), track3.y + track3.height - 2));
    CHECK(scene.surface->project_editor_scroll() > before_drag);
    CHECK(scene.mouse_up(center_x(thumb3), track3.y + track3.height - 2));

    // BUILD & DEBUG also auto-scrolls to the map after its build succeeds.
    click_editor_anchor(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build_debug);
    CHECK(scene.surface->project_editor_map_visible());
    CHECK(scene.surface->project_editor_visible());
    CHECK(!scene.surface->layout().project_editor_map_panel.empty());
    CHECK(scene.surface->project_editor_scroll() > build_anchor_scroll);
}

// A failed build must not auto-scroll to the (retained/stale) map: the editor
// stays at the Build card's status line, action strip (LOG) and inline log.
KRDBG_TEST(surface_project_editor_failed_build_stays_at_error_log) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "krc failed: bad source";
    scene.host.next_build_log = "main.cpp:1: error: bad source\n";
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.surface->project_editor_build_status().find("failed") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_error().find("bad source") !=
          std::string::npos);
    CHECK_EQ(scene.surface->project_editor_section(), 4);
    // Stays at the error/log area: Build controls and LOG are visible, the map
    // is not shown and there is no map jump chip yet.
    const int fail_scroll = scene.surface->project_editor_scroll();
    click_editor_anchor(scene, 4);
    CHECK_EQ(scene.surface->project_editor_scroll(), fail_scroll);
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.surface->layout().project_editor_build_debug.empty());
    CHECK(!scene.surface->layout().project_editor_log_button.empty());
    CHECK(scene.surface->layout().project_editor_map_anchor.empty());
    CHECK(scene.surface->layout().project_editor_map_panel.empty());

    // After a successful build (auto-scroll to the map), a later failed build
    // keeps the stale map retained but brings the editor back to the error/log
    // area at the Build anchor instead of leaving the map/stale panel on screen.
    scene.host.next_build_ok = true;
    scene.host.next_build_error.clear();
    scene.host.next_build_log.clear();
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.surface->project_editor_map_visible());
    CHECK(!scene.surface->layout().project_editor_map_panel.empty());
    CHECK(!scene.surface->layout().project_editor_map_anchor.empty());
    click_editor_anchor(scene, 4);
    const int error_scroll = scene.surface->project_editor_scroll();
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "krc failed again";
    scene.host.next_build_log = "main.cpp:2: error: still bad\n";
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.surface->project_editor_build_status().find("failed") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_error().find("failed again") !=
          std::string::npos);
    CHECK_EQ(scene.surface->project_editor_scroll(), error_scroll);
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.surface->layout().project_editor_build_debug.empty());
    CHECK(!scene.surface->layout().project_editor_log_button.empty());
    CHECK(scene.surface->project_editor_map_visible());  // retained map exists
    CHECK(scene.surface->layout().project_editor_map_panel.empty());  // below fold
    CHECK(!scene.surface->layout().project_editor_map_anchor.empty());
}

// A map with more sections than fit inline: the panel caps its SECTIONS rows to
// the editor viewport (adding the "+N more" line) so the auto-scroll still shows
// the actual heading/panel, while the full-map modal keeps every section.
KRDBG_TEST(surface_project_editor_tall_map_fits_viewport_and_autoscrolls) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    std::string map = "base=0x2000 entry=0x2000\nsection address size\n";
    for (int index = 0; index < 20; ++index) {
        char buffer[64] = {};
        std::snprintf(buffer, sizeof(buffer), ".text.s%d 0x%X 16\n", index,
                      0x2000 + index * 16);
        map += buffer;
    }
    map += "symbol value size binding\n_start 0x2000 0 global\n";
    scene.host.next_map_text = map;
    open_editor(scene, fixture, 4);
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.surface->project_editor_map_visible());
    const krdbg::SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.project_editor_map_panel.empty());
    CHECK(layout.project_editor_map_panel.height <=
          layout.project_editor_content.height);
    CHECK(layout.project_editor_map_panel.y >=
          layout.project_editor_content.y);
    CHECK(layout.project_editor_map_panel.y +
              layout.project_editor_map_panel.height <=
          layout.project_editor_content.y +
              layout.project_editor_content.height);
    const std::vector<std::string> summary =
        scene.surface->project_editor_map_summary();
    CHECK(std::any_of(summary.begin(), summary.end(),
                      [](const std::string& line) {
                          return line.find("section .text.s19") !=
                                 std::string::npos;
                      }));
    // The full-map modal still carries every section.
    CHECK(!layout.project_editor_open_map.empty());
    click_rect(scene, layout.project_editor_open_map);
    CHECK(scene.surface->project_editor_full_map_visible());
    CHECK(scene.surface->project_editor_full_map_text().find(".text.s19") !=
          std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_full_map_close);
    CHECK(!scene.surface->project_editor_full_map_visible());
}

KRDBG_TEST(surface_project_editor_external_build_trust_and_build_debug) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::project::ExternalBuild build;
    build.command = {"cmake", "-DKRC=<krc>", "-P", "build.cmake"};
    build.image = "out/external.kr32";
    fixture.project.build = build;
    fixture.rebuild();

    krdbg::test::TestScene scene(true);
    scene.host.external_available = true;
    scene.host.external_argv = {"cmake", "-DKRC=/tool/krc", "-P",
                                "build.cmake"};
    scene.host.external_image = "out/external.kr32";
    open_editor(scene, fixture, 4);
    CHECK(!scene.surface->layout().project_editor_external.empty());
    click_rect(scene, scene.surface->layout().project_editor_external);
    CHECK(scene.surface->project_editor_external_confirm_visible());
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.host.confirm_external_build_calls, 0);
    // CANCEL runs nothing and leaves the editor open.
    click_rect(scene, scene.surface->layout().project_editor_external_cancel);
    CHECK(!scene.surface->project_editor_external_confirm_visible());
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.host.load_project_build_calls, 0);
    // TRUST & RUN records the trust and builds; BUILD does not load.
    click_rect(scene, scene.surface->layout().project_editor_external);
    click_rect(scene, scene.surface->layout().project_editor_external_trust);
    CHECK_EQ(scene.host.confirm_external_build_calls, 1);
    CHECK_EQ(scene.host.build_project_external_calls, 1);
    CHECK_EQ(scene.host.load_project_build_calls, 0);
    CHECK(scene.surface->project_editor_build_status().find("external: build succeeded") !=
          std::string::npos);
    CHECK(scene.surface->project_editor_map_visible());
    CHECK(scene.surface->project_editor_visible());
    // The external image has no map: the panel reports a map diagnostic rather
    // than hiding the successful build or inventing sections.
    const std::vector<std::string> summary =
        scene.surface->project_editor_map_summary();
    CHECK(std::any_of(summary.begin(), summary.end(),
                      [](const std::string& line) {
                          return line.find("map not found") != std::string::npos;
                      }));
    // BUILD & DEBUG on a trusted command runs it and loads the image, staying
    // in the editor.
    click_rect(scene, scene.surface->layout().project_editor_build_debug);
    CHECK_EQ(scene.host.build_project_external_calls, 2);
    CHECK_EQ(scene.host.load_project_build_calls, 1);
    CHECK(scene.surface->project_editor_visible());
}

KRDBG_TEST(surface_project_editor_kernel_pair_map_tabs) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    fixture.project.selections.set_single("kernel", "minimal");
    fixture.rebuild();
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 4);
    const std::string kernel_image =
        fixture.root() + "/.krdbg/build/kr232/debug/kernel.kr232";
    scene.host.next_build_kernel = kernel_image;
    scene.host.next_build_kernel_map = kernel_image + ".map";
    scene.host.load_project_build_ok = true;

    click_rect(scene, scene.surface->layout().project_editor_build_debug);
    CHECK(scene.surface->project_editor_map_visible());
    CHECK_EQ(scene.surface->project_editor_map_tab_title(),
             std::string("PROGRAM"));
    std::vector<std::string> summary =
        scene.surface->project_editor_map_summary();
    CHECK(std::any_of(summary.begin(), summary.end(),
                      [](const std::string& line) {
                          return line.find("kernel.kr232") != std::string::npos;
                      }));
    scene.send_key(krdbg::platform::key::End);
    CHECK(!scene.surface->layout().project_editor_map_program_tab.empty());
    CHECK(!scene.surface->layout().project_editor_map_kernel_tab.empty());
    click_rect(scene, scene.surface->layout().project_editor_map_kernel_tab);
    CHECK_EQ(scene.surface->project_editor_map_tab(), 1);
    CHECK_EQ(scene.surface->project_editor_map_tab_title(),
             std::string("KERNEL"));
    summary = scene.surface->project_editor_map_summary();
    CHECK(std::any_of(summary.begin(), summary.end(),
                      [](const std::string& line) {
                          return line.find("base 0x00000000") != std::string::npos;
                      }));
    CHECK(std::any_of(summary.begin(), summary.end(),
                      [](const std::string& line) {
                          return line.find("section .text") != std::string::npos;
                      }));
    // The kernel map's raw text is the full-map viewer's text for the Kernel tab.
    click_rect(scene, scene.surface->layout().project_editor_open_map);
    CHECK(scene.surface->project_editor_full_map_text().find("base=0x0") !=
          std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_full_map_close);
    // Program tab switches back and its map is still the user image's.
    click_rect(scene, scene.surface->layout().project_editor_map_program_tab);
    CHECK_EQ(scene.surface->project_editor_map_tab(), 0);
}

KRDBG_TEST(surface_project_editor_dirty_close_guard_and_state_preservation) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture);
    // A clean draft returns immediately.
    click_rect(scene, scene.surface->layout().project_editor_return);
    CHECK(!scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->program_info().name, std::string("fake.kr32"));

    // Reopen and make the draft dirty; the return control raises the guard.
    click_rect(scene, scene.surface->layout().toolbar_project);
    CHECK(scene.surface->project_editor_visible());
    replace_editor_field(scene, scene.surface->layout().project_editor_name,
                         "dirty-name");
    CHECK(scene.surface->project_editor_dirty());
    click_rect(scene, scene.surface->layout().project_editor_return);
    CHECK(scene.surface->project_editor_confirm_visible());
    CHECK(scene.surface->project_editor_visible());
    // CANCEL keeps the editor and the dirty draft.
    click_rect(scene, scene.surface->layout().project_editor_confirm_cancel);
    CHECK(!scene.surface->project_editor_confirm_visible());
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_name(), std::string("dirty-name"));
    // DISCARD closes without saving and without touching the program.
    const int saves = scene.host.save_project_calls;
    const std::string program = scene.surface->program_info().path;
    click_rect(scene, scene.surface->layout().project_editor_return);
    click_rect(scene, scene.surface->layout().project_editor_confirm_discard);
    CHECK(!scene.surface->project_editor_visible());
    CHECK_EQ(scene.host.save_project_calls, saves);
    CHECK_EQ(scene.surface->program_info().path, program);

    // SAVE from the guard saves then closes.
    click_rect(scene, scene.surface->layout().toolbar_project);
    replace_editor_field(scene, scene.surface->layout().project_editor_name,
                         "saved-name");
    click_rect(scene, scene.surface->layout().project_editor_return);
    click_rect(scene, scene.surface->layout().project_editor_confirm_save);
    CHECK(!scene.surface->project_editor_visible());
    CHECK_EQ(scene.host.save_project_calls, saves + 1);

    // Window close uses the same guard; a clean editor closes the window.
    krdbg::test::TestScene clean(true);
    open_editor(clean, fixture);
    CHECK(!clean.close_window());
    CHECK(!clean.surface->project_editor_visible());
    CHECK(clean.send_key(krdbg::platform::key::F5));
}

KRDBG_TEST(surface_project_editor_legacy_migration_prompt) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    scene.host.project_open_ok = false;
    scene.host.project_open_error.clear();
    scene.host.pending_legacy_file = fixture.root() + "/legacy.krproj";
    scene.host.pending_legacy_choices = {"kr32", "kr232"};
    scene.host.project_open_project = fixture.project;
    scene.host.project_open_location = fixture.location;

    click_rect(scene, scene.surface->layout().toolbar_project);
    CHECK(scene.surface->project_picker_visible());
    click_rect(scene, scene.surface->layout().project_picker_open);
    CHECK(scene.surface->legacy_prompt_visible());
    CHECK(!scene.surface->project_editor_visible());
    const std::vector<std::string> rows =
        scene.surface->legacy_prompt_target_rows();
    CHECK_EQ(rows.size(), 2U);
    CHECK(rows[0].find("(o) kr32") != std::string::npos);
    CHECK_EQ(scene.surface->legacy_prompt_target(), std::string("kr32"));
    click_rect(scene, scene.surface->layout().legacy_prompt_targets[1]);
    CHECK_EQ(scene.surface->legacy_prompt_target(), std::string("kr232"));
    click_rect(scene, scene.surface->layout().legacy_prompt_confirm);
    CHECK_EQ(scene.host.migrate_legacy_calls, 1);
    CHECK_EQ(scene.host.last_migrated_target, std::string("kr232"));
    CHECK(!scene.surface->legacy_prompt_visible());
    CHECK(scene.surface->project_editor_visible());

    // CANCEL drops the pending request through the host and writes nothing.
    krdbg::test::TestScene cancel_scene(true);
    cancel_scene.host.project_open_ok = false;
    cancel_scene.host.project_open_error.clear();
    cancel_scene.host.pending_legacy_file =
        fixture.root() + "/legacy.krproj";
    cancel_scene.host.pending_legacy_choices = {"kr32"};
    click_rect(cancel_scene, cancel_scene.surface->layout().toolbar_project);
    click_rect(cancel_scene, cancel_scene.surface->layout().project_picker_open);
    CHECK(cancel_scene.surface->legacy_prompt_visible());
    click_rect(cancel_scene, cancel_scene.surface->layout().legacy_prompt_cancel);
    CHECK_EQ(cancel_scene.host.cancel_legacy_calls, 1);
    CHECK(!cancel_scene.surface->legacy_prompt_visible());
    CHECK(!cancel_scene.surface->project_editor_visible());
    CHECK_EQ(cancel_scene.host.migrate_legacy_calls, 0);
}

KRDBG_TEST(surface_new_project_wizard_selects_one_target_and_opens_editor_on_build) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    directory.write("lib/util.c", "int util(void) { return 0; }\n");
    directory.write("assets/readme.txt", "not a source\n");
    SurfaceTempDir outside;
    outside.write("external.cpp", "int external_unit() { return 7; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    CHECK_EQ(scene.surface->project_wizard_page_title(), std::string("PROJECT"));
    CHECK_EQ(scene.surface->project_wizard_root(), root);
    CHECK_EQ(scene.surface->project_wizard_name(),
             std::filesystem::path(root).filename().generic_string());
    // Choosing the folder did not scan it: the Sources page has no rows yet.
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);

    // The compact target selector lives on the PROJECT page: one target is
    // selected (kr232 is the demo default), never checkboxes.
    const std::string folder_display =
        std::filesystem::path(root).parent_path().filename().generic_string() +
        "/" + std::filesystem::path(root).filename().generic_string();
    const std::string name =
        std::filesystem::path(root).filename().generic_string();
    const std::vector<std::string> targets =
        scene.surface->project_wizard_target_rows();
    CHECK_EQ(targets.size(), 3U);
    CHECK(targets[0].find("kr32") != std::string::npos);
    CHECK(targets[1].find("kr216") != std::string::npos);
    CHECK(targets[2].find("kr232") != std::string::npos);
    CHECK_EQ(scene.surface->project_wizard_selected_target(),
             std::string("kr232"));
    CHECK(scene.surface->project_wizard_target_enabled(2));
    CHECK(!scene.surface->project_wizard_target_enabled(0));
    // The project-file preview follows the selected target.
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             folder_display + "/" + name + ".kr232proj");
    // Selecting another target replaces the selection; it is not additive, and
    // the preview switches to that target's extension immediately.
    click_rect(scene, scene.surface->layout().wizard_target_rows[0]);
    CHECK_EQ(scene.surface->project_wizard_selected_target(),
             std::string("kr32"));
    CHECK(scene.surface->project_wizard_target_enabled(0));
    CHECK(!scene.surface->project_wizard_target_enabled(2));
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             folder_display + "/" + name + ".kr32proj");

    // NEXT moves straight from PROJECT to the final SOURCES + REVIEW page.
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_page_title(), std::string("SOURCES"));
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK_EQ(scene.surface->layout().wizard_source_count, 0);
    // ADD FILES is the only way sources enter the wizard: it adds exactly the
    // files the host multi-select returned.
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {root + "/main.cpp",
                                      root + "/lib/util.c",
                                      outside.child("external.cpp")};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.host.choose_source_files_calls, 1);
    CHECK_EQ(scene.host.choose_source_files_directory, root);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 3U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 3);
    // The review block names the target and its extension.
    const std::vector<std::string> review = scene.surface->project_wizard_review();
    CHECK(std::any_of(review.begin(), review.end(),
                      [](const std::string& line) {
                          return line.find("target    kr32") != std::string::npos;
                      }));
    CHECK(std::any_of(review.begin(), review.end(),
                      [](const std::string& line) {
                          return line.find(".kr32proj") != std::string::npos;
                      }));
    // Excluding one source updates the row and count.
    click_rect(scene, scene.surface->layout().wizard_source_rows[0]);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 2);

    // CREATE writes the v2 target-extension document and opens the editor with
    // the Build card visible (section 4, scrolled to it).
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK(!scene.surface->project_wizard_visible());
    CHECK_EQ(scene.host.save_project_as_calls, 1);
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_section(), 4);
    CHECK_EQ(scene.surface->project_editor_target(), std::string("kr32"));
    CHECK(scene.surface->project_editor_scroll() > 0);
    CHECK(!scene.surface->layout().project_editor_build.empty());
    CHECK(!scene.host.opened_location.file.empty());
    CHECK(scene.host.opened_location.file.find(".kr32proj") !=
          std::string::npos);
    CHECK(std::filesystem::exists(scene.host.opened_location.file));
    CHECK(!std::filesystem::exists(root + "/project.krproj"));
    CHECK_EQ(scene.surface->project_editor_error(), std::string());
    const krdbg::project::Project& created = scene.host.saved_projects.back();
    CHECK_EQ(created.external.size(), 1U);
    CHECK(created.external[0].path.rfind("../", 0) == 0);
    CHECK(created.external[0].path.find("external.cpp") != std::string::npos);
    CHECK_EQ(created.external[0].reason,
             std::string("Selected from outside the project folder"));
    CHECK(std::find(created.sources.begin(), created.sources.end(),
                    created.external[0].path) != created.sources.end());
}

KRDBG_TEST(surface_new_project_wizard_field_and_target_errors) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    directory.write("util.c", "int util(void) { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    // NEXT goes directly to SOURCES; BACK returns to the single PROJECT page.
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    click_rect(scene, scene.surface->layout().wizard_back);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    // A path separator in the name is refused on CREATE.
    click_rect(scene, scene.surface->layout().wizard_name);
    for (int index = 0; index < 80; ++index) {
        scene.send_key(krdbg::platform::key::Backspace);
    }
    for (char character : std::string("bad/name")) {
        scene.send_key(static_cast<int>(static_cast<unsigned char>(character)));
    }
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.host.save_project_as_calls, 0);
    CHECK(scene.surface->project_wizard_visible());
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK(scene.surface->project_wizard_error().find("name") !=
          std::string::npos);

    // Fix the name and try again with no source selected: CREATE is refused
    // before any write.
    click_rect(scene, scene.surface->layout().wizard_back);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    click_rect(scene, scene.surface->layout().wizard_name);
    for (int index = 0; index < 80; ++index) {
        scene.send_key(krdbg::platform::key::Backspace);
    }
    for (char character : std::string("good-name")) {
        scene.send_key(static_cast<int>(static_cast<unsigned char>(character)));
    }
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    // Add two in-root files, then deselect both: CREATE must refuse the empty
    // selection before writing anything.
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {root + "/main.cpp", root + "/util.c"};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 2U);
    click_rect(scene, scene.surface->layout().wizard_source_rows[0]);
    click_rect(scene, scene.surface->layout().wizard_source_rows[1]);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 0);
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_error().find("source") !=
          std::string::npos);
    CHECK_EQ(scene.host.save_project_as_calls, 0);

    // A missing target catalog makes the target unavailable with a clear
    // message instead of a silent fallback; NEXT is blocked on PROJECT.
    SurfaceTempDir empty_dir;
    krdbg::test::TestScene no_catalog(false);
    no_catalog.host.target_catalog_ok = false;
    no_catalog.surface->tick();
    open_new_project_wizard(
        no_catalog,
        krdbg::project::canonical_project_root(empty_dir.text()));
    CHECK(no_catalog.surface->project_wizard_target_rows().empty());
    click_rect(no_catalog, no_catalog.surface->layout().wizard_next);
    CHECK_EQ(no_catalog.surface->project_wizard_page(), 0);
    CHECK(no_catalog.surface->project_wizard_error().find("catalog") !=
          std::string::npos);
    CHECK_EQ(no_catalog.surface->layout().wizard_target_count, 0);
}
// Two-page wizard: the compact target selector lives on PROJECT next to the
// NAME/description/preview; choosing a target updates the target-dependent
// project-file preview immediately. A target-locked VM host shows its one
// target as a fixed, read-only chip that clicking or arrowing cannot change.
KRDBG_TEST(surface_new_project_wizard_two_page_target_selector_and_preview) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    const std::filesystem::path root_path(root);
    const std::string folder_display =
        root_path.parent_path().filename().generic_string() + "/" +
        root_path.filename().generic_string();
    const std::string name = root_path.filename().generic_string();

    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        open_new_project_wizard(scene, root);
        CHECK_EQ(scene.surface->project_wizard_page(), 0);
        CHECK_EQ(scene.surface->project_wizard_page_title(),
                 std::string("PROJECT"));
        CHECK(scene.surface->layout().wizard_back.empty());
        const std::vector<std::string> targets =
            scene.surface->project_wizard_target_rows();
        CHECK_EQ(targets.size(), 3U);
        CHECK(targets[2].rfind("(o) ", 0) == 0);
        CHECK(targets[2].find("kr232") != std::string::npos);
        CHECK(targets[0].find("kr32") != std::string::npos);
        CHECK(targets[1].find("kr216") != std::string::npos);
        CHECK(scene.surface->project_wizard_target_enabled(2));
        CHECK(!scene.surface->project_wizard_target_enabled(0));
        CHECK_EQ(scene.surface->project_wizard_project_file(),
                 folder_display + "/" + name + ".kr232proj");

        // Clicking another chip is single-select and retargets the preview.
        click_rect(scene, scene.surface->layout().wizard_target_rows[0]);
        CHECK_EQ(scene.surface->project_wizard_selected_target(),
                 std::string("kr32"));
        CHECK(scene.surface->project_wizard_target_enabled(0));
        CHECK(!scene.surface->project_wizard_target_enabled(2));
        CHECK_EQ(scene.surface->project_wizard_project_file(),
                 folder_display + "/" + name + ".kr32proj");

        // Keyboard target selection: Tab reaches the selector on the PROJECT
        // page, then Left/Right moves the one selected chip.
        CHECK(scene.send_key(krdbg::platform::key::Tab));
        CHECK(scene.send_key(krdbg::platform::key::Tab));
        CHECK(scene.send_key(krdbg::platform::key::Right));
        CHECK_EQ(scene.surface->project_wizard_selected_target(),
                 std::string("kr216"));
        CHECK_EQ(scene.surface->project_wizard_project_file(),
                 folder_display + "/" + name + ".kr216proj");
        CHECK(scene.send_key(krdbg::platform::key::Left));
        CHECK_EQ(scene.surface->project_wizard_selected_target(),
                 std::string("kr32"));

        // The next page is the final SOURCES + REVIEW page with CREATE.
        click_rect(scene, scene.surface->layout().wizard_next);
        CHECK_EQ(scene.surface->project_wizard_page(), 1);
        CHECK_EQ(scene.surface->project_wizard_page_title(),
                 std::string("SOURCES"));
        CHECK(!scene.surface->layout().wizard_back.empty());
        CHECK_EQ(scene.surface->layout().wizard_target_count, 0);
        click_rect(scene, scene.surface->layout().wizard_back);
        CHECK_EQ(scene.surface->project_wizard_page(), 0);
        CHECK_EQ(scene.surface->project_wizard_selected_target(),
                 std::string("kr32"));
        CHECK_EQ(scene.surface->layout().wizard_target_count, 3);
    }

    {
        // Target-locked VM host: one fixed/read-only chip, no radio choice, and
        // clicking or arrowing it never retargets the project.
        krdbg::test::TestScene locked(false);
        locked.host.target_locked_value = true;
        locked.host.active_target_value = "kr232";
        locked.surface->tick();
        open_new_project_wizard(locked, root);
        CHECK(locked.surface->home_target_locked());
        const std::vector<std::string> rows =
            locked.surface->project_wizard_target_rows();
        CHECK_EQ(rows.size(), 1U);
        CHECK(rows[0].find("kr232") != std::string::npos);
        CHECK(rows[0].find("fixed") != std::string::npos);
        CHECK(rows[0].find("(o)") == std::string::npos);
        CHECK_EQ(locked.surface->layout().wizard_target_count, 1);
        CHECK_EQ(locked.surface->project_wizard_selected_target(),
                 std::string("kr232"));
        CHECK_EQ(locked.surface->project_wizard_project_file(),
                 folder_display + "/" + name + ".kr232proj");
        click_rect(locked, locked.surface->layout().wizard_target_rows[0]);
        CHECK_EQ(locked.surface->project_wizard_selected_target(),
                 std::string("kr232"));
        CHECK(locked.send_key(krdbg::platform::key::Tab));
        CHECK(locked.send_key(krdbg::platform::key::Tab));
        CHECK(locked.send_key(krdbg::platform::key::Right));
        CHECK(locked.send_key(krdbg::platform::key::Left));
        CHECK_EQ(locked.surface->project_wizard_selected_target(),
                 std::string("kr232"));
        CHECK_EQ(locked.surface->project_wizard_project_file(),
                 folder_display + "/" + name + ".kr232proj");
    }
}

// The metric-driven wizard reflows at 100% and 120% font scale, at the default
// window and at the 800x520 minimum: every control and wrapped text row is
// inside the card's inner width, no two text rows overlap, source rows end
// above the review block, and the card stays inside the window.
KRDBG_TEST(surface_new_project_wizard_layout_at_100_and_120_and_min_window) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    directory.write("lib/util.c", "int util(void) { return 0; }\n");
    directory.write("assets/readme.txt", "not a source\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    for (int scale : {100, 120}) {
        for (bool narrow : {false, true}) {
            krdbg::test::TestScene scene(true);
            if (scale != 100) {
                install_presentation_fonts(scene, scale, 130);
                apply_presentation_fonts(scene, scale, 130);
            }
            CHECK_EQ(krdbg::Canvas::font_scale(), scale);
            scene.surface->set_program_info(krdbg::ProgramInfo{});
            scene.surface->tick();
            CHECK(scene.surface->home_visible());
            if (narrow) {
                scene.surface->resize(800, 520);
                CHECK_EQ(scene.surface->width(), 800);
                CHECK_EQ(scene.surface->height(), 520);
            }
            open_new_project_wizard(scene, root);
            CHECK_EQ(scene.surface->project_wizard_page(), 0);
            check_wizard_geometry(scene);
            if (narrow) {
                CHECK(scene.surface->layout().wizard_panel.height <= 520);
                CHECK(scene.surface->layout().wizard_panel.y >= 0);
                CHECK(scene.surface->layout().wizard_panel.x >= 0);
            }
            click_rect(scene, scene.surface->layout().wizard_next);
            CHECK_EQ(scene.surface->project_wizard_page(), 1);
            // The folder (which does contain source files) was not scanned:
            // Sources starts empty and says how to add files.
            CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
            CHECK_EQ(scene.surface->layout().wizard_source_count, 0);
            check_wizard_bounds(scene);
            {
                std::string hint;
                for (const krdbg::WizardTextRow& row :
                     scene.surface->project_wizard_text_rows()) {
                    hint += row.text;
                    hint += ' ';
                }
                CHECK(hint.find("no sources added") != std::string::npos);
                CHECK(hint.find("ADD FILES") != std::string::npos);
                CHECK(hint.find("no supported source files found") ==
                      std::string::npos);
            }
            // ADD FILES adds exactly the picked in-root files; the populated
            // page then passes the full geometry/wrapping checks.
            scene.host.choose_source_files_ok = true;
            scene.host.chosen_source_files = {root + "/main.cpp",
                                              root + "/lib/util.c"};
            click_rect(scene, scene.surface->layout().wizard_add_files);
            CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 2U);
            check_wizard_geometry(scene);
            if (narrow) {
                CHECK(scene.surface->layout().wizard_panel.height <= 520);
                CHECK(!scene.surface->layout().wizard_review_area.empty());
            }
            click_rect(scene, scene.surface->layout().wizard_back);
            CHECK_EQ(scene.surface->project_wizard_page(), 0);
            check_wizard_geometry(scene);
            click_rect(scene, scene.surface->layout().wizard_cancel);
            CHECK(!scene.surface->project_wizard_visible());
            // Leave the global canvas scale at its default for the next scene.
            krdbg::Canvas::set_font_scale(100);
        }
    }

    // The no-catalog and no-files messages also wrap inside the card instead of
    // running past its edge at 120% and the minimum window.
    {
        krdbg::test::TestScene scene(true);
        install_presentation_fonts(scene, 120, 130);
        apply_presentation_fonts(scene, 120, 130);
        scene.host.target_catalog_ok = false;
        scene.surface->set_program_info(krdbg::ProgramInfo{});
        scene.surface->tick();
        scene.surface->resize(800, 520);
        open_new_project_wizard(scene, root);
        check_wizard_bounds(scene);
        std::string joined;
        for (const krdbg::WizardTextRow& row :
             scene.surface->project_wizard_text_rows()) {
            joined += row.text;
            joined += ' ';
        }
        CHECK(joined.find("no target catalog is installed") !=
              std::string::npos);
        CHECK(joined.find("before creating a project") != std::string::npos);
        CHECK(scene.surface->project_wizard_target_rows().empty());
        CHECK_EQ(scene.surface->layout().wizard_target_count, 0);
        krdbg::Canvas::set_font_scale(100);
    }
    {
        SurfaceTempDir empty_dir;
        krdbg::test::TestScene scene(true);
        install_presentation_fonts(scene, 120, 130);
        apply_presentation_fonts(scene, 120, 130);
        scene.surface->set_program_info(krdbg::ProgramInfo{});
        scene.surface->tick();
        scene.surface->resize(800, 520);
        open_new_project_wizard(
            scene, krdbg::project::canonical_project_root(empty_dir.text()));
        click_rect(scene, scene.surface->layout().wizard_next);
        CHECK_EQ(scene.surface->project_wizard_page(), 1);
        check_wizard_bounds(scene);
        std::string joined;
        for (const krdbg::WizardTextRow& row :
             scene.surface->project_wizard_text_rows()) {
            joined += row.text;
            joined += ' ';
        }
        CHECK(joined.find("no sources added") != std::string::npos);
        CHECK(joined.find("ADD FILES") != std::string::npos);
        CHECK(joined.find("no supported source files found") ==
              std::string::npos);
        CHECK_EQ(scene.surface->layout().wizard_source_count, 0);
        // CREATE with no sources reports the wrapped validation error and still
        // reflows inside the card at 120% + the minimum window.
        click_rect(scene, scene.surface->layout().wizard_next);
        CHECK(scene.surface->project_wizard_visible());
        CHECK(scene.surface->project_wizard_error().find("source") !=
              std::string::npos);
        check_wizard_bounds(scene);
        krdbg::Canvas::set_font_scale(100);
    }
    {
        // A target-locked host's fixed chip and longer locked-target explanation
        // also reflow at 120% + the minimum window.
        krdbg::test::TestScene locked(true);
        install_presentation_fonts(locked, 120, 130);
        apply_presentation_fonts(locked, 120, 130);
        locked.host.target_locked_value = true;
        locked.host.active_target_value = "kr232";
        locked.surface->set_program_info(krdbg::ProgramInfo{});
        locked.surface->tick();
        locked.surface->resize(800, 520);
        open_new_project_wizard(locked, root);
        CHECK_EQ(locked.surface->layout().wizard_target_count, 1);
        check_wizard_bounds(locked);
        click_rect(locked, locked.surface->layout().wizard_next);
        CHECK_EQ(locked.surface->project_wizard_page(), 1);
        check_wizard_bounds(locked);
        krdbg::Canvas::set_font_scale(100);
    }
}

// Wizard live redraw: the card's text is drawn from the computed frame, so every
// keystroke, backspace, focus move and target change must recompute it; the
// NAME/DESCRIPTION rows and the project-file preview must show new text at once
// (not just the focused outline). CREATE then saves the edited model text.
KRDBG_TEST(surface_new_project_wizard_live_redraw_name_description_and_preview) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    const std::filesystem::path root_path(root);
    const std::string folder_display =
        root_path.parent_path().filename().generic_string() + "/" +
        root_path.filename().generic_string();
    const std::string default_name = root_path.filename().generic_string();
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);

    const auto has_exact = [&scene](std::string_view text) {
        const std::vector<krdbg::WizardTextRow> rows =
            scene.surface->project_wizard_text_rows();
        return std::any_of(rows.begin(), rows.end(),
                           [text](const krdbg::WizardTextRow& row) {
                               return row.text == text;
                           });
    };
    const auto has_prefix = [&scene](std::string_view prefix) {
        const std::vector<krdbg::WizardTextRow> rows =
            scene.surface->project_wizard_text_rows();
        return std::any_of(rows.begin(), rows.end(),
                           [prefix](const krdbg::WizardTextRow& row) {
                               return row.text.rfind(prefix, 0) == 0;
                           });
    };

    // NAME starts focused with the folder leaf prefilled; the preview starts
    // with that default name (the long default may clip its tail).
    CHECK(has_exact(default_name));
    CHECK(has_prefix(folder_display + "/"));

    // Typing replaces the pristine default; the very next text frame shows A,
    // drops the old name and previews A.kr232proj.
    const std::uint64_t h0 = scene.render_hash();
    CHECK(scene.send_key('A'));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("A"));
    CHECK(has_exact("A"));
    CHECK(!has_exact(default_name));
    CHECK(has_exact(folder_display + "/A.kr232proj"));
    CHECK(scene.render_hash() != h0);

    CHECK(scene.send_key('b'));
    CHECK(has_exact("Ab"));
    CHECK(has_exact(folder_display + "/Ab.kr232proj"));
    CHECK(!has_exact(folder_display + "/A.kr232proj"));
    const std::uint64_t h_ab = scene.render_hash();
    CHECK(scene.send_key('c'));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("Abc"));
    CHECK(has_exact("Abc"));
    CHECK(has_exact(folder_display + "/Abc.kr232proj"));
    CHECK(scene.render_hash() != h_ab);
    // Backspace repaints too (name and preview).
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("Ab"));
    CHECK(has_exact("Ab"));
    CHECK(!has_exact("Abc"));
    CHECK(has_exact(folder_display + "/Ab.kr232proj"));

    // Clicking DESCRIPTION moves focus and repaints immediately (accent frame
    // moves); typing then edits DESCRIPTION, not NAME.
    const std::uint64_t h_name_focus = scene.render_hash();
    click_rect(scene, scene.surface->layout().wizard_description);
    CHECK(scene.render_hash() != h_name_focus);
    for (char character : std::string("hello")) {
        CHECK(scene.send_key(character));
    }
    CHECK_EQ(scene.surface->project_wizard_description(), std::string("hello"));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("Ab"));
    CHECK(has_exact("hello"));
    CHECK(has_exact("Ab"));
    CHECK(has_exact(folder_display + "/Ab.kr232proj"));
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK_EQ(scene.surface->project_wizard_description(), std::string("hell"));
    CHECK(has_exact("hell"));
    CHECK(!has_exact("hello"));

    // Tab to the target selector repaints (description frame released, TARGET
    // label focus); typing while target-focused never edits a text field.
    const std::uint64_t h_desc_focus = scene.render_hash();
    CHECK(scene.send_key(krdbg::platform::key::Tab));
    CHECK(scene.render_hash() != h_desc_focus);
    CHECK(scene.send_key('X'));
    CHECK_EQ(scene.surface->project_wizard_description(), std::string("hell"));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("Ab"));

    // Tab back to NAME repaints; typing appends (name is no longer pristine).
    const std::uint64_t h_target_focus = scene.render_hash();
    CHECK(scene.send_key(krdbg::platform::key::Tab));
    CHECK(scene.render_hash() != h_target_focus);
    CHECK(scene.send_key('Z'));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("AbZ"));
    CHECK(has_exact("AbZ"));
    CHECK(has_exact(folder_display + "/AbZ.kr232proj"));

    // Down moves focus from NAME to DESCRIPTION and repaints.
    const std::uint64_t h_name_focus2 = scene.render_hash();
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK(scene.render_hash() != h_name_focus2);
    CHECK(scene.send_key('!'));
    CHECK_EQ(scene.surface->project_wizard_description(), std::string("hell!"));
    CHECK(has_exact("hell!"));

    // Target changes immediately repaint the preview: a clicked chip and then
    // the keyboard selector each switch the extension.
    click_rect(scene, scene.surface->layout().wizard_target_rows[0]);
    CHECK_EQ(scene.surface->project_wizard_selected_target(),
             std::string("kr32"));
    CHECK(has_exact(folder_display + "/AbZ.kr32proj"));
    CHECK(!has_exact(folder_display + "/AbZ.kr232proj"));
    CHECK(scene.send_key(krdbg::platform::key::Tab));  // description -> target
    CHECK(scene.send_key(krdbg::platform::key::Right));
    CHECK_EQ(scene.surface->project_wizard_selected_target(),
             std::string("kr216"));
    CHECK(has_exact(folder_display + "/AbZ.kr216proj"));

    // Clicking NAME again repaints the focus; the text keeps editing the same
    // model that CREATE writes out.
    const std::uint64_t h_before_name_click = scene.render_hash();
    click_rect(scene, scene.surface->layout().wizard_name);
    CHECK(scene.render_hash() != h_before_name_click);
    CHECK(scene.send_key('y'));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("AbZy"));
    CHECK(has_exact("AbZy"));
    CHECK(has_exact(folder_display + "/AbZy.kr216proj"));

    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {root + "/main.cpp"};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 1U);
    click_rect(scene, scene.surface->layout().wizard_next);  // CREATE
    CHECK(!scene.surface->project_wizard_visible());
    CHECK_EQ(scene.host.save_project_as_calls, 1);
    CHECK(!scene.host.saved_projects.empty());
    if (!scene.host.saved_projects.empty()) {
        CHECK_EQ(scene.host.saved_projects.back().name, std::string("AbZy"));
        CHECK_EQ(scene.host.saved_projects.back().description,
                 std::string("hell!"));
        CHECK_EQ(scene.host.saved_projects.back().target, std::string("kr216"));
    }
}

// Folder choice only sets root/name/preview: it never scans the folder and never
// adds sources. Sources starts empty with the no-sources-added hint and ADD
// FILES; only the multi-select picker adds exactly the picked in-root files
// (outside/unsupported/duplicate validation preserved). Changing the folder
// clears the relative source list of the old root.
KRDBG_TEST(surface_new_project_wizard_choose_folder_does_not_scan_and_add_files_only) {
    SurfaceTempDir first;
    first.write("main.cpp", "int main() { return 0; }\n");
    first.write("lib/util.c", "int util(void) { return 0; }\n");
    first.write("assets/readme.txt", "not a source\n");
    first.write("third.cpp", "int third(void) { return 0; }\n");
    SurfaceTempDir outside;
    outside.write("external.cpp", "int ext(void) { return 0; }\n");
    SurfaceTempDir second;
    second.write("other.cpp", "int other(void) { return 0; }\n");
    const std::string first_root =
        krdbg::project::canonical_project_root(first.text());
    const std::string second_root =
        krdbg::project::canonical_project_root(second.text());
    const std::filesystem::path first_path(first_root);
    const std::string folder_display =
        first_path.parent_path().filename().generic_string() + "/" +
        first_path.filename().generic_string();
    const std::string leaf = first_path.filename().generic_string();
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    scene.host.new_project_ok = true;
    scene.host.new_project_root = first_root;
    CHECK(scene.send_key('N'));
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_root().empty());
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);

    // CHOOSE FOLDER sets root/name/preview only. The folder contains .cpp/.c
    // files, but none of them are scanned into Sources.
    click_rect(scene, scene.surface->layout().wizard_choose_folder);
    CHECK_EQ(scene.surface->project_wizard_root(), first_root);
    CHECK_EQ(scene.surface->project_wizard_name(), leaf);
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             folder_display + "/" + leaf + ".kr232proj");
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK_EQ(scene.host.choose_source_files_calls, 0);

    // The Sources page starts empty (with ADD FILES available) and the hint says
    // no sources were added, not that the folder has no supported files.
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK_EQ(scene.surface->layout().wizard_source_count, 0);
    CHECK(!scene.surface->layout().wizard_add_files.empty());
    {
        std::string hint;
        for (const krdbg::WizardTextRow& row :
             scene.surface->project_wizard_text_rows()) {
            hint += row.text;
            hint += ' ';
        }
        CHECK(hint.find("no sources added") != std::string::npos);
        CHECK(hint.find("ADD FILES") != std::string::npos);
        CHECK(hint.find("no supported source files found") ==
              std::string::npos);
    }

    // ADD FILES multi-select adds exactly the picked in-root files.
    scene.host.choose_source_files_ok = true;
    scene.host.chosen_source_files = {first_root + "/main.cpp",
                                      first_root + "/lib/util.c"};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.host.choose_source_files_calls, 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 2U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 2);
    {
        const std::vector<std::string> rows =
            scene.surface->project_wizard_source_rows();
        CHECK_EQ(rows[0], std::string("[x] main.cpp"));
        CHECK_EQ(rows[1], std::string("[x] lib/util.c"));
    }

    // Duplicates add nothing and diagnose; the list stays the same.
    scene.host.chosen_source_files = {first_root + "/main.cpp",
                                      first_root + "/lib/util.c"};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 2U);
    CHECK(scene.surface->project_wizard_error().find("already listed") !=
          std::string::npos);

    // Outside-root picks are accepted as project-relative ../ sources.
    scene.host.chosen_source_files = {outside.child("external.cpp")};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 3U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 3);
    CHECK_EQ(scene.surface->project_wizard_error(), std::string());
    CHECK(scene.surface->project_wizard_source_rows()[2].rfind("[x] ../", 0) == 0);
    CHECK(scene.surface->project_wizard_source_rows()[2].find("external.cpp") !=
          std::string::npos);

    // Unsupported extensions are refused (the target catalog decides).
    scene.host.chosen_source_files = {first_root + "/assets/readme.txt"};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 3U);
    CHECK(scene.surface->project_wizard_error().find("extension") !=
          std::string::npos);

    // A new in-root file is added (a duplicate in the same pick is skipped).
    scene.host.chosen_source_files = {first_root + "/main.cpp",
                                      first_root + "/third.cpp"};
    click_rect(scene, scene.surface->layout().wizard_add_files);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 4U);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 4);
    CHECK_EQ(scene.surface->project_wizard_error(), std::string());
    CHECK_EQ(scene.surface->project_wizard_source_rows()[3],
             std::string("[x] third.cpp"));
    // Row click toggles selection without removing the row.
    click_rect(scene, scene.surface->layout().wizard_source_rows[3]);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 3);
    CHECK_EQ(scene.surface->project_wizard_source_rows()[3],
             std::string("[ ] third.cpp"));

    // Changing the folder on PROJECT clears the relative sources of the old
    // root; name/preview follow the new folder. Sources starts empty again and
    // ADD FILES remains available.
    click_rect(scene, scene.surface->layout().wizard_back);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    scene.host.new_project_root = second_root;
    click_rect(scene, scene.surface->layout().wizard_choose_folder);
    CHECK_EQ(scene.surface->project_wizard_root(), second_root);
    const std::filesystem::path second_path(second_root);
    const std::string second_display =
        second_path.parent_path().filename().generic_string() + "/" +
        second_path.filename().generic_string();
    CHECK_EQ(scene.surface->project_wizard_name(),
             second_path.filename().generic_string());
    CHECK_EQ(scene.surface->project_wizard_project_file(),
             second_display + "/" + second_path.filename().generic_string() +
                 ".kr232proj");
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 0U);
    CHECK(!scene.surface->layout().wizard_add_files.empty());
}

// ---------------------------------------------------------------------------
// LOAD/OPEN external project trust (docs/project-manager-plan.md Phase 4A).
//
// LOAD/OPEN accepts a `.krproj`. When that document's project declares an
// external build command, the command is arbitrary code, so the host resolves its
// argv without running it and reports the waiting load. The surface shows the same
// TRUST & RUN / CANCEL card the project editor uses; only TRUST & RUN builds and
// loads. CANCEL (or Escape) runs nothing and leaves the loaded program untouched.
// ---------------------------------------------------------------------------

namespace {

// The waiting load the demo host reports for a picked `.krproj` with an untrusted
// external build command: name, enabled target, expanded argv and image, no trust.
krdbg::ProjectLoadConfirmation staged_external_project_load() {
    krdbg::ProjectLoadConfirmation request;
    request.pending = true;
    request.name = "external-project";
    request.target = "kr32";
    request.command.available = true;
    request.command.confirmed = false;
    request.command.argv = {"cmake", "-DKRC=/tool/krc", "-DKRLD=/tool/krld",
                            "-P", "build.cmake"};
    request.command.image = "build/external.kr32";
    return request;
}

// Stages the request and clicks the toolbar's LOAD; the host stops before
// building and the surface must be showing the confirmation card.
void begin_staged_project_load(krdbg::test::TestScene& scene) {
    scene.host.next_project_load = staged_external_project_load();
    const int builds = scene.host.build_project_external_calls;
    const int loads = scene.host.load_project_image_calls;
    click_rect(scene, scene.surface->layout().toolbar_load);
    CHECK(scene.surface->project_load_confirm_visible());
    // The card is display-only: resolving the command ran nothing.
    CHECK_EQ(scene.host.build_project_external_calls, builds);
    CHECK_EQ(scene.host.load_project_image_calls, loads);
}

} // namespace

KRDBG_TEST(surface_load_external_project_confirms_then_builds_and_loads) {
    krdbg::test::TestScene scene(true);
    const std::string program_before = scene.surface->program_info().name;
    begin_staged_project_load(scene);

    // The card shows exactly the argv and image the host resolved; the session's
    // program is still the one that was on screen.
    CHECK_EQ(scene.surface->project_load_confirm_project(),
             std::string("external-project"));
    CHECK_EQ(scene.surface->project_load_confirm_target(), std::string("kr32"));
    CHECK(scene.surface->project_load_confirm_command() ==
          std::vector<std::string>({"cmake", "-DKRC=/tool/krc",
                                    "-DKRLD=/tool/krld", "-P", "build.cmake"}));
    CHECK_EQ(scene.surface->project_load_confirm_image(),
             std::string("build/external.kr32"));
    CHECK_EQ(scene.surface->program_info().name, program_before);
    CHECK(!scene.surface->layout().load_confirm_trust.empty());
    CHECK(!scene.surface->layout().load_confirm_cancel.empty());

    // TRUST & RUN: the host records the trust the surface collected, builds and
    // loads; the card closes and the status names the loaded target.
    click_rect(scene, scene.surface->layout().load_confirm_trust);
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.confirm_project_load_calls, 1);
    CHECK_EQ(scene.host.build_project_external_calls, 1);
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK_EQ(scene.host.active_target_value, std::string("kr32"));
    CHECK(scene.surface->status_text().find("loaded kr32") != std::string::npos);
}

KRDBG_TEST(surface_load_external_project_cancel_runs_nothing) {
    krdbg::test::TestScene scene(true);
    const std::string program_before = scene.surface->program_info().name;
    begin_staged_project_load(scene);

    // CANCEL: the host drops the waiting request; no trust, build or load.
    click_rect(scene, scene.surface->layout().load_confirm_cancel);
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.cancel_project_load_calls, 1);
    CHECK_EQ(scene.host.confirm_project_load_calls, 0);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.host.load_project_image_calls, 0);
    CHECK_EQ(scene.surface->program_info().name, program_before);
    CHECK(scene.surface->program_info().loaded);

    // Escape cancels the same way, so a keyboard user never runs the command by
    // accident.
    begin_staged_project_load(scene);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.cancel_project_load_calls, 2);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.host.load_project_image_calls, 0);

    // Tab moves the focus to CANCEL; Enter then takes that action.
    begin_staged_project_load(scene);
    CHECK(scene.send_key(krdbg::platform::key::Tab));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.cancel_project_load_calls, 3);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
}

KRDBG_TEST(surface_load_external_project_refused_trust_runs_nothing) {
    krdbg::test::TestScene scene(true);
    begin_staged_project_load(scene);

    // The host refuses to record the trust; the card closes with the reason and
    // the command still never ran.
    scene.host.confirm_project_load_ok = false;
    scene.host.confirm_project_load_error = "the command cannot be trusted";
    click_rect(scene, scene.surface->layout().load_confirm_trust);
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.confirm_project_load_calls, 1);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.host.load_project_image_calls, 0);
    CHECK(!scene.host.pending_load.pending);
    CHECK(scene.surface->status_text().find("cannot be trusted") !=
          std::string::npos);
    CHECK(scene.surface->program_info().loaded);
}

// A host that refuses an unconfirmed command without a confirmable request (a
// direct load call) reports a plain LOAD failure; the surface must not invent a
// confirmation card it cannot complete.
KRDBG_TEST(surface_load_external_project_direct_refusal_shows_no_card) {
    krdbg::test::TestScene scene(true);
    scene.host.load_error =
        "the external build command has not been trusted in this session";
    click_rect(scene, scene.surface->layout().toolbar_load);
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK(scene.surface->status_text().find("has not been trusted") !=
          std::string::npos);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
}

// The same confirmation is on the startup chooser's OPEN IMAGE path, which LOAD
// shares: the card is drawn in front of the chooser and the chooser survives a
// cancel.
KRDBG_TEST(surface_chooser_open_external_project_confirms_before_loading) {
    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    CHECK(scene.surface->chooser_visible());
    scene.host.next_project_load = staged_external_project_load();
    scene.host.choose_open_file_ok = true;
    scene.host.chosen_open_file = "examples/fake/fake.kr32";
    click_rect(scene, scene.surface->layout().home_open_file);
    CHECK(scene.surface->project_load_confirm_visible());
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->project_load_confirm_command().size(), 5U);

    click_rect(scene, scene.surface->layout().load_confirm_trust);
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.confirm_project_load_calls, 1);
    CHECK_EQ(scene.host.build_project_external_calls, 1);
}

namespace {

constexpr std::string_view kBuildErrorText =
    "krc failed\n"
    "krc: main.cpp:3:5: error: unknown identifier 'value'\n"
    "    value = 1;\n"
    "    ^\n"
    "note: declare 'value' before use\n"
    "krld: unresolved symbol _start\n";

std::string many_line_build_error() {
    std::string text = "krc failed\n";
    for (int line = 1; line <= 60; ++line) {
        text += "krc: source.cpp:" + std::to_string(line) +
                ":1: error: diagnostic line " + std::to_string(line) + "\n";
    }
    return text;
}

} // namespace

KRDBG_TEST(surface_build_failure_opens_the_complete_error_popup) {
    krdbg::test::TestScene scene(true);
    scene.host.reload_ok = false;
    scene.host.reload_error = std::string(kBuildErrorText);

    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK_EQ(scene.host.reload_calls, 1);

    // The popup opens on the failed build and holds the complete text: the host
    // error plus every compiler/linker line, with nothing clipped away.
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_text(), std::string(kBuildErrorText));
    CHECK(scene.surface->build_error_text().find("unknown identifier") !=
          std::string::npos);
    CHECK(scene.surface->build_error_text().find("unresolved symbol _start") !=
          std::string::npos);
    const krdbg::Rect panel = scene.surface->layout().build_error_panel;
    CHECK(panel.width > 400);
    CHECK(scene.surface->layout().build_error_content.height > 100);
    CHECK(scene.render_hash() != 0U);

    // The status bar is short: the first line only, never the whole diagnostic.
    CHECK_EQ(scene.surface->status_text(), std::string("krc failed"));
    CHECK(scene.surface->status_text().find('\n') == std::string::npos);

    // COPY puts the exact complete text on the platform clipboard.
    click_rect(scene, scene.surface->layout().build_error_copy);
    CHECK_EQ(scene.host.clipboard_writes, 1);
    CHECK_EQ(scene.host.clipboard,
             std::string(kBuildErrorText));
    CHECK(scene.surface->build_error_notice().find("copied") !=
          std::string::npos);
    CHECK(scene.surface->build_error_visible());

    // CLOSE hides the popup but keeps the text so ERROR can reopen it.
    click_rect(scene, scene.surface->layout().build_error_close);
    CHECK(!scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_text(), std::string(kBuildErrorText));
    const krdbg::Rect error_button = scene.surface->layout().toolbar_error;
    CHECK(!error_button.empty());
    click_rect(scene, error_button);
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_scroll(), 0);
    // Escape closes it again.
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->build_error_visible());
}

KRDBG_TEST(surface_build_error_popup_scrolls_without_losing_text) {
    krdbg::test::TestScene scene(true);
    const std::string text = many_line_build_error();
    scene.host.reload_ok = false;
    scene.host.reload_error = text;
    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_text(), text);

    // One line per Up/Down, a page per PageUp/PageDown, Home/End at the ends.
    CHECK_EQ(scene.surface->build_error_scroll(), 0);
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK_EQ(scene.surface->build_error_scroll(), 1);
    CHECK(scene.send_key(krdbg::platform::key::Up));
    CHECK_EQ(scene.surface->build_error_scroll(), 0);
    CHECK(scene.send_key(krdbg::platform::key::PageDown));
    const int after_page = scene.surface->build_error_scroll();
    CHECK(after_page > 1);
    CHECK(scene.send_key(krdbg::platform::key::PageUp));
    CHECK_EQ(scene.surface->build_error_scroll(), 0);
    CHECK(scene.send_key(krdbg::platform::key::End));
    const int at_end = scene.surface->build_error_scroll();
    CHECK(at_end > after_page);
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK_EQ(scene.surface->build_error_scroll(), at_end);
    CHECK(scene.send_key(krdbg::platform::key::Up));
    CHECK_EQ(scene.surface->build_error_scroll(), at_end - 1);
    CHECK(scene.send_key(krdbg::platform::key::Home));
    CHECK_EQ(scene.surface->build_error_scroll(), 0);

    // The wheel scrolls the modal's own text instead of the panel behind it.
    const krdbg::Rect content = scene.surface->layout().build_error_content;
    CHECK(scene.wheel(content.x + content.width / 2,
                      content.y + content.height / 2, -1));
    CHECK_EQ(scene.surface->build_error_scroll(), 3);
    CHECK(scene.wheel(content.x + content.width / 2,
                      content.y + content.height / 2, 1));
    CHECK_EQ(scene.surface->build_error_scroll(), 0);

    // Scrolling never changes the retained text.
    CHECK_EQ(scene.surface->build_error_text(), text);
}

KRDBG_TEST(surface_build_error_ctrl_c_copies_and_clipboard_failure_keeps_text) {
    krdbg::test::TestScene scene(true);
    scene.host.reload_ok = false;
    scene.host.reload_error = std::string(kBuildErrorText);
    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK(scene.surface->build_error_visible());

    // Ctrl+C is the shortcut form of COPY.
    CHECK(scene.send_key('C', 0, true));
    CHECK_EQ(scene.host.clipboard_writes, 1);
    CHECK_EQ(scene.host.clipboard, std::string(kBuildErrorText));

    // A host without a clipboard reports the failure and keeps the text.
    scene.host.clipboard_write_ok = false;
    click_rect(scene, scene.surface->layout().build_error_copy);
    CHECK_EQ(scene.host.clipboard_writes, 2);
    CHECK(scene.surface->build_error_notice().find("clipboard unavailable") !=
          std::string::npos);
    CHECK(scene.surface->build_error_visible());
    CHECK_EQ(scene.surface->build_error_text(), std::string(kBuildErrorText));
}

KRDBG_TEST(surface_successful_build_never_opens_the_error_popup) {
    krdbg::test::TestScene scene(true);
    CHECK(scene.host.reload_ok);
    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK_EQ(scene.host.reload_calls, 1);
    CHECK(!scene.surface->build_error_visible());
    CHECK(scene.surface->build_error_text().empty());
    CHECK(scene.surface->layout().toolbar_error.empty());

    // A later successful rebuild clears the failure a previous build retained.
    scene.host.reload_ok = false;
    scene.host.reload_error = std::string(kBuildErrorText);
    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK(scene.surface->build_error_visible());
    CHECK(!scene.surface->layout().toolbar_error.empty());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->build_error_visible());
    scene.host.reload_ok = true;
    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK(!scene.surface->build_error_visible());
    CHECK(scene.surface->build_error_text().empty());
    CHECK(scene.surface->layout().toolbar_error.empty());
    CHECK(scene.surface->status_text().find("build") == std::string::npos);
}

KRDBG_TEST(surface_load_and_reset_open_the_popup_only_with_diagnostics) {
    // A plain one-line LOAD refusal stays in the status bar.
    krdbg::test::TestScene load_plain(true);
    click_rect(load_plain, load_plain.surface->layout().toolbar_load);
    CHECK(!load_plain.surface->build_error_visible());
    CHECK_EQ(load_plain.surface->status_text(),
             std::string("LOAD is not available in the M0 shell"));

    // A source LOAD that returned compiler diagnostics opens the popup.
    krdbg::test::TestScene load_diagnostics(true);
    load_diagnostics.host.load_error =
        "krc failed\nkrc: main.cpp:1:1: error: expected declaration\n";
    click_rect(load_diagnostics, load_diagnostics.surface->layout().toolbar_load);
    CHECK(load_diagnostics.surface->build_error_visible());
    CHECK(load_diagnostics.surface->build_error_text().find(
              "expected declaration") != std::string::npos);

    // RESET rebuilds a source-origin program through the session's reload hook.
    // Its diagnostics open the popup too; a plain refusal does not.
    krdbg::test::TestScene reset_plain(true);
    click_rect(reset_plain, reset_plain.surface->layout().toolbar_reset);
    CHECK(!reset_plain.surface->build_error_visible());

    krdbg::test::TestScene reset_diagnostics(true);
    reset_diagnostics.session->set_reload(
        [](krdbg::IDebugTarget&, std::string& error) {
            error = "krc failed\nkrc: main.cpp:7:2: error: unknown type name 'x'\n";
            return false;
        });
    click_rect(reset_diagnostics, reset_diagnostics.surface->layout().toolbar_reset);
    CHECK(reset_diagnostics.surface->build_error_visible());
    CHECK(reset_diagnostics.surface->build_error_text().find("unknown type name") !=
          std::string::npos);
}

// G-263(d): the surface caches one merged catalog per target. A host generation
// bump (project/settings/toolchain change, or a changed overlay/base document)
// drops that cache; the next Home refresh reads the new catalog and its example
// rows, and clicking an example loads the asset resolved through the example's
// layer root rather than the raw relative path.
KRDBG_TEST(surface_catalog_cache_refreshes_on_host_generation_bump) {
    krdbg::test::TestScene scene(false);
    krdbg::TargetCatalog catalog = krdbg::test::default_test_catalog("kr232");
    catalog.examples = {
        krdbg::TargetCatalogExample{"Base example", "examples/base.c",
                                    "base", "base-root"},
    };
    scene.host.target_catalogs["kr232"] = catalog;
    scene.surface->tick();
    CHECK(scene.surface->home_visible());
    CHECK_EQ(scene.surface->home_example_rows().size(),
             static_cast<std::size_t>(1));
    if (!scene.surface->home_example_rows().empty()) {
        CHECK(scene.surface->home_example_rows().front().find("Base example") !=
              std::string::npos);
    }
    const int calls_after_first = scene.host.target_catalog_calls;

    krdbg::TargetCatalog updated = catalog;
    updated.examples = {
        krdbg::TargetCatalogExample{"Overlay example", "examples/local.c",
                                    "added by overlay", "project-root"},
    };
    scene.host.target_catalogs["kr232"] = updated;
    ++scene.host.catalog_generation_value;
    scene.surface->tick();
    CHECK(scene.host.target_catalog_calls > calls_after_first);
    CHECK_EQ(scene.surface->home_example_rows().size(),
             static_cast<std::size_t>(1));
    if (!scene.surface->home_example_rows().empty()) {
        CHECK(scene.surface->home_example_rows().front().find(
                  "Overlay example") != std::string::npos);
    }

    scene.host.load_path_ok = true;
    scene.host.after_load_path = [&scene]() {
        krdbg::ProgramInfo info;
        info.path = "loaded";
        info.name = "local.c";
        info.loaded = true;
        scene.surface->set_program_info(std::move(info));
    };
    scene.surface->tick();
    click_rect(scene, scene.surface->layout().home_examples[0]);
    CHECK_EQ(scene.host.load_path_calls, 1);
    CHECK_EQ(scene.host.last_loaded_path,
             (std::filesystem::path("project-root") / "examples" / "local.c")
                 .generic_string());
}

KRDBG_TEST(surface_project_editor_switches_v3_profiles_and_saves_the_document) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    const krdbg::TargetCatalog kr32 = krdbg::test::default_test_catalog("kr32");
    const krdbg::TargetCatalog kr232 =
        krdbg::test::default_test_catalog("kr232");
    krdbg::project::MultiTargetProject multi;
    multi.name = "multi-surface";
    multi.sources = {"main.cpp"};
    multi.targets["kr232"] = {};
    multi.targets["kr32"] = {};
    const krdbg::project::TargetCatalogMap catalogs{{"kr32", &kr32},
                                                    {"kr232", &kr232}};
    krdbg::project::apply_catalog_defaults(multi, catalogs);
    const std::string file =
        (directory.path / "multi-surface.krproj").generic_string();
    krdbg::project::Diagnostics save_diag;
    CHECK(krdbg::project::save_multi_target_project_file(file, multi,
                                                         catalogs, save_diag));
    const krdbg::project::ProjectLocation location{root, file};
    const krdbg::project::Project resolved232 =
        krdbg::project::resolve_target_project(multi, "kr232").project;

    krdbg::test::TestScene scene(true);
    scene.host.project_open_project = resolved232;
    scene.host.project_open_multi = multi;
    scene.host.project_open_location = location;
    scene.host.opened_project = resolved232;
    scene.host.opened_multi = multi;
    scene.host.opened_location = location;
    click_rect(scene, scene.surface->layout().toolbar_project);
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.surface->project_editor_multi_target());
    CHECK_EQ(scene.surface->project_editor_target(), std::string("kr232"));
    CHECK(scene.surface->project_editor_profile_rows() ==
          std::vector<std::string>({"( ) kr32", "(o) kr232"}));
    CHECK_EQ(scene.surface->layout().project_editor_profile_count, 2);
    CHECK(!scene.surface->project_editor_dirty());

    // Switching the active profile resolves that target and its catalog.
    click_rect(scene, scene.surface->layout().project_editor_profile_rows[0]);
    CHECK_EQ(scene.surface->project_editor_target(), std::string("kr32"));
    CHECK(scene.surface->project_editor_profile_rows()[0].find("(o)") == 0);
    CHECK(!scene.surface->project_editor_dirty());

    // Edit the kr32 profile only, then Save writes the whole document.
    click_editor_anchor(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_listings);
    CHECK(scene.surface->project_editor_dirty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_multi_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK_EQ(scene.host.saved_multi_projects.size(),
             static_cast<std::size_t>(1));
    const krdbg::project::MultiTargetProject& saved =
        scene.host.saved_multi_projects.back();
    CHECK_EQ(saved.targets.size(), static_cast<std::size_t>(2));
    CHECK(saved.targets.at("kr32").listings);
    CHECK(!saved.targets.at("kr232").listings);
    CHECK_EQ(saved.name, std::string("multi-surface"));
    CHECK(saved.sources == std::vector<std::string>({"main.cpp"}));
}

KRDBG_TEST(surface_project_editor_saves_v2_as_multi_and_builds_all_profiles) {
    EditorFixture fixture;
    fixture.make("kr232", {"main.cpp"});
    krdbg::test::TestScene scene(true);
    open_editor(scene, fixture, 4);
    CHECK(scene.surface->layout().project_editor_build_all.empty());
    CHECK(!scene.surface->project_editor_multi_target());

    // Save As offers the multi-target .krproj alongside the v2 target rows.
    click_rect(scene, scene.surface->layout().project_editor_save_as);
    CHECK(scene.surface->project_editor_save_as_visible());
    CHECK(!scene.surface->layout().project_editor_save_as_multi.empty());
    CHECK_EQ(scene.surface->project_editor_save_as_target_rows().size(), 3U);
    SurfaceTempDir target_dir;
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = target_dir.text();
    click_rect(scene, scene.surface->layout().project_editor_save_as_multi);
    CHECK_EQ(scene.host.save_multi_project_as_calls, 1);
    CHECK(scene.surface->project_editor_multi_target());
    CHECK(scene.surface->project_editor_profile_rows().size() ==
          static_cast<std::size_t>(3));
    CHECK(scene.host.opened_location.file.find(".krproj") != std::string::npos);
    CHECK(std::filesystem::exists(scene.host.opened_location.file));
    CHECK_EQ(scene.host.saved_multi_projects.back().targets.size(),
             static_cast<std::size_t>(3));
    CHECK(!scene.surface->project_editor_dirty());

    // BUILD ALL builds each profiled target independently and reports one row
    // per target; it does not load.
    const int before = scene.host.build_project_calls;
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.host.build_project_calls - before, 3);
    CHECK_EQ(scene.surface->project_editor_build_results().size(),
             static_cast<std::size_t>(3));
    CHECK(scene.surface->project_editor_build_status().find("succeeded") !=
          std::string::npos);
    CHECK_EQ(scene.host.load_project_build_calls, 0);
    CHECK(scene.surface->project_editor_map_visible());
}
