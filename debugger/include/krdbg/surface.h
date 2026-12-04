#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/canvas.h"
#include "krdbg/session.h"
#include "krdbg/settings.h"
#include "krdbg/window.h"

namespace krdbg {

// What the surface shows about the loaded program. The host reports it after a
// load or reload; an empty ProgramInfo is the empty state.
struct ProgramInfo {
    std::string path;   // source or image path, empty when nothing is loaded
    std::string name;   // display name, usually the file name
    std::uint64_t entry = 0;
    bool loaded = false;
};

// A focusable pane. `None` means no panel has focus.
enum class SurfacePanel {
    None,
    Source,
    Disassembly,
    State,
    Memory,
    Variables,
    Breakpoints,
    CallStack,
    Com,
};

// Filled by DebuggerSurface::layout(); interaction tests hit-test against these
// rectangles instead of copying layout constants. The toolbar rectangles are
// empty when the action is hidden (KERNEL on a host without an embedded pair).
struct SurfaceLayout {
    Rect toolbar;
    Rect status;
    Rect source;
    Rect disassembly;
    Rect state;
    Rect memory;
    Rect variables;
    Rect breakpoints;
    Rect call_stack;
    Rect com;

    Rect toolbar_run;
    Rect toolbar_reset;
    Rect toolbar_load;
    Rect toolbar_build;
    Rect toolbar_kernel;
    Rect toolbar_clr;
    Rect toolbar_video;
    Rect toolbar_gear;
    // Instruction step controls; empty when the toolbar is too narrow for them.
    Rect toolbar_over;
    Rect toolbar_in;
    Rect toolbar_out;
    Rect toolbar_breakpoint;
    bool step_visible = false;
    bool kernel_visible = false;

    // Panel controls and gutters used by the interaction tests.
    Rect source_dropdown;
    Rect source_pin;
    Rect source_over;
    Rect source_in;
    Rect source_out;
    Rect source_gutter;
    Rect disassembly_over;
    Rect disassembly_in;
    Rect disassembly_out;
    Rect disassembly_gutter;
    Rect memory_address;  // the editable hex start address
    // The MAP/HEX switch in the Memory panel header. It is always present, so a
    // scene test can click it; the label names the view it switches to.
    Rect memory_map_toggle;

    Rect video_tab_com;
    Rect video_tab_video;
    // The DISPLAY tab of the same bottom-right device panel. The COM and VIDEO
    // tab rectangles keep their historical field names; DISPLAY is first in the
    // strip when the target exposes ITextDisplay.
    Rect video_tab_display;
    Rect video_pop_out;
    Rect video_fit;
    Rect video_preview;
    // The same content rectangle as video_preview, named for the display source.
    Rect display_preview;

    // Settings dialog controls (valid while the dialog is open).
    Rect settings_dialog;
    Rect settings_apply;
    Rect settings_apply_reload;
    Rect settings_cancel;
    Rect settings_layer;
    Rect settings_advanced;

    // Startup chooser controls, drawn while ProgramInfo.loaded is false and the
    // host is running the interactive frame loop. Hit-tested by the interaction
    // tests instead of copying layout constants.
    Rect chooser_panel;
    Rect chooser_open_project;
    Rect chooser_new_project;
    Rect chooser_open_image;
    Rect chooser_open_source;
    Rect chooser_quit;
    // The PROJECTS rows (recent project roots) and the RECENT FILES rows. Their
    // counts are how many are actually drawn: the card hides rows that do not fit
    // its height, and the hit tests use the same counts.
    std::array<Rect, 5> chooser_projects{};
    int chooser_project_count = 0;
    std::array<Rect, 5> chooser_recent{};
    int chooser_recent_count = 0;
    // The RECENT FILES heading. The project rows are fixed under their own
    // heading; this section follows however many project rows are drawn, so a
    // short PROJECTS list does not leave a hole in the card.
    Rect chooser_recent_heading;

    // New Project wizard controls (valid while project_wizard_visible()).
    Rect wizard_panel;
    Rect wizard_choose_folder;
    Rect wizard_name;
    Rect wizard_description;
    Rect wizard_back;
    Rect wizard_next;  // NEXT on the first two pages, CREATE on the last.
    Rect wizard_cancel;
    std::array<Rect, 10> wizard_source_rows{};
    int wizard_source_count = 0;
    std::array<Rect, 3> wizard_target_checks{};
};

// The host owns everything VM- or platform-specific. krdbg calls only this
// interface for LOAD/KERNEL, errors, the clipboard and settings.
class IHostServices {
public:
    virtual ~IHostServices() = default;

    // LOAD: open the platform picker, build source if needed, load the image.
    virtual bool choose_and_load(std::string& error) = 0;
    // Drag/drop or a command-line path: same build-then-load rule.
    virtual bool load_path(const std::string& path, std::string& error) = 0;
    // KERNEL: load the host's embedded kernel/BIOS pair. Hosts without one
    // hide the KERNEL button.
    virtual bool supports_kernel_load() const { return false; }
    virtual bool load_kernel(std::string&) { return false; }
    // RESET and Settings-Apply: reload the current program; rebuild it if it came
    // from source. last_load_was_source() lets the surface decide whether
    // address breakpoints survive.
    virtual bool last_load_was_source() const { return false; }
    virtual bool reload(std::string& error) = 0;
    virtual std::string clipboard_text() = 0;
    virtual void show_error(std::string_view message) = 0;

    // Settings (PLAN.md SS4.10). The host merges the VM, compiler, linker,
    // assembler and host providers into one schema.
    virtual SettingsSchema settings_schema() const = 0;
    virtual SettingsSnapshot settings_values() const = 0;
    virtual SettingsApplyResult apply_settings(const SettingsSnapshot& values,
                                               SettingsLayer layer) = 0;

    // --- Project workflow (docs/project-manager-plan.md §5.1, Phase 2B) ------
    //
    // The startup chooser routes OPEN PROJECT, every PROJECTS row and the New
    // Project wizard's folder step through these. The host owns the folder
    // pickers, project discovery/validation, the recent-root history and its
    // persistence; the surface draws the chooser and the wizard, and writes the
    // project document through the shared project model. A false return with an
    // empty `error` is a cancelled picker, not a failure: the chooser stays as it
    // was. The demo host's Phase 2A methods have exactly these signatures, so
    // they override these defaults (the base declarations are what makes the
    // route virtual); a host without project actions gets the defaults, which
    // report that the action is unavailable.
    virtual bool open_project_dialog(std::string& error) {
        error = "project folders are not available in this host";
        return false;
    }
    // Opens one known root: a PROJECTS row.
    virtual bool open_project(const std::string& root, std::string& error) {
        (void)root;
        error = "project folders are not available in this host";
        return false;
    }
    virtual bool choose_new_project_folder(std::string& root,
                                           std::string& error) {
        (void)root;
        error = "project folders are not available in this host";
        return false;
    }
    // After the wizard has written `<root>/project.krproj`: record the root in
    // the user's recent-project history and persist it.
    virtual bool remember_project_root(const std::string& root,
                                       std::string& error) {
        (void)root;
        error = "project folders are not available in this host";
        return false;
    }
    // The PROJECTS rows, most recent first: canonical project roots from the
    // user's history. The surface describes each root (name, enabled targets,
    // available) from the shared project model, so the host only owns the history
    // itself. The default has no history; the demo host's Phase 2A accessor has
    // this exact signature and overrides it.
    virtual const std::vector<std::string>& recent_project_roots() const {
        static const std::vector<std::string> kNoRoots;
        return kNoRoots;
    }
};

// Owns layout, panel state, hit-testing and painting. It is usable headlessly:
// render() draws into any Canvas and creates no OS resources. The implementation
// is hidden so M2 can add panel state without changing the integration contract.
class DebuggerSurface {
public:
    DebuggerSurface(DebugSession& session, IHostServices& host);
    ~DebuggerSurface();
    DebuggerSurface(const DebuggerSurface&) = delete;
    DebuggerSurface& operator=(const DebuggerSurface&) = delete;

    void resize(int width, int height);
    [[nodiscard]] int width() const;
    [[nodiscard]] int height() const;
    [[nodiscard]] const SurfaceLayout& layout() const;

    void set_program_info(ProgramInfo program);
    [[nodiscard]] const ProgramInfo& program_info() const;

    // True when the startup chooser is on screen: no program is loaded, no error
    // is set, and the host has called tick(). Headless renders never call tick(),
    // so the committed empty-state golden keeps the plain "no program loaded"
    // layout while the windowed application starts on the chooser.
    [[nodiscard]] bool chooser_visible() const;

    // The chooser's inline message under the action buttons: the last project
    // action's failure, or the notice left after a successful creation. Empty
    // when there is nothing to say. Kept in the chooser (never the status bar) so
    // a failed OPEN PROJECT leaves the user where they were.
    [[nodiscard]] std::string chooser_message() const;

    // The PROJECTS rows exactly as drawn: "<name>  <targets>" for a loadable
    // project and "<name>  unavailable" for a root whose folder no longer holds
    // one. In host order (most recent first). Empty when there are no projects.
    [[nodiscard]] std::vector<std::string> chooser_project_rows() const;

    // --- New Project wizard (Phase 2B) ---------------------------------------
    // The wizard is a modal page over the startup chooser. Its state is
    // observable so interaction tests can follow navigation without pixels; the
    // draw path is the only other consumer, so the two cannot drift.
    [[nodiscard]] bool project_wizard_visible() const;
    // 0 = PROJECT, 1 = SOURCES, 2 = TARGETS.
    [[nodiscard]] int project_wizard_page() const;
    [[nodiscard]] std::string project_wizard_page_title() const;
    [[nodiscard]] std::string project_wizard_root() const;
    [[nodiscard]] std::string project_wizard_name() const;
    [[nodiscard]] std::string project_wizard_description() const;
    // The current field/banner error: "field: message" when the failure belongs
    // to a field, the message alone otherwise. Empty while the wizard is valid.
    [[nodiscard]] std::string project_wizard_error() const;
    // The SOURCES page rows exactly as drawn ("[x] path"), in scan order.
    [[nodiscard]] std::vector<std::string> project_wizard_source_rows() const;
    [[nodiscard]] int project_wizard_selected_sources() const;
    // The TARGETS page rows exactly as drawn ("[x] kr32"), in canonical order.
    [[nodiscard]] std::vector<std::string> project_wizard_target_rows() const;
    [[nodiscard]] bool project_wizard_target_enabled(int index) const;
    // The review block on the TARGETS page, one line per fact, ending with the
    // artifact the enabled targets would write.
    [[nodiscard]] std::vector<std::string> project_wizard_review() const;

    // The status bar's left-hand text: the stop reason when one is known, the PC
    // while paused, or the error. Read-only; hosts and headless scenario tests
    // assert on it without reading pixels.
    [[nodiscard]] std::string status_text() const;

    // The State panel's MEMORY summary as plain text, one row per line and the
    // "MEMORY" heading first. It is the exact text the panel draws, so a test or
    // a headless `--dump memory` run can assert the numbers without a screenshot.
    // Unknown measurements are printed as "?"; the peak marker keeps its own "?"
    // when the machine tracks no high-water mark.
    [[nodiscard]] std::string memory_summary_text() const;

    // The Memory pane's MAP view: true while the pane body shows the memory map
    // instead of the hexadecimal dump. The view is per surface and starts off.
    [[nodiscard]] bool memory_map_visible() const;

    // The MAP view's rows as plain text, one row per line and no heading. It is
    // the exact text the pane draws while the view is active, so a test asserts
    // the spans and their addresses without reading pixels. An address range is
    // "<base>-<end>" in hexadecimal; an unmeasured used count or peak is "?".
    [[nodiscard]] std::string memory_map_text() const;

    // Shows a host error in the status bar until the next successful action.
    void set_error(std::string message);

    // Paints the complete surface. Does not create a window or a timer.
    void render(Canvas& canvas);

    // Advances a running VM by one bounded slice. The host calls this once per
    // frame; headless renders and goldens do not.
    void tick();

    // Dispatches one platform event. Returns false when the application should
    // quit. The surface owns panel focus, popups and scrolling; execution
    // actions call the session.
    bool handle_event(const platform::Event& event);

    // Read-only observability for interaction and golden tests (PLAN.md §6.1).
    [[nodiscard]] SurfacePanel focused_panel() const;
    [[nodiscard]] bool running() const;
    [[nodiscard]] bool popup_open() const;
    // The open context menu rectangle; empty when no menu is open.
    [[nodiscard]] Rect context_menu_rect() const;
    [[nodiscard]] bool editing() const;
    [[nodiscard]] bool inspector_open() const;
    [[nodiscard]] bool tooltip_visible() const;
    [[nodiscard]] int selected_frame() const;
    [[nodiscard]] bool settings_open() const;
    [[nodiscard]] bool video_popped() const;
    // Text display state (PLAN.md §4.11): DISPLAY is the default device tab when
    // the target exposes ITextDisplay, and clicking its content grants the guest
    // keyboard focus without consuming debugger function keys.
    [[nodiscard]] bool display_tab_active() const;
    [[nodiscard]] bool display_guest_focus() const;
    [[nodiscard]] bool display_popped() const;
    [[nodiscard]] std::uint64_t memory_base() const;
    [[nodiscard]] std::string com_text() const;
    [[nodiscard]] int com_queued() const;
    [[nodiscard]] bool com_overrun() const;
    [[nodiscard]] int scroll_offset(SurfacePanel panel) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace krdbg
