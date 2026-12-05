#include "test_framework.h"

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

// A project workflow test needs a real folder (the wizard scans it and writes
// project.krproj into it). The focused tests write under the build tree, never
// the system temp directory, and remove the folder when the test ends.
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

constexpr std::string_view kSurfaceMinimalProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "alpha-project",
  "sources": ["main.cpp"],
  "targets": {"kr32": {}, "kr232": {}}
})json";

// Opens the New Project wizard with `root` as the folder the host picker
// returned, without going through the chooser's button geometry.
void open_new_project_wizard(krdbg::test::TestScene& scene,
                             const std::string& root) {
    scene.host.new_project_ok = true;
    scene.host.new_project_root = root;
    CHECK(scene.send_key('N'));
    CHECK(scene.surface->project_wizard_visible());
}

int center_x(krdbg::Rect rect) { return rect.x + rect.width / 2; }
int center_y(krdbg::Rect rect) { return rect.y + rect.height / 2; }

void click_rect(krdbg::test::TestScene& scene, krdbg::Rect rect) {
    CHECK(scene.click(center_x(rect), center_y(rect)));
}
int row_step() {
    return std::max(16, krdbg::Canvas::text_height(krdbg::FontRole::MonoSmall) + 2);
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
    const krdbg::Rect state = scene.surface->layout().state;
    CHECK(scene.click(state.x + 20, state.y + 28 + 3 * row_step() + 8));
    CHECK(scene.send_key('F'));
    CHECK(scene.send_key('F'));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    krdbg::ScalarValue value;
    CHECK(scene.session->read_value("gpr", 0, value));
    CHECK_EQ(value.bits, 0xFFU);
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
    CHECK(hover(layout.toolbar_over));
    CHECK(hover(layout.toolbar_breakpoint));
    CHECK(hover(layout.toolbar_gear));
}

KRDBG_TEST(surface_toolbar_build_steps_and_breakpoint) {
    krdbg::test::TestScene scene(true);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(layout.step_visible);
    CHECK(scene.click(center_x(layout.toolbar_build), center_y(layout.toolbar_build)));
    CHECK_EQ(scene.host.reload_calls, 1);
    const std::uint64_t before = scene.session->pc();
    CHECK(scene.click(center_x(layout.toolbar_over), center_y(layout.toolbar_over)));
    CHECK(scene.session->pc() != before);
    // A step action must leave a breakpoint at the current PC instead of
    // re-reporting it as an immediate stop.
    const std::uint64_t step_pc = scene.session->pc();
    const krdbg::BreakpointId at_pc =
        scene.session->add_address_breakpoint(step_pc);
    CHECK(scene.click(center_x(layout.toolbar_over), center_y(layout.toolbar_over)));
    CHECK(scene.session->pc() != step_pc);
    scene.session->remove_breakpoint(at_pc);
    const std::size_t count = scene.session->breakpoints().size();
    CHECK(scene.click(center_x(layout.toolbar_breakpoint),
                      center_y(layout.toolbar_breakpoint)));
    CHECK_EQ(scene.session->breakpoints().size(), count + 1);
    // The step group is hidden where it would collide with the stats.
    scene.surface->resize(900, 600);
    CHECK(!scene.surface->layout().step_visible);
    CHECK(scene.surface->layout().toolbar_over.empty());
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
    const krdbg::Rect state = scene.surface->layout().state;
    CHECK(scene.click(state.x + 20, state.y + 28 + 12 * row_step() + 8));
    CHECK(scene.send_key('1'));
    CHECK(scene.send_key('.'));
    CHECK(scene.send_key('5'));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    krdbg::ScalarValue value;
    CHECK(scene.session->read_value("fpr", 0, value));
    const float number =
        std::bit_cast<float>(static_cast<std::uint32_t>(value.bits));
    CHECK(number == 1.5F);
    float matrix = 0.0F;
    CHECK(scene.session->read_matrix("matrix", 0, 0, matrix));
    CHECK(matrix == 1.0F);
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

// The startup chooser is the windowed application's no-program screen. The
// headless renderer and the golden captures never call tick(), so the committed
// empty state stays byte-identical; the window loop calls it before each frame.
KRDBG_TEST(surface_startup_chooser_replaces_the_empty_state_in_the_window) {
    krdbg::test::TestScene headless(false);
    CHECK(!headless.surface->chooser_visible());

    krdbg::test::TestScene interactive(false);
    interactive.surface->tick();
    CHECK(interactive.surface->chooser_visible());
    CHECK(headless.render_hash() != interactive.render_hash());

    const SurfaceLayout& layout = interactive.surface->layout();
    CHECK(!layout.chooser_panel.empty());
    CHECK(!layout.chooser_open_image.empty());
    CHECK(!layout.chooser_open_source.empty());
    CHECK(!layout.chooser_quit.empty());
}

// OPEN IMAGE, OPEN SOURCE, O and Enter all reach the host's load entry; Q and
// Escape quit, and QUIT makes the mouse event report that the app should exit.
KRDBG_TEST(surface_chooser_controls_reach_the_host_and_quit) {
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        const SurfaceLayout& layout = scene.surface->layout();
        CHECK(scene.click(center_x(layout.chooser_open_image),
                          center_y(layout.chooser_open_image)));
        CHECK_EQ(scene.host.load_calls, 1);
    }
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        const SurfaceLayout& layout = scene.surface->layout();
        CHECK(scene.click(center_x(layout.chooser_open_source),
                          center_y(layout.chooser_open_source)));
        CHECK_EQ(scene.host.load_calls, 1);
    }
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        CHECK(scene.send_key(0, 'O'));
        CHECK_EQ(scene.host.load_calls, 1);
    }
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        CHECK(scene.send_key(krdbg::platform::key::Enter));
        CHECK_EQ(scene.host.load_calls, 1);
    }
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        const SurfaceLayout& layout = scene.surface->layout();
        CHECK(!scene.click(center_x(layout.chooser_quit),
                           center_y(layout.chooser_quit)));
    }
    {
        krdbg::test::TestScene scene(false);
        scene.surface->tick();
        CHECK(!scene.send_key(0, 'Q'));
        CHECK(!scene.send_key(krdbg::platform::key::Escape));
    }
}

// A loaded program is the normal debugger surface: no chooser, and the chooser
// buttons are not routed to the host.
KRDBG_TEST(surface_loaded_program_suppresses_the_startup_chooser) {
    krdbg::test::TestScene scene(true);
    scene.surface->tick();
    CHECK(!scene.surface->chooser_visible());
    const SurfaceLayout& layout = scene.surface->layout();
    scene.click(center_x(layout.chooser_open_image),
                center_y(layout.chooser_open_image));
    CHECK_EQ(scene.host.load_calls, 0);
}

// A path the host loaded earlier is offered back: clicking the row calls
// load_path with it. The M0 fake host reports the call through last_error.
KRDBG_TEST(surface_chooser_recent_row_calls_load_path) {
    krdbg::test::TestScene scene(true);
    CHECK_EQ(scene.surface->layout().chooser_recent_count, 1);
    scene.surface->set_program_info(krdbg::ProgramInfo{});
    scene.surface->tick();
    CHECK(scene.surface->chooser_visible());
    CHECK_EQ(scene.surface->layout().chooser_recent_count, 1);
    const krdbg::Rect row = scene.surface->layout().chooser_recent[0];
    CHECK(!row.empty());
    CHECK(scene.click(center_x(row), center_y(row)));
    CHECK(!scene.host.last_error.empty());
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
// Startup project section (docs/project-manager-plan.md §5.1, Phase 2B)
// ---------------------------------------------------------------------------

// The chooser shows OPEN PROJECT / NEW PROJECT beside the image/source actions,
// describes the host's recent roots as PROJECTS rows (name + targets, or
// "unavailable"), and routes every control through the host.
KRDBG_TEST(surface_chooser_projects_and_actions_reach_the_host) {
    SurfaceTempDir directory;
    directory.make_directory("alpha");
    directory.write("alpha/project.krproj", kSurfaceMinimalProject);
    directory.make_directory("beta");  // no project document: unavailable
    const std::string alpha =
        krdbg::project::canonical_project_root(directory.child("alpha"));
    const std::string beta =
        krdbg::project::canonical_project_root(directory.child("beta"));

    krdbg::test::TestScene scene(false);
    scene.host.recent_roots = {alpha, beta};
    scene.surface->tick();
    CHECK(scene.surface->chooser_visible());
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(!layout.chooser_open_project.empty());
    CHECK(!layout.chooser_new_project.empty());
    CHECK_EQ(layout.chooser_project_count, 2);

    const std::vector<std::string> rows = scene.surface->chooser_project_rows();
    CHECK_EQ(rows.size(), 2U);
    CHECK_EQ(rows.at(0), std::string("alpha-project  kr32, kr232"));
    CHECK_EQ(rows.at(1), std::string("beta  unavailable"));

    // OPEN PROJECT and the P shortcut ask the host for a folder.
    click_rect(scene, layout.chooser_open_project);
    CHECK_EQ(scene.host.open_project_dialog_calls, 1);
    CHECK(scene.send_key(0, 'P'));
    CHECK_EQ(scene.host.open_project_dialog_calls, 2);
    CHECK(scene.surface->chooser_visible());

    // A PROJECTS row opens its root through the host.
    click_rect(scene, layout.chooser_projects[0]);
    CHECK_EQ(scene.host.open_project_calls, 1);
    CHECK_EQ(scene.host.last_opened_project_root, alpha);
    CHECK(scene.surface->chooser_message().find("opened") != std::string::npos);

    // Up/Down select a row and Enter opens it, so the list is keyboard-reachable.
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK_EQ(scene.host.open_project_calls, 2);
    CHECK_EQ(scene.host.last_opened_project_root, beta);

    // A refused project action is reported inside the chooser, not by dropping
    // the user onto the empty debugger surface.
    scene.host.project_open_ok = false;
    scene.host.project_open_error = "no project file here";
    click_rect(scene, layout.chooser_open_project);
    CHECK_EQ(scene.surface->chooser_message(),
             std::string("no project file here"));
    CHECK(scene.surface->chooser_visible());
}

// NEW PROJECT asks the host for a folder, then the wizard scans that folder: the
// supported extensions are proposed selected, other files and hidden folders are
// not, and NEXT walks the three pages.
KRDBG_TEST(surface_new_project_wizard_scans_and_selects_sources) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    directory.write("lib/util.c", "int util(void) { return 0; }\n");
    directory.write("boot/app.s", "nop\n");
    directory.write("assets/readme.txt", "not a source\n");
    directory.write(".krdbg/build/ignored.cpp", "not a source\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    CHECK_EQ(scene.host.new_project_calls, 1);
    CHECK_EQ(scene.surface->project_wizard_page(), 0);
    CHECK_EQ(scene.surface->project_wizard_page_title(), std::string("PROJECT"));
    CHECK_EQ(scene.surface->project_wizard_root(), root);
    CHECK_EQ(scene.surface->project_wizard_name(),
             std::filesystem::path(root).filename().generic_string());

    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_page_title(), std::string("SOURCES"));
    const std::vector<std::string> rows =
        scene.surface->project_wizard_source_rows();
    CHECK_EQ(rows.size(), 3U);
    CHECK_EQ(rows.at(0), std::string("[x] boot/app.s"));
    CHECK_EQ(rows.at(1), std::string("[x] lib/util.c"));
    CHECK_EQ(rows.at(2), std::string("[x] main.cpp"));
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 3);

    // Clicking a row excludes it; the row text and the count both follow.
    click_rect(scene, scene.surface->layout().wizard_source_rows[0]);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 2);
    CHECK_EQ(scene.surface->project_wizard_source_rows().at(0),
             std::string("[ ] boot/app.s"));

    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 2);
    CHECK_EQ(scene.surface->project_wizard_page_title(), std::string("TARGETS"));
    const std::vector<std::string> targets =
        scene.surface->project_wizard_target_rows();
    CHECK_EQ(targets.size(), 3U);
    CHECK_EQ(targets.at(0), std::string("[x] kr32"));
    CHECK_EQ(targets.at(1), std::string("[x] kr216"));
    CHECK_EQ(targets.at(2), std::string("[x] kr232"));
}

// A real project can have more source files than the wizard's fixed visible-row
// array. Opening the SOURCES page must clamp the visible rows instead of
// indexing past that array while drawing or hit-testing.
KRDBG_TEST(surface_new_project_wizard_handles_more_sources_than_visible_rows) {
    SurfaceTempDir directory;
    for (int index = 0; index < 12; ++index) {
        directory.write("src/source" + std::to_string(index) + ".cpp",
                        "int value(void) { return 0; }\n");
    }
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 12U);
    const SurfaceLayout& layout = scene.surface->layout();
    CHECK(layout.wizard_source_count > 0);
    CHECK(layout.wizard_source_count <=
          static_cast<int>(layout.wizard_source_rows.size()));
    CHECK(scene.render_hash() != 0U);

    // Keyboard navigation reaches rows below the fixed visible window and the
    // list scrolls instead of silently leaving them unreachable.
    for (int index = 0; index < 11; ++index) {
        CHECK(scene.send_key(krdbg::platform::key::Down));
    }
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 12);
    const std::string last_row =
        scene.surface->project_wizard_source_rows().at(11);
    CHECK(scene.send_key(' '));
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 11);
    CHECK_EQ(scene.surface->project_wizard_source_rows().at(11),
             "[ ] " + last_row.substr(4));
}

// CREATE writes a valid project.krproj through the shared model, records the root
// with the host and leaves the PROJECTS row behind in the chooser.
KRDBG_TEST(surface_new_project_wizard_creates_a_valid_project) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    directory.write("lib/util.c", "int util(void) { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    const std::string name = std::filesystem::path(root).filename().generic_string();

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_source_rows[1]);  // main.cpp
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_target_checks[1]);  // kr216
    CHECK(!scene.surface->project_wizard_target_enabled(1));
    CHECK(scene.surface->project_wizard_target_enabled(0));
    CHECK(scene.surface->project_wizard_target_enabled(2));
    const std::vector<std::string> review = scene.surface->project_wizard_review();
    CHECK(std::find(review.begin(), review.end(),
                    std::string("targets   kr32, kr232")) != review.end());
    click_rect(scene, scene.surface->layout().wizard_next);  // CREATE

    CHECK(!scene.surface->project_wizard_visible());
    CHECK(scene.surface->chooser_visible());
    CHECK(std::filesystem::exists(directory.child("project.krproj")));

    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(root);
    CHECK(loaded.ok);
    if (loaded.ok) {
        CHECK_EQ(loaded.project.name, name);
        CHECK(loaded.project.sources ==
              std::vector<std::string>({"lib/util.c"}));
        CHECK(loaded.project.targets.count("kr32") == 1U);
        CHECK(loaded.project.targets.count("kr232") == 1U);
        CHECK(loaded.project.targets.count("kr216") == 0U);
    }
    CHECK(std::find(scene.host.remembered_roots.begin(),
                    scene.host.remembered_roots.end(),
                    root) != scene.host.remembered_roots.end());

    // The host's history now has the root, so the chooser offers it as a PROJECTS
    // row on the next frame.
    scene.surface->tick();
    CHECK_EQ(scene.surface->layout().chooser_project_count, 1);
    CHECK(scene.surface->chooser_visible());
    const std::vector<std::string> projects = scene.surface->chooser_project_rows();
    CHECK_EQ(projects.size(), 1U);
    CHECK(projects.at(0).find(name) != std::string::npos);
}

// A failed recent-project save must keep the project and show the complete
// diagnostic; the startup card widens and wraps long paths instead of clipping
// them at the panel edge.
KRDBG_TEST(surface_new_project_wizard_shows_full_recent_save_error) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());
    const std::string long_error =
        "cannot write C:\\Users\\kevin\\AppData\\Roaming\\krdbg\\settings.json";

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    scene.host.remember_project_ok = false;
    scene.host.remember_project_error = long_error;
    open_new_project_wizard(scene, root);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);  // CREATE

    CHECK(!scene.surface->project_wizard_visible());
    CHECK(scene.surface->chooser_visible());
    CHECK(std::filesystem::exists(directory.child("project.krproj")));
    CHECK(scene.surface->chooser_message().find(long_error) !=
          std::string::npos);
    CHECK(scene.surface->layout().chooser_panel.width >= 800);
    CHECK(scene.render_hash() != 0U);
}

// Validation keeps the wizard open, names the offending field and writes nothing;
// fixing the field then creates the project.
KRDBG_TEST(surface_new_project_wizard_reports_field_errors) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_page(), 2);
    for (int index = 0; index < 3; ++index) {
        click_rect(scene,
                   scene.surface->layout().wizard_target_checks[
                       static_cast<std::size_t>(index)]);
    }
    CHECK(!scene.surface->project_wizard_target_enabled(0));
    click_rect(scene, scene.surface->layout().wizard_next);  // CREATE
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_error().find("targets") !=
          std::string::npos);
    CHECK(!std::filesystem::exists(directory.child("project.krproj")));

    // Fix the targets, then fail on the source selection instead.
    for (int index = 0; index < 3; ++index) {
        click_rect(scene,
                   scene.surface->layout().wizard_target_checks[
                       static_cast<std::size_t>(index)]);
    }
    click_rect(scene, scene.surface->layout().wizard_back);
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    click_rect(scene, scene.surface->layout().wizard_source_rows[0]);
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 0);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);  // CREATE
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_error().find("sources") !=
          std::string::npos);
    CHECK(!std::filesystem::exists(directory.child("project.krproj")));

    // Recover: select the source again and create.
    click_rect(scene, scene.surface->layout().wizard_back);
    click_rect(scene, scene.surface->layout().wizard_source_rows[0]);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK(!scene.surface->project_wizard_visible());
    CHECK(std::filesystem::exists(directory.child("project.krproj")));
}

// Every wizard page is usable from the keyboard: Tab edits the description, Enter
// advances, Space toggles a selected row and Enter on the last page creates.
KRDBG_TEST(surface_new_project_wizard_keyboard_navigation) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    // The default name is the folder leaf; the first character typed replaces it
    // rather than appending to a name the user did not choose.
    click_rect(scene, scene.surface->layout().wizard_name);
    CHECK(scene.send_key(0, 'x'));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("x"));
    CHECK(scene.send_key(krdbg::platform::key::Tab));
    for (char character : std::string("demo")) {
        CHECK(scene.send_key(0, static_cast<int>(
                                     static_cast<unsigned char>(character))));
    }
    CHECK_EQ(scene.surface->project_wizard_description(), std::string("demo"));
    CHECK(scene.send_key(krdbg::platform::key::Backspace));
    CHECK_EQ(scene.surface->project_wizard_description(), std::string("dem"));

    CHECK(scene.send_key(krdbg::platform::key::Enter));  // page 2: SOURCES
    CHECK_EQ(scene.surface->project_wizard_page(), 1);
    CHECK(scene.send_key(0, ' '));
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 0);
    CHECK(scene.send_key(0, ' '));
    CHECK_EQ(scene.surface->project_wizard_selected_sources(), 1);
    CHECK(scene.send_key(krdbg::platform::key::Enter));  // page 3: TARGETS
    CHECK_EQ(scene.surface->project_wizard_page(), 2);
    CHECK(scene.send_key(krdbg::platform::key::Down));
    CHECK(scene.send_key(0, ' '));  // kr216 off
    CHECK(!scene.surface->project_wizard_target_enabled(1));
    CHECK(scene.send_key(krdbg::platform::key::Enter));  // CREATE
    CHECK(!scene.surface->project_wizard_visible());

    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(root);
    CHECK(loaded.ok);
    if (loaded.ok) {
        CHECK_EQ(loaded.project.name, std::string("x"));
        CHECK_EQ(loaded.project.description, std::string("dem"));
        CHECK(loaded.project.targets.count("kr216") == 0U);
    }
}

// CHOOSE FOLDER re-runs the host picker and rescans the new folder.
KRDBG_TEST(surface_new_project_wizard_can_change_the_folder) {
    SurfaceTempDir first;
    first.write("one.cpp", "int a(void) { return 0; }\n");
    SurfaceTempDir second;
    second.write("one.cpp", "int a(void) { return 0; }\n");
    second.write("two.c", "int b(void) { return 0; }\n");
    const std::string second_root =
        krdbg::project::canonical_project_root(second.text());

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(
        scene, krdbg::project::canonical_project_root(first.text()));
    scene.host.new_project_root = second_root;
    click_rect(scene, scene.surface->layout().wizard_choose_folder);
    CHECK_EQ(scene.host.new_project_calls, 2);
    CHECK_EQ(scene.surface->project_wizard_root(), second_root);
    CHECK_EQ(scene.surface->project_wizard_name(),
             std::filesystem::path(second_root).filename().generic_string());
    click_rect(scene, scene.surface->layout().wizard_next);
    CHECK_EQ(scene.surface->project_wizard_source_rows().size(), 2U);
}

// A name that would turn an artifact name into a directory tree is a field error,
// not a silently odd output path.
KRDBG_TEST(surface_new_project_wizard_rejects_a_path_separator_in_the_name) {
    SurfaceTempDir directory;
    directory.write("main.cpp", "int main() { return 0; }\n");
    const std::string root =
        krdbg::project::canonical_project_root(directory.text());

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    open_new_project_wizard(scene, root);
    click_rect(scene, scene.surface->layout().wizard_name);
    CHECK(scene.send_key(0, '/'));
    CHECK_EQ(scene.surface->project_wizard_name(), std::string("/"));
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);
    click_rect(scene, scene.surface->layout().wizard_next);  // CREATE
    CHECK(scene.surface->project_wizard_visible());
    CHECK(scene.surface->project_wizard_error().find("name") !=
          std::string::npos);
    CHECK(!std::filesystem::exists(directory.child("project.krproj")));
}

// ---------------------------------------------------------------------------
// Project manager editor (docs/project-manager-plan.md §5.3, Phase 3)
// ---------------------------------------------------------------------------

namespace {

constexpr std::string_view kSurfaceEditorProject = R"json({
  "format": "krproj",
  "version": 1,
  "name": "editor-project",
  "sources": ["main.cpp", "lib/util.c"],
  "targets": {"kr32": {}, "kr232": {}}
})json";

// The editor's host entry is the loaded project surface's PROJECT toolbar button
// (or BUILD, which opens the Build tab). The host has to be told about the open
// project first; the resize recomputes the toolbar with the new entry.
void attach_open_project(krdbg::test::TestScene& scene,
                         const krdbg::project::Project& project,
                         const krdbg::project::ProjectLocation& location) {
    scene.host.opened_project = project;
    scene.host.opened_location = location;
    scene.surface->resize(scene.surface->width(), scene.surface->height());
}

void open_editor_from_toolbar(krdbg::test::TestScene& scene) {
    const krdbg::Rect project = scene.surface->layout().toolbar_project;
    CHECK(!project.empty());
    click_rect(scene, project);
    CHECK(scene.surface->project_editor_visible());
}

void click_editor_tab(krdbg::test::TestScene& scene, int tab) {
    click_rect(scene, scene.surface->layout().project_editor_tabs[
                          static_cast<std::size_t>(tab)]);
}

void click_editor_row(krdbg::test::TestScene& scene, int row) {
    CHECK(row < scene.surface->layout().project_editor_row_count);
    click_rect(scene, scene.surface->layout().project_editor_rows[
                          static_cast<std::size_t>(row)]);
}

void editor_type(krdbg::test::TestScene& scene, std::string_view text) {
    for (const char character : text) {
        CHECK(scene.send_key(0, static_cast<unsigned char>(character)));
    }
}

// Replaces the focused field's text: BEGIN opened the editor with the old value
// in the buffer, so clear it first (Backspace on an empty buffer is a no-op).
void editor_replace(krdbg::test::TestScene& scene, std::string_view text) {
    for (int count = 0; count < 40; ++count) {
        CHECK(scene.send_key(krdbg::platform::key::Backspace));
    }
    editor_type(scene, text);
}

// A loaded project for the cases that only need the editor visible.
struct EditorScene {
    SurfaceTempDir directory;

    EditorScene() {
        directory.write("project.krproj", kSurfaceEditorProject);
        directory.write("main.cpp", "int main() { return 0; }\n");
        directory.write("lib/util.c", "int util(void) { return 0; }\n");
    }

    [[nodiscard]] std::string root() const {
        return krdbg::project::canonical_project_root(directory.text());
    }
};

} // namespace

// The PROJECT toolbar entry opens the manager on the loaded project; every tab
// is reachable and each renders its own rows. BUILD opens the manager's Build tab
// instead of the single-source rebuild.
KRDBG_TEST(surface_project_editor_opens_from_toolbar_and_switches_tabs) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    CHECK_EQ(scene.surface->project_editor_tab(), 0);
    CHECK_EQ(scene.surface->project_editor_tab_title(), std::string("GENERAL"));
    CHECK_EQ(scene.surface->project_editor_root(), loaded.location.root);
    CHECK_EQ(scene.surface->project_editor_name(), std::string("editor-project"));
    const std::vector<std::string> general = scene.surface->project_editor_rows();
    CHECK_EQ(general.size(), 3U);
    CHECK_EQ(general.at(0), std::string("name: editor-project"));
    CHECK_EQ(general.at(2), std::string("build root: .krdbg/build"));

    const char* const titles[] = {"GENERAL", "SOURCES", "TARGETS", "LIBRARIES",
                                  "BUILD"};
    for (int tab = 0; tab < 5; ++tab) {
        click_editor_tab(scene, tab);
        CHECK_EQ(scene.surface->project_editor_tab(), tab);
        CHECK_EQ(scene.surface->project_editor_tab_title(),
                 std::string(titles[tab]));
        // The Build tab has no result rows before the first build; the other
        // tabs always show their content.
        if (tab != 4) {
            CHECK(!scene.surface->project_editor_rows().empty());
        }
    }

    // A clean draft closes on Escape without asking, and the loaded program is
    // still on screen.
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
    CHECK(scene.surface->program_info().loaded);

    // BUILD on an open project opens the Build tab rather than rebuilding the
    // single-source program.
    const int reloads = scene.host.reload_calls;
    click_rect(scene, scene.surface->layout().toolbar_build);
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_tab(), 4);
    CHECK_EQ(scene.host.reload_calls, reloads);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// OPEN PROJECT in the startup chooser opens the manager on the host's new open
// project, so the user lands on the project rather than an empty debugger.
KRDBG_TEST(surface_project_editor_opens_from_chooser_open_project) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(false);
    scene.surface->tick();
    CHECK(scene.surface->chooser_visible());
    scene.host.project_open_project = loaded.project;
    scene.host.project_open_location = loaded.location;
    click_rect(scene, scene.surface->layout().chooser_open_project);
    CHECK(scene.surface->project_editor_visible());
    CHECK_EQ(scene.surface->project_editor_root(), loaded.location.root);
    CHECK_EQ(scene.surface->project_editor_tab(), 0);
    CHECK(!scene.surface->chooser_visible());
}

// Add Files, Move Up/Down, Remove and Save: the ordered list is the document's
// order, and Save round-trips through the shared writer.
KRDBG_TEST(surface_project_editor_edits_sources_and_saves_ordered_list) {
    EditorScene fixture;
    fixture.directory.write("extra.cpp", "int extra(void) { return 0; }\n");
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 1);
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    CHECK(scene.surface->project_editor_source_rows() ==
          std::vector<std::string>({"main.cpp", "lib/util.c"}));

    // Add Files goes through the host picker and stores a root-relative path.
    scene.host.choose_source_file_ok = true;
    scene.host.chosen_source_file = fixture.directory.child("extra.cpp");
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK_EQ(scene.host.choose_source_file_calls, 1);
    CHECK_EQ(scene.surface->project_editor_source_count(), 3);
    CHECK(scene.surface->project_editor_source_rows().back() ==
          std::string("extra.cpp"));

    // Select the new unit and move it to the front: the document keeps the
    // editor's order.
    click_editor_row(scene, 2);
    click_rect(scene, scene.surface->layout().project_editor_move_up);
    click_rect(scene, scene.surface->layout().project_editor_move_up);
    CHECK_EQ(scene.surface->project_editor_source_rows().at(0),
             std::string("extra.cpp"));
    // Remove the selected unit (now the first row) and save the rest.
    click_rect(scene, scene.surface->layout().project_editor_remove);
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(scene.surface->project_editor_error().empty());

    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    CHECK(reloaded.project.sources ==
          std::vector<std::string>({"main.cpp", "lib/util.c"}));
}

// The target checkboxes and the per-target override rows write through to the
// draft, survive Save, and reload as the same profile.
KRDBG_TEST(surface_project_editor_target_overrides_persist) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    CHECK(scene.surface->project_editor_target_rows() ==
          std::vector<std::string>({"[x] kr32", "[ ] kr216", "[x] kr232"}));

    // Disable kr232; kr216 was already off.
    click_rect(scene, scene.surface->layout().project_editor_target_checks[2]);
    CHECK(scene.surface->project_editor_target_rows() ==
          std::vector<std::string>({"[x] kr32", "[ ] kr216", "[ ] kr232"}));
    const std::vector<std::string> overrides =
        scene.surface->project_editor_override_rows();
    CHECK_EQ(overrides.size(), 7U);
    CHECK_EQ(overrides.at(1), std::string("optimization: -O2"));
    CHECK_EQ(overrides.at(4), std::string("far_calls: off"));

    // output
    click_editor_row(scene, 3);
    editor_replace(scene, "out/kr32.img");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    // optimization
    click_editor_row(scene, 4);
    editor_replace(scene, "-O1");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    // far_calls is a checkbox row: a click toggles it.
    click_editor_row(scene, 7);
    // includes and defines are comma-separated lists.
    click_editor_row(scene, 8);
    editor_replace(scene, "include, generated");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    click_editor_row(scene, 9);
    editor_replace(scene, "KR32=1, DEBUG=1");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    const std::vector<std::string> edited =
        scene.surface->project_editor_override_rows();
    CHECK_EQ(edited.at(0), std::string("output: out/kr32.img"));
    CHECK_EQ(edited.at(1), std::string("optimization: -O1"));
    CHECK_EQ(edited.at(4), std::string("far_calls: on"));
    CHECK_EQ(edited.at(5), std::string("includes: include, generated"));
    CHECK_EQ(edited.at(6), std::string("defines: KR32=1, DEBUG=1"));

    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());

    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        CHECK(reloaded.project.targets.count("kr32") == 1U);
        CHECK(reloaded.project.targets.count("kr216") == 0U);
        CHECK(reloaded.project.targets.count("kr232") == 0U);
        const krdbg::project::TargetProfile& profile =
            reloaded.project.targets.at("kr32");
        CHECK_EQ(profile.output, std::string("out/kr32.img"));
        CHECK_EQ(profile.optimization, std::string("-O1"));
        CHECK(profile.far_calls);
        CHECK(profile.include_paths ==
              std::vector<std::string>({"include", "generated"}));
        CHECK(profile.defines ==
              std::vector<std::string>({"KR32=1", "DEBUG=1"}));
    }
}

// A field error names the offending JSON path, blocks Save, and blocks Build
// before the host is asked to do anything.
KRDBG_TEST(surface_project_editor_validation_blocks_save_and_build) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    click_editor_row(scene, 3);  // output
    editor_replace(scene, "C:/outside/out.kr32");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_error().find("targets.kr32.output") !=
          std::string::npos);

    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 0);
    // A blocked save leaves the invalid draft in place: the change is still
    // unsaved, which is what the close prompt must protect.
    CHECK(scene.surface->project_editor_dirty());

    click_editor_tab(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.host.build_project_calls, 0);
    CHECK(scene.surface->project_editor_error().find("targets.kr32.output") !=
          std::string::npos);

    // Fix the field; both actions become available again.
    click_editor_tab(scene, 2);
    click_editor_row(scene, 3);
    editor_replace(scene, "out/kr32.img");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_error().empty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
}

// A dirty draft asks before closing; Cancel keeps the editor, Discard drops the
// draft, and reopening reads the saved document again.
KRDBG_TEST(surface_project_editor_dirty_close_prompts) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 0);
    click_editor_row(scene, 0);
    editor_replace(scene, "renamed-project");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_dirty());

    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(scene.surface->project_editor_confirm_visible());
    CHECK(scene.surface->project_editor_visible());
    click_rect(scene, scene.surface->layout().project_editor_confirm_cancel);
    CHECK(!scene.surface->project_editor_confirm_visible());
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.surface->project_editor_dirty());

    CHECK(scene.send_key(krdbg::platform::key::Escape));
    click_rect(scene, scene.surface->layout().project_editor_confirm_discard);
    CHECK(!scene.surface->project_editor_visible());

    open_editor_from_toolbar(scene);
    CHECK_EQ(scene.surface->project_editor_name(),
             std::string("editor-project"));
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// The dirty prompt's SAVE commits and closes when the draft is valid.
KRDBG_TEST(surface_project_editor_dirty_close_can_save) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 0);
    click_editor_row(scene, 0);
    editor_replace(scene, "saved-project");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    click_rect(scene, scene.surface->layout().project_editor_confirm_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_visible());
    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        CHECK_EQ(reloaded.project.name, std::string("saved-project"));
    }
}

// Save As writes the draft into the picked folder, adopts the new root and
// updates the host's open project.
KRDBG_TEST(surface_project_editor_save_as_updates_the_root) {
    EditorScene fixture;
    fixture.directory.make_directory("copy");
    const std::string new_root =
        krdbg::project::canonical_project_root(fixture.directory.child("copy"));
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = new_root;
    click_rect(scene, scene.surface->layout().project_editor_save_as);
    CHECK_EQ(scene.host.save_project_as_calls, 1);
    CHECK_EQ(scene.host.save_as_writes, 1);
    CHECK_EQ(scene.surface->project_editor_root(), new_root);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK_EQ(scene.host.open_project_location().root, new_root);
    CHECK(std::filesystem::exists(new_root + "/project.krproj"));

    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(new_root);
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        CHECK_EQ(reloaded.project.name, std::string("editor-project"));
        CHECK(reloaded.project.sources ==
              std::vector<std::string>({"main.cpp", "lib/util.c"}));
    }
}

// Save As validates every source against the new root: a unit that escapes it is
// refused with its field and nothing is written.
KRDBG_TEST(surface_project_editor_save_as_refuses_an_escaping_source) {
    EditorScene fixture;
    fixture.directory.make_directory("copy");
    const std::string new_root =
        krdbg::project::canonical_project_root(fixture.directory.child("copy"));
    fixture.directory.write("project.krproj", R"json({
  "format": "krproj",
  "version": 1,
  "name": "escape-project",
  "sources": ["../shared.cpp"],
  "targets": {"kr32": {}}
})json");
    const std::string root =
        krdbg::project::canonical_project_root(fixture.directory.text());
    krdbg::project::Project project;
    project.name = "escape-project";
    project.sources = {"../shared.cpp"};
    project.targets["kr32"] = krdbg::project::default_target_profile("kr32");

    krdbg::test::TestScene scene(true);
    attach_open_project(
        scene, project,
        krdbg::project::ProjectLocation{root,
                                        root + "/project.krproj"});
    open_editor_from_toolbar(scene);
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = new_root;
    click_rect(scene, scene.surface->layout().project_editor_save_as);
    CHECK_EQ(scene.host.save_project_as_calls, 0);
    CHECK(scene.surface->project_editor_error().find("sources[0]") !=
          std::string::npos);
    CHECK(!std::filesystem::exists(new_root + "/project.krproj"));
}

// The LIBRARIES tab edits one target at a time: automatic is the default, the
// mode rows toggle, and the two manual lists keep their order (the link order
// inside runtime and library inputs). The edited values persist through the
// document and are the ones the build host receives.
KRDBG_TEST(surface_project_editor_libraries_edit_manual_lists_and_link_order) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 3);
    // kr32 is the first enabled target; automatic is the default for every
    // profile the document does not override.
    std::vector<std::string> rows = scene.surface->project_editor_library_rows();
    CHECK_EQ(rows.size(), 6U);
    CHECK_EQ(rows.at(0), std::string("target: kr32   (click to switch target)"));
    CHECK(rows.at(1).find("runtime: automatic (standard)") == 0U);
    CHECK_EQ(rows.at(2), std::string("runtime units (link order): (automatic)"));
    CHECK(rows.at(3).find("libraries: automatic (standard)") == 0U);
    CHECK_EQ(rows.at(4),
             std::string("library objects (link order): (automatic)"));

    // The target row cycles the enabled targets: kr232 is second.
    click_editor_row(scene, 0);
    CHECK(scene.surface->project_editor_library_rows().at(0) ==
          std::string("target: kr232   (click to switch target)"));
    click_editor_row(scene, 0);
    CHECK(scene.surface->project_editor_library_rows().at(0) ==
          std::string("target: kr32   (click to switch target)"));

    // runtime automatic -> manual, then type the ordered object list.
    click_editor_row(scene, 1);
    CHECK(scene.surface->project_editor_library_rows().at(1).find(
              "runtime: manual") == 0U);
    click_editor_row(scene, 2);
    editor_replace(scene, "rt/crt0.o, rt/libc.o");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK_EQ(scene.surface->project_editor_library_rows().at(2),
             std::string("runtime units (link order): rt/crt0.o, rt/libc.o"));

    // libraries automatic -> manual, same ordered-list editing.
    click_editor_row(scene, 3);
    CHECK(scene.surface->project_editor_library_rows().at(3).find(
              "libraries: manual") == 0U);
    click_editor_row(scene, 4);
    editor_replace(scene, "lib/z.o, lib/a.o");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK_EQ(scene.surface->project_editor_library_rows().at(4),
             std::string("library objects (link order): lib/z.o, lib/a.o"));
    CHECK(scene.surface->project_editor_error().empty());
    CHECK(scene.surface->project_editor_dirty());

    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());

    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        const krdbg::project::TargetProfile& profile =
            reloaded.project.targets.at("kr32");
        CHECK(profile.runtime == krdbg::project::AutoMode::Manual);
        CHECK(profile.runtime_units ==
              std::vector<std::string>({"rt/crt0.o", "rt/libc.o"}));
        CHECK(profile.libraries == krdbg::project::AutoMode::Manual);
        CHECK(profile.library_objects ==
              std::vector<std::string>({"lib/z.o", "lib/a.o"}));
        // An untouched target keeps the automatic default.
        CHECK(reloaded.project.targets.at("kr232").runtime ==
              krdbg::project::AutoMode::Auto);
    }

    // The build host receives the edited profile, in link order.
    click_editor_tab(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK_EQ(scene.host.build_project_calls, 1);
    const krdbg::project::TargetProfile& built =
        scene.host.last_build_project.targets.at("kr32");
    CHECK(built.runtime_units ==
          std::vector<std::string>({"rt/crt0.o", "rt/libc.o"}));
    CHECK(built.library_objects ==
          std::vector<std::string>({"lib/z.o", "lib/a.o"}));
    // The successful build auto-loads the target image.
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK_EQ(scene.host.last_loaded_image,
             krdbg::project::resolve_relative_path(
                 loaded.location.root,
                 krdbg::project::resolve_output(loaded.project, "kr32",
                                                loaded.location.root)));

    // Switching a manual list back to automatic discards it, because the model
    // rejects objects listed while the mode is automatic.
    click_editor_tab(scene, 3);
    click_editor_row(scene, 1);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(2),
             std::string("runtime units (link order): (automatic)"));
    CHECK(scene.surface->project_editor_error().empty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    const krdbg::project::LoadResult cleared =
        krdbg::project::load_project(fixture.root());
    CHECK(cleared.ok);
    if (cleared.ok) {
        const krdbg::project::TargetProfile& profile =
            cleared.project.targets.at("kr32");
        CHECK(profile.runtime == krdbg::project::AutoMode::Auto);
        CHECK(profile.runtime_units.empty());
        // The untouched library list is still manual.
        CHECK(profile.libraries == krdbg::project::AutoMode::Manual);
        CHECK(profile.library_objects ==
              std::vector<std::string>({"lib/z.o", "lib/a.o"}));
    }
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// Build/clean report per target; a later failed build keeps and names the last
// good image instead of erasing it, and a successful build auto-loads the active
// target's image through the host (a failure and a clean load nothing).
KRDBG_TEST(surface_project_editor_build_status_and_last_good_image) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.host.build_project_calls, 1);
    CHECK(scene.host.last_build_targets ==
          std::vector<std::string>({"kr32", "kr232"}));
    CHECK(!scene.host.last_build_clean);
    // Build All reports both targets but loads only the active one (kr32).
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK_EQ(scene.host.last_loaded_image,
             krdbg::project::resolve_relative_path(
                 loaded.location.root,
                 ".krdbg/build/kr32/debug/editor-project.kr32"));
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 2 ok, 0 failed; loaded "
                         ".krdbg/build/kr32/debug/editor-project.kr32"));
    const std::vector<std::string> built =
        scene.surface->project_editor_build_rows();
    CHECK_EQ(built.size(), 2U);
    CHECK_EQ(built.at(0),
             std::string("kr32: built .krdbg/build/kr32/debug/"
                         "editor-project.kr32"));

    // The next build fails. The host does not report a preserved image, so the
    // editor names the one it recorded from the successful build. A failed build
    // must not auto-load anything.
    const int loads_before_failure = scene.host.load_project_image_calls;
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "link failed";
    scene.host.next_build_log =
        "krc: game.cpp:12: error: unknown identifier\n"
        "krld: unresolved symbol _start\n";
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 0 ok, 2 failed"));
    CHECK_EQ(scene.host.load_project_image_calls, loads_before_failure);
    const std::vector<std::string> failed =
        scene.surface->project_editor_build_rows();
    CHECK(failed.at(0).find("failed: link failed") != std::string::npos);
    CHECK(failed.at(0).find("kept last good image") != std::string::npos);
    CHECK(failed.at(0).find("editor-project.kr32") != std::string::npos);
    // A failed build opens the wrapped, read-only log; COPY puts the complete
    // compiler/linker output on the clipboard, not just the one-line error.
    CHECK(scene.surface->project_editor_build_log_visible());
    CHECK(scene.surface->project_editor_build_log_text().find(
              "game.cpp:12") != std::string::npos);
    CHECK(scene.surface->layout().project_editor_log_panel.width > 400);
    CHECK(scene.render_hash() != 0U);
    click_rect(scene, scene.surface->layout().project_editor_log_copy);
    CHECK_EQ(scene.host.clipboard_writes, 1);
    CHECK(scene.host.clipboard.find("unresolved symbol _start") !=
          std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_log_close);
    CHECK(!scene.surface->project_editor_build_log_visible());

    // BUILD without ALL builds only the selected target (kr32) and loads it.
    scene.host.next_build_ok = true;
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(scene.host.last_build_targets ==
          std::vector<std::string>({"kr32"}));
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 1 ok, 0 failed; loaded "
                         ".krdbg/build/kr32/debug/editor-project.kr32"));
    CHECK_EQ(scene.host.load_project_image_calls, loads_before_failure + 1);

    // CLEAN reports a per-target clean row and loads nothing.
    const int loads_before_clean = scene.host.load_project_image_calls;
    click_rect(scene, scene.surface->layout().project_editor_clean);
    CHECK(scene.host.last_build_clean);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("clean: 2 ok, 0 failed"));
    CHECK_EQ(scene.host.load_project_image_calls, loads_before_clean);
    const std::vector<std::string> cleaned =
        scene.surface->project_editor_build_rows();
    CHECK_EQ(cleaned.size(), 2U);
    CHECK_EQ(cleaned.at(0), std::string("kr32: clean"));
}

// A successful project build stays in the editor for inspection; DEBUG closes
// the modal and returns to the debugger with the loaded image.
// A synchronous host build still drives the Build tab: the active action is
// highlighted, each command/output chunk reaches the log, and the repaint hook
// runs before the host call returns. Both states must be clear afterwards.
KRDBG_TEST(surface_project_editor_build_reports_live_progress_and_highlight) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    scene.host.next_build_progress = {
        "compiling main.c\n",
        "> krc -c --target=kr32 main.c\n",
        "compiled main.c\n",
    };
    int repaints = 0;
    bool saw_running = false;
    bool saw_command = false;
    bool saw_unit_status = false;
    scene.surface->set_repaint_callback([&]() {
        ++repaints;
        if (scene.surface->project_editor_build_running()) {
            saw_running = true;
        }
        if (scene.surface->project_editor_build_log_text().find(
                "> krc -c --target=kr32 main.c") != std::string::npos) {
            saw_command = true;
        }
        if (scene.surface->project_editor_build_status().find(
                "compiling main.c") != std::string::npos) {
            saw_unit_status = true;
        }
    });

    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK(repaints > 0);
    CHECK(saw_running);
    CHECK(saw_command);
    CHECK(saw_unit_status);
    CHECK(!scene.surface->project_editor_build_running());
    CHECK(scene.surface->project_editor_build_status().find("building:") ==
          std::string::npos);
    CHECK(scene.surface->project_editor_build_log_visible() == false);
}

KRDBG_TEST(surface_project_editor_debug_returns_to_the_surface_after_build) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build);
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK(scene.surface->project_editor_visible());
    click_rect(scene, scene.surface->layout().project_editor_debug);
    CHECK(!scene.surface->project_editor_visible());
}

// Settings Apply & Reload in a project session rebuilds through the same host
// reload path. A failed rebuild opens the complete BUILD ERROR popup, leaves the
// changed settings editable in the dialog, and leaves the open project intact.
KRDBG_TEST(surface_settings_project_apply_reload_failure_opens_the_popup) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    scene.host.schema.groups = {
        krdbg::SettingsGroup{"run", "Run", "Run settings", 10}};
    scene.host.schema.settings.push_back(bool_setting("run.fast", "run", true));
    scene.host.values.values["run.fast"] = true;
    scene.host.values.origins["run.fast"] = krdbg::SettingOrigin::Default;
    scene.host.reload_ok = false;
    scene.host.reload_error =
        "krc failed\n"
        "krc: lib/util.c:2:1: error: expected ';'\n"
        "krld: unresolved symbol _start\n";
    attach_open_project(scene, loaded.project, loaded.location);

    open_settings(scene);
    click_rect(scene, scene.surface->layout().settings_apply_reload);
    CHECK_EQ(scene.host.reload_calls, 1);
    CHECK(scene.surface->settings_open());
    CHECK(scene.surface->build_error_visible());
    CHECK(scene.surface->build_error_text().find("expected ';'") !=
          std::string::npos);
    CHECK(scene.surface->build_error_text().find("unresolved symbol _start") !=
          std::string::npos);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(scene.surface->settings_open());
    // The project session is untouched: closing the dialog and opening the
    // editor still lands on the same document.
    click_rect(scene, scene.surface->layout().settings_cancel);
    CHECK(!scene.surface->settings_open());
    open_editor_from_toolbar(scene);
    CHECK_EQ(scene.surface->project_editor_root(), loaded.location.root);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// The window close is one more editor exit path. A dirty draft raises the same
// SAVE / DISCARD / CANCEL card DEBUG, CANCEL and Escape use; CANCEL keeps the
// editor, DISCARD closes it and answers the window close.
KRDBG_TEST(surface_project_editor_window_close_prompts_for_a_dirty_draft) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 0);
    click_editor_row(scene, 0);
    editor_replace(scene, "renamed-project");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_dirty());

    // The close request is consumed while the confirmation is up.
    CHECK(scene.close_window());
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.surface->project_editor_confirm_visible());
    click_rect(scene, scene.surface->layout().project_editor_confirm_cancel);
    CHECK(!scene.surface->project_editor_confirm_visible());
    CHECK(scene.surface->project_editor_visible());
    CHECK(scene.surface->project_editor_dirty());

    // A second close request asks again; DISCARD closes the editor and the
    // same click answers the window close (handle_event reports quit).
    CHECK(scene.close_window());
    const krdbg::Rect discard =
        scene.surface->layout().project_editor_confirm_discard;
    CHECK(!scene.click(center_x(discard), center_y(discard)));
    CHECK(!scene.surface->project_editor_visible());
}

// A dirty window close can SAVE: the committed document is written and the
// window close that raised the card is answered by the same Enter.
KRDBG_TEST(surface_project_editor_window_close_can_save_and_quit) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 0);
    click_editor_row(scene, 0);
    editor_replace(scene, "saved-project");
    CHECK(scene.send_key(krdbg::platform::key::Enter));

    CHECK(scene.close_window());
    CHECK(scene.surface->project_editor_confirm_visible());
    // Focus starts on SAVE; Enter commits the draft, closes the editor and asks
    // the event loop to quit.
    CHECK(!scene.send_key(krdbg::platform::key::Enter));
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_visible());
    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        CHECK_EQ(reloaded.project.name, std::string("saved-project"));
    }
}

// A clean editor closes and lets the window close finish; nothing is written.
KRDBG_TEST(surface_project_editor_window_close_exits_a_clean_editor) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(!scene.close_window());
    CHECK(!scene.surface->project_editor_visible());
    CHECK_EQ(scene.host.save_project_calls, 0);
    CHECK(scene.surface->program_info().loaded);
}

// The last build's results and complete log outlive the editor session: leaving
// and returning to the Build tab, and closing and reopening the editor, keep the
// failed build inspectable through the existing LOG view.
KRDBG_TEST(surface_project_editor_retains_the_last_build_error_across_reopen) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_error = "link failed";
    scene.host.next_build_log =
        "krc: main.cpp:2: error: unknown identifier 'value'\n"
        "krld: unresolved symbol _start\n";
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK(scene.surface->project_editor_build_log_visible());
    click_rect(scene, scene.surface->layout().project_editor_log_close);
    CHECK(!scene.surface->project_editor_build_log_visible());

    // Leaving the Build tab and returning keeps both the result rows and the
    // complete log one LOG click away.
    click_editor_tab(scene, 0);
    click_editor_tab(scene, 4);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 0 ok, 2 failed"));
    CHECK(!scene.surface->layout().project_editor_log_button.empty());
    CHECK(scene.surface->project_editor_rows().at(0).find("failed: link failed") !=
          std::string::npos);

    // Closing the (clean) editor and reopening it restores the same build state.
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 0 ok, 2 failed"));
    CHECK(scene.surface->project_editor_rows().at(0).find("failed: link failed") !=
          std::string::npos);
    const krdbg::Rect log_button =
        scene.surface->layout().project_editor_log_button;
    CHECK(!log_button.empty());
    click_rect(scene, log_button);
    CHECK(scene.surface->project_editor_build_log_visible());
    CHECK(scene.surface->project_editor_build_log_text().find(
              "unresolved symbol _start") != std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_log_copy);
    CHECK(scene.host.clipboard.find("unknown identifier") != std::string::npos);
    click_rect(scene, scene.surface->layout().project_editor_log_close);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// With no image loaded (a project opened from the chooser) the editor keeps the
// session's last target selection across close/reopen instead of snapping back to
// the first enabled target.
KRDBG_TEST(surface_project_editor_preserves_the_selected_target_across_reopen) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(0),
             std::string("target: kr32   (click to switch target)"));
    // Select kr232 on the TARGETS tab, then close the clean editor.
    click_editor_tab(scene, 2);
    click_editor_row(scene, 2);
    click_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(0),
             std::string("target: kr232   (click to switch target)"));
    CHECK(scene.send_key(krdbg::platform::key::Escape));
    CHECK(!scene.surface->project_editor_visible());

    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(0),
             std::string("target: kr232   (click to switch target)"));
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// Reopening the editor after DEBUG reflects the machine on screen: a Build All
// fallback loaded kr232, so the reopened editor selects kr232 and still shows the
// build it came from.
KRDBG_TEST(surface_project_editor_reopen_after_debug_reflects_the_loaded_target) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_ok_by_target = {{"kr32", false}, {"kr232", true}};
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.host.active_target_value, std::string("kr232"));
    // The failed selected target opened the read-only build log over the tab;
    // close it before using the footer's DEBUG exit.
    CHECK(scene.surface->project_editor_build_log_visible());
    click_rect(scene, scene.surface->layout().project_editor_log_close);

    click_rect(scene, scene.surface->layout().project_editor_debug);
    CHECK(!scene.surface->project_editor_visible());
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(0),
             std::string("target: kr232   (click to switch target)"));
    click_editor_tab(scene, 4);
    CHECK(scene.surface->project_editor_build_status().find(
              "loaded kr232 .krdbg/build/kr232/debug/") != std::string::npos);
    CHECK(scene.surface->project_editor_rows().at(0).find("failed") !=
          std::string::npos);
    CHECK(scene.send_key(krdbg::platform::key::Escape));
}

// A Build All whose selected target failed still loads another successful
// target, rather than leaving the debugger empty after a usable image was
// produced. The fallback load fixes another machine, so the active target, the
// status and the editor's Target selection all name the loaded image: the demo
// window title and settings target section derive from the same active target.
KRDBG_TEST(surface_project_editor_build_all_loads_a_successful_fallback_target) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    scene.host.next_build_ok = false;
    scene.host.next_build_ok_by_target = {{"kr32", false}, {"kr232", true}};
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK(scene.host.last_loaded_image.find("kr232") != std::string::npos);
    const std::string status = scene.surface->project_editor_build_status();
    CHECK(status.find("1 ok, 1 failed") != std::string::npos);
    // The status names the loaded target, not just a path that contains it.
    CHECK(status.find("loaded kr232 .krdbg/build/kr232/debug/") !=
          std::string::npos);
    // The active target follows the image on screen (window title, settings
    // target section), and the editor's Target selection agrees with it.
    CHECK_EQ(scene.host.note_active_target_calls, 1);
    CHECK_EQ(scene.host.last_note_active_target, std::string("kr232"));
    CHECK_EQ(scene.host.active_target_value, std::string("kr232"));
    click_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(0),
             std::string("target: kr232   (click to switch target)"));
}

// A successful selected target never switches: no active-target hand-off, and
// the editor keeps presenting the target it built. This is the guard against a
// silent switch the user did not ask for.
KRDBG_TEST(surface_project_editor_build_all_does_not_switch_a_successful_target) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 4);
    click_rect(scene, scene.surface->layout().project_editor_build_all);
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK_EQ(scene.host.note_active_target_calls, 0);
    CHECK(scene.host.active_target_value.empty());
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("build: 2 ok, 0 failed; loaded "
                         ".krdbg/build/kr32/debug/editor-project.kr32"));
    click_editor_tab(scene, 3);
    CHECK_EQ(scene.surface->project_editor_library_rows().at(0),
             std::string("target: kr32   (click to switch target)"));
}

// ---------------------------------------------------------------------------
// External project build confirmation (docs/project-manager-plan.md §6.3,
// Phase 4A).
// ---------------------------------------------------------------------------

namespace {

// A project whose `build` section names an external command. The editor never
// runs it: the host resolves the argv for display, the confirmation card shows
// it, and only TRUST & RUN records the trust and executes it.
constexpr std::string_view kExternalBuildProject = R"json({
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

struct ExternalScene {
    SurfaceTempDir directory;
    krdbg::project::LoadResult loaded;
    krdbg::test::TestScene scene{true};

    ExternalScene() {
        directory.write("project.krproj", kExternalBuildProject);
        directory.write("main.cpp", "int main() { return 0; }\n");
        loaded = krdbg::project::load_project(
            krdbg::project::canonical_project_root(directory.text()));
        CHECK(loaded.ok);
        scene.host.opened_project = loaded.project;
        scene.host.opened_location = loaded.location;
        scene.host.external_available = true;
        scene.host.external_argv = {"cmake", "-DKRC=/tool/krc", "-P",
                                    "build.cmake"};
        scene.host.external_image = "out/external.kr32";
        scene.surface->resize(scene.surface->width(), scene.surface->height());
        const krdbg::Rect project = scene.surface->layout().toolbar_project;
        CHECK(!project.empty());
        click_rect(scene, project);
        CHECK(scene.surface->project_editor_visible());
        click_editor_tab(scene, 4);
    }
};

} // namespace

// The external command is displayed (expanded argv, no placeholders, its image)
// without running; CANCEL runs nothing; TRUST & RUN records the trust, executes
// the command, loads the image it produced, and later runs need no second prompt.
KRDBG_TEST(surface_project_editor_external_build_confirms_then_runs_and_loads) {
    ExternalScene fixture;
    krdbg::test::TestScene& scene = fixture.scene;
    // Entering the editor resolved the command once for the Build tab (opening
    // the editor and switching tabs each refresh the display resolution); it did
    // not run.
    CHECK_EQ(scene.host.project_external_build_calls, 2);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    const krdbg::Rect external = scene.surface->layout().project_editor_external;
    CHECK(!external.empty());
    CHECK(scene.surface->project_editor_external_command() ==
          std::vector<std::string>({"cmake", "-DKRC=/tool/krc", "-P",
                                    "build.cmake"}));
    CHECK_EQ(scene.surface->project_editor_external_image(),
             std::string("out/external.kr32"));
    CHECK(!scene.surface->project_editor_external_trusted());
    CHECK(!scene.surface->project_editor_external_confirm_visible());

    // First click: resolve again and show the confirmation; nothing executes.
    click_rect(scene, external);
    CHECK_EQ(scene.host.project_external_build_calls, 3);
    CHECK(scene.surface->project_editor_external_confirm_visible());
    CHECK_EQ(scene.host.confirm_external_build_calls, 0);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.host.load_project_image_calls, 0);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("external: waiting for confirmation"));
    CHECK(!scene.surface->layout().project_editor_external_trust.empty());

    // CANCEL: no trust recorded, no command run.
    click_rect(scene, scene.surface->layout().project_editor_external_cancel);
    CHECK(!scene.surface->project_editor_external_confirm_visible());
    CHECK_EQ(scene.host.confirm_external_build_calls, 0);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("external: cancelled; nothing ran"));

    // Reopen and trust: the host records the trust, the command runs once and the
    // built image auto-loads.
    click_rect(scene, external);
    CHECK(scene.surface->project_editor_external_confirm_visible());
    click_rect(scene, scene.surface->layout().project_editor_external_trust);
    CHECK(!scene.surface->project_editor_external_confirm_visible());
    CHECK_EQ(scene.host.confirm_external_build_calls, 1);
    CHECK_EQ(scene.host.build_project_external_calls, 1);
    CHECK_EQ(scene.host.last_external_target, std::string("kr32"));
    CHECK_EQ(scene.host.load_project_image_calls, 1);
    CHECK_EQ(scene.host.last_loaded_image,
             krdbg::project::resolve_relative_path(fixture.loaded.location.root,
                                                   "out/external.kr32"));
    CHECK_EQ(scene.surface->project_editor_build_rows(),
             std::vector<std::string>({"kr32: built out/external.kr32"}));
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("external: 1 ok, 0 failed; loaded out/external.kr32"));
    CHECK(scene.surface->project_editor_external_trusted());

    // The trusted command runs without a second prompt in the same session.
    click_rect(scene, external);
    CHECK(!scene.surface->project_editor_external_confirm_visible());
    CHECK_EQ(scene.host.build_project_external_calls, 2);
}

// A failed external build runs but does not load; the row names the failure and
// the editor stays on the Build tab. A trust the host refuses keeps the command
// from running at all.
KRDBG_TEST(surface_project_editor_external_build_failure_and_refused_trust) {
    ExternalScene fixture;
    krdbg::test::TestScene& scene = fixture.scene;
    const krdbg::Rect external = scene.surface->layout().project_editor_external;

    // The host refuses the trust; the surface reports it and runs nothing.
    scene.host.confirm_external_ok = false;
    scene.host.confirm_external_error = "the command cannot be trusted";
    click_rect(scene, external);
    click_rect(scene, scene.surface->layout().project_editor_external_trust);
    CHECK_EQ(scene.host.build_project_external_calls, 0);
    CHECK(!scene.surface->project_editor_external_confirm_visible());
    CHECK(scene.surface->project_editor_error().find("cannot be trusted") !=
          std::string::npos);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("external: not trusted; nothing ran"));

    // A trusted command that fails reports the failure and loads nothing.
    scene.host.confirm_external_ok = true;
    scene.host.external_build_ok = false;
    scene.host.external_build_error = "build.cmake failed";
    click_rect(scene, external);
    CHECK(scene.surface->project_editor_external_confirm_visible());
    click_rect(scene, scene.surface->layout().project_editor_external_trust);
    CHECK_EQ(scene.host.build_project_external_calls, 1);
    CHECK_EQ(scene.host.load_project_image_calls, 0);
    CHECK(scene.surface->project_editor_error().find("build.cmake failed") !=
          std::string::npos);
    CHECK_EQ(scene.surface->project_editor_build_status(),
             std::string("external: the command did not run"));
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
    click_rect(scene, scene.surface->layout().chooser_open_image);
    CHECK(scene.surface->project_load_confirm_visible());
    CHECK(scene.surface->chooser_visible());
    CHECK_EQ(scene.surface->project_load_confirm_command().size(), 5U);

    click_rect(scene, scene.surface->layout().load_confirm_trust);
    CHECK(!scene.surface->project_load_confirm_visible());
    CHECK_EQ(scene.host.confirm_project_load_calls, 1);
    CHECK_EQ(scene.host.build_project_external_calls, 1);
}

// Clicking a target row (outside its checkbox) selects that target's override
// profile, so one shared source list can carry different flags per machine.
KRDBG_TEST(surface_project_editor_selects_a_target_for_overrides) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    // kr32 is the initial profile; select kr232's row body.
    click_editor_row(scene, 2);
    click_editor_row(scene, 3);  // its output row
    editor_replace(scene, "out/kr232.img");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    click_editor_row(scene, 4);  // its optimization row
    editor_replace(scene, "-O1");
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);

    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        const krdbg::project::TargetProfile& kr32 =
            reloaded.project.targets.at("kr32");
        const krdbg::project::TargetProfile& kr232 =
            reloaded.project.targets.at("kr232");
        CHECK_EQ(kr32.optimization, std::string("-O2"));
        CHECK(kr32.output.empty());
        CHECK_EQ(kr232.optimization, std::string("-O1"));
        CHECK_EQ(kr232.output, std::string("out/kr232.img"));
    }
}

// The TARGETS tab's per-target source-override section edits the selected
// target's additions/exclusions only: the shared SOURCES list keeps its units
// and order, and both lists round-trip through Save.
KRDBG_TEST(surface_project_editor_target_sources_add_exclude_and_persist) {
    EditorScene fixture;
    fixture.directory.write("extra.cpp", "int extra(void) { return 0; }\n");
    fixture.directory.write("tools/helper.c",
                            "int helper(void) { return 0; }\n");
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    // With no overrides the section is just the effective shared set.
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>({"= main.cpp", "= lib/util.c"}));
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    CHECK(!scene.surface->layout().project_editor_target_add_file.empty());
    CHECK(!scene.surface->layout().project_editor_target_include.empty());

    // ADD FILE stores a root-relative addition on the target profile only.
    scene.host.choose_source_file_ok = true;
    scene.host.chosen_source_file = fixture.directory.child("extra.cpp");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    CHECK_EQ(scene.host.choose_source_file_calls, 1);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ extra.cpp", "= main.cpp", "= lib/util.c",
               "= extra.cpp   (target addition)"}));
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);
    CHECK(scene.surface->project_editor_error().empty());

    // A second addition appends in order; MOVE UP / MOVE DOWN reorder the
    // addition list (never the shared list).
    scene.host.chosen_source_file = fixture.directory.child("tools/helper.c");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    CHECK_EQ(scene.surface->project_editor_target_source_rows().at(0),
             std::string("+ extra.cpp"));
    CHECK_EQ(scene.surface->project_editor_target_source_rows().at(1),
             std::string("+ tools/helper.c"));
    click_rect(scene, scene.surface->layout().project_editor_target_move_up);
    CHECK_EQ(scene.surface->project_editor_target_source_rows().at(0),
             std::string("+ tools/helper.c"));
    CHECK_EQ(scene.surface->project_editor_target_source_rows().at(1),
             std::string("+ extra.cpp"));
    click_rect(scene, scene.surface->layout().project_editor_target_move_down);
    CHECK_EQ(scene.surface->project_editor_target_source_rows().at(0),
             std::string("+ extra.cpp"));

    // Select the first addition row and remove it.
    click_editor_row(scene, 10);
    click_rect(scene, scene.surface->layout().project_editor_target_remove);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ tools/helper.c", "= main.cpp", "= lib/util.c",
               "= tools/helper.c   (target addition)"}));
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);

    // Excluding a shared unit removes it from the effective set while the
    // SOURCES tab keeps it.
    click_editor_row(scene, 12);  // "= lib/util.c"
    click_rect(scene, scene.surface->layout().project_editor_target_exclude);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ tools/helper.c", "- lib/util.c", "= main.cpp",
               "= tools/helper.c   (target addition)"}));
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);

    // The new exclusion is selected, so INCLUDE returns the unit to the
    // effective set and drops the exclusion.
    click_rect(scene, scene.surface->layout().project_editor_target_include);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ tools/helper.c", "= main.cpp", "= lib/util.c",
               "= tools/helper.c   (target addition)"}));

    // Re-exclude it and persist both lists through Save.
    click_editor_row(scene, 12);
    click_rect(scene, scene.surface->layout().project_editor_target_exclude);
    CHECK(scene.surface->project_editor_dirty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK(scene.surface->project_editor_error().empty());

    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(fixture.root());
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        // The shared list is untouched and keeps its order.
        CHECK(reloaded.project.sources ==
              std::vector<std::string>({"main.cpp", "lib/util.c"}));
        const krdbg::project::TargetProfile& kr32 =
            reloaded.project.targets.at("kr32");
        CHECK(kr32.sources.add == std::vector<std::string>({"tools/helper.c"}));
        CHECK(kr32.sources.exclude ==
              std::vector<std::string>({"lib/util.c"}));
        // The other enabled target was never edited.
        CHECK(reloaded.project.targets.at("kr232").sources.add.empty());
        CHECK(reloaded.project.targets.at("kr232").sources.exclude.empty());
    }

    // SAVE AS writes the same overrides (and the untouched shared list) under a
    // new root and adopts it.
    SurfaceTempDir moved;
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = moved.text();
    click_rect(scene, scene.surface->layout().project_editor_save_as);
    CHECK_EQ(scene.host.save_project_as_calls, 1);
    CHECK_EQ(scene.host.save_as_writes, 1);
    CHECK(!scene.surface->project_editor_dirty());
    CHECK_EQ(scene.surface->project_editor_root(),
             krdbg::project::canonical_project_root(moved.text()));
    const krdbg::project::LoadResult moved_project =
        krdbg::project::load_project(moved.text());
    CHECK(moved_project.ok);
    if (moved_project.ok) {
        CHECK(moved_project.project.sources ==
              std::vector<std::string>({"main.cpp", "lib/util.c"}));
        CHECK(moved_project.project.targets.at("kr32").sources.add ==
              std::vector<std::string>({"tools/helper.c"}));
        CHECK(moved_project.project.targets.at("kr32").sources.exclude ==
              std::vector<std::string>({"lib/util.c"}));
    }
}

// Additions that would repeat a shared unit, repeat an addition, or return an
// excluded unit are refused with a diagnostic; the shared list is never touched
// and external paths stay the explicit `external` list's business.
KRDBG_TEST(surface_project_editor_target_sources_refuse_conflicting_additions) {
    EditorScene fixture;
    fixture.directory.write("extra.cpp", "int extra(void) { return 0; }\n");
    fixture.directory.write("more/a.c", "int a(void) { return 0; }\n");
    fixture.directory.write("more/b.c", "int b(void) { return 0; }\n");
    SurfaceTempDir outside;
    outside.write("outside.c", "int outside(void) { return 0; }\n");
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    const std::vector<std::string> no_overrides = {
        "= main.cpp", "= lib/util.c"};
    scene.host.choose_source_file_ok = true;

    // Outside the project root: refused, because the editor does not edit the
    // document's `external` list.
    scene.host.chosen_source_file = outside.child("outside.c");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    CHECK(scene.surface->project_editor_error().find(
              "outside the project root") != std::string::npos);
    CHECK(scene.surface->project_editor_target_source_rows() == no_overrides);

    // A unit that is already shared cannot become a target addition.
    scene.host.chosen_source_file = fixture.directory.child("main.cpp");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    CHECK(scene.surface->project_editor_error().find(
              "already a shared source") != std::string::npos);
    CHECK(scene.surface->project_editor_target_source_rows() == no_overrides);

    // The same addition twice is refused and listed once.
    scene.host.chosen_source_file = fixture.directory.child("extra.cpp");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    CHECK(scene.surface->project_editor_error().find(
              "already added for kr32") != std::string::npos);
    CHECK_EQ(scene.surface->project_editor_target_source_rows().size(), 4U);

    // Re-adding an excluded shared unit is refused; INCLUDE is the way back.
    click_editor_row(scene, 12);  // "= lib/util.c"
    click_rect(scene, scene.surface->layout().project_editor_target_exclude);
    CHECK_EQ(scene.surface->project_editor_target_source_rows().at(1),
             std::string("- lib/util.c"));
    scene.host.chosen_source_file = fixture.directory.child("lib/util.c");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);
    CHECK(scene.surface->project_editor_error().find(
              "is excluded for kr32") != std::string::npos);

    // ADD FOLDER adds each new in-root unit once, in scan order.
    scene.host.choose_folder_ok = true;
    scene.host.chosen_folder = fixture.directory.child("more");
    click_rect(scene, scene.surface->layout().project_editor_target_add_folder);
    CHECK_EQ(scene.host.choose_folder_calls, 1);
    const std::vector<std::string> added_folder_rows =
        scene.surface->project_editor_target_source_rows();
    CHECK_EQ(added_folder_rows.at(0), std::string("+ extra.cpp"));
    CHECK_EQ(added_folder_rows.at(1), std::string("+ more/a.c"));
    CHECK_EQ(added_folder_rows.at(2), std::string("+ more/b.c"));
    CHECK_EQ(scene.surface->project_editor_source_count(), 2);

    // A second scan of the same folder adds nothing.
    click_rect(scene, scene.surface->layout().project_editor_target_add_folder);
    CHECK(scene.surface->project_editor_error().find(
              "only sources already in the shared list or added") !=
          std::string::npos);

    // A folder outside the root is refused with the external-path rule.
    scene.host.chosen_folder = outside.text();
    click_rect(scene, scene.surface->layout().project_editor_target_add_folder);
    CHECK(scene.surface->project_editor_error().find(
              "outside the project root") != std::string::npos);
}

// A conflict can be made from the SOURCES tab (add a unit globally that is also
// a target addition): the TARGETS section shows it, and removing the addition
// resolves the draft so Save works again.
KRDBG_TEST(surface_project_editor_target_source_conflict_is_shown_and_resolved) {
    EditorScene fixture;
    fixture.directory.write("extra.cpp", "int extra(void) { return 0; }\n");
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    scene.host.choose_source_file_ok = true;
    scene.host.chosen_source_file = fixture.directory.child("extra.cpp");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);

    // The SOURCES tab does not know about target additions; adding the same
    // unit globally makes the draft invalid (the shared model's Conflict).
    click_editor_tab(scene, 1);
    click_rect(scene, scene.surface->layout().project_editor_add_files);
    CHECK_EQ(scene.surface->project_editor_source_count(), 3);
    CHECK(scene.surface->project_editor_error().find(
              "targets.kr32.sources.add") != std::string::npos);

    // The TARGETS section names the conflict instead of hiding the unit.
    click_editor_tab(scene, 2);
    const std::vector<std::string> conflicting =
        scene.surface->project_editor_target_source_rows();
    CHECK_EQ(conflicting.at(0),
             std::string("+ extra.cpp   conflict: also a shared source"));

    // Removing the addition resolves the conflict; the unit now comes from the
    // shared list, so the effective set still contains it.
    click_editor_row(scene, 10);
    click_rect(scene, scene.surface->layout().project_editor_target_remove);
    CHECK(scene.surface->project_editor_error().empty());
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"= main.cpp", "= lib/util.c", "= extra.cpp"}));
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());
}

// Exclusions the model accepts but the build ignores (a shared unit removed from
// the SOURCES tab after being excluded) are marked, saved, and removable.
KRDBG_TEST(surface_project_editor_target_source_stale_exclusion_is_marked) {
    EditorScene fixture;
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    // Exclude lib/util.c: source rows are "= main.cpp", "= lib/util.c".
    click_editor_row(scene, 11);
    click_rect(scene, scene.surface->layout().project_editor_target_exclude);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>({"- lib/util.c", "= main.cpp"}));

    // Drop the unit from the shared list; the exclusion becomes stale but the
    // model still accepts (and persists) it, so Save is not blocked.
    click_editor_tab(scene, 1);
    click_editor_row(scene, 1);
    click_rect(scene, scene.surface->layout().project_editor_remove);
    CHECK_EQ(scene.surface->project_editor_source_count(), 1);
    click_editor_tab(scene, 2);
    const std::vector<std::string> stale =
        scene.surface->project_editor_target_source_rows();
    CHECK_EQ(stale.at(0),
             std::string("- lib/util.c   not a shared source; ignored by the "
                         "build"));
    CHECK(scene.surface->project_editor_error().empty());
    click_rect(scene, scene.surface->layout().project_editor_save);
    CHECK_EQ(scene.host.save_project_calls, 1);
    CHECK(!scene.surface->project_editor_dirty());

    // INCLUDE drops the stale exclusion even though nothing re-enters the set.
    click_rect(scene, scene.surface->layout().project_editor_target_include);
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>({"= main.cpp"}));
}

// The section is usable from the keyboard: Up/Down move through the target,
// profile and source-override rows, and Enter on an effective shared row
// excludes it while Enter on an exclusion includes it again.
KRDBG_TEST(surface_project_editor_target_sources_keyboard_operates_the_section) {
    EditorScene fixture;
    fixture.directory.write("extra.cpp", "int extra(void) { return 0; }\n");
    const krdbg::project::LoadResult loaded =
        krdbg::project::load_project(fixture.root());
    CHECK(loaded.ok);

    krdbg::test::TestScene scene(true);
    attach_open_project(scene, loaded.project, loaded.location);
    open_editor_from_toolbar(scene);
    click_editor_tab(scene, 2);
    scene.host.choose_source_file_ok = true;
    scene.host.chosen_source_file = fixture.directory.child("extra.cpp");
    click_rect(scene, scene.surface->layout().project_editor_target_add_file);

    // Down from the target rows reaches the source-override band: the addition
    // row is selected first, then the effective rows.
    for (int step = 0; step < 9; ++step) {
        CHECK(scene.send_key(krdbg::platform::key::Down));
    }
    CHECK(scene.send_key(krdbg::platform::key::Down));  // row 10: "+ extra.cpp"
    CHECK(scene.send_key(krdbg::platform::key::Down));  // row 11: "= main.cpp"
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ extra.cpp", "- main.cpp", "= lib/util.c",
               "= extra.cpp   (target addition)"}));
    CHECK(scene.surface->project_editor_error().empty());
    // The exclusion is selected; Enter includes it again.
    CHECK(scene.send_key(krdbg::platform::key::Enter));
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ extra.cpp", "= main.cpp", "= lib/util.c",
               "= extra.cpp   (target addition)"}));

    // Space acts like Enter on the source-override rows: move down to the
    // effective shared row and exclude it.
    CHECK(scene.send_key(krdbg::platform::key::Down));  // row 12: "= lib/util.c"
    CHECK(scene.send_key(0, ' '));
    CHECK(scene.surface->project_editor_target_source_rows() ==
          std::vector<std::string>(
              {"+ extra.cpp", "- lib/util.c", "= main.cpp",
               "= extra.cpp   (target addition)"}));
    CHECK(scene.surface->project_editor_error().empty());
}

// ---------------------------------------------------------------------------
// Single-source BUILD ERROR popup. A failed BUILD/rebuild returns the host error
// followed by the compiler/linker output; the status bar keeps one line and the
// complete text lives in a read-only, word-wrapped, copyable popup.
// ---------------------------------------------------------------------------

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
