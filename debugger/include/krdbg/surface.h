#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/canvas.h"
#include "krdbg/project.h"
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

// One target's row in the project manager's Build tab
// (docs/project-manager-plan.md §5.3, Phase 3). The host runs the project
// builder (or cleaner) for the requested targets and reports each one. Paths are
// project-relative, exactly as the document writes them. A failed build must not
// erase another target's last good image; `preserved_image` names an image the
// failure left in place, so the editor can show that the old artifact still
// loads even though the new build failed.
struct ProjectBuildStatus {
    std::string target;
    bool ok = false;
    bool clean = false;
    std::string image;
    std::string preserved_image;
    std::string error;
    // Complete compiler/linker/external output for this target. The Build tab
    // shows the one-line status; the read-only log view shows this text.
    std::string log;

    bool operator==(const ProjectBuildStatus&) const = default;
};

// The Build tab's external build command as the host resolves it without
// running anything (docs/project-manager-plan.md §3/§6.3, Phase 4A). `available`
// is false for a project that declares no `build` command; `argv` is the
// expanded argv array (never a shell string, no `<krc>`/`<krld>`/`<sysroot>`
// placeholder left in it) and `image` is the project-relative artifact the
// command writes. `confirmed` is true once this session has trusted the command;
// the surface shows the confirmation card while it is false.
struct ProjectExternalBuild {
    bool available = false;
    bool confirmed = false;
    std::vector<std::string> argv;
    std::string image;

    bool operator==(const ProjectExternalBuild&) const = default;
};

// A LOAD/OPEN the host stopped before running because the project document's
// external `build` command has not been trusted in this session
// (docs/project-manager-plan.md Phase 4A). The host resolves the project and the
// expanded argv without executing anything and reports the waiting load here; the
// surface draws the same TRUST & RUN / CANCEL card the project editor's Build tab
// uses, and only confirm_project_load() runs the build and load. A cancelled or
// refused request runs nothing and leaves the current session as it was.
struct ProjectLoadConfirmation {
    bool pending = false;
    // The project's display name, as the document or its root folder names it.
    std::string name;
    // The enabled target the waiting load would build.
    std::string target;
    // The resolved external command: expanded argv, project-relative image, and
    // `confirmed = false` until this session trusts it.
    ProjectExternalBuild command;

    bool operator==(const ProjectLoadConfirmation&) const = default;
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
    // ERROR reopens the retained single-source BUILD ERROR popup. Empty until a
    // failed build leaves text to show.
    Rect toolbar_error;
    Rect toolbar_project;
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

    // Project manager editor controls (valid while project_editor_visible()).
    // The tabs are General/Sources/Targets/Libraries/Build; the content rows are
    // the active tab's clickable rows and their count is what the draw path and
    // the hit tests both use, like the wizard's row counts.
    Rect project_editor_panel;
    std::array<Rect, 5> project_editor_tabs{};
    Rect project_editor_content;
    std::array<Rect, 24> project_editor_rows{};
    int project_editor_row_count = 0;
    Rect project_editor_add_files;
    Rect project_editor_add_folder;
    Rect project_editor_remove;
    Rect project_editor_move_up;
    Rect project_editor_move_down;
    std::array<Rect, 3> project_editor_target_checks{};
    // TARGETS tab, per-target source overrides: edit the selected target's
    // additions and exclusions without touching the shared source list. The
    // whole strip is empty while the tab has no enabled target to edit.
    Rect project_editor_target_add_file;
    Rect project_editor_target_add_folder;
    Rect project_editor_target_remove;
    Rect project_editor_target_move_up;
    Rect project_editor_target_move_down;
    Rect project_editor_target_exclude;
    Rect project_editor_target_include;
    Rect project_editor_build;
    Rect project_editor_build_all;
    Rect project_editor_clean;
    // EXTERNAL BUILD on the Build tab; empty when the draft declares no external
    // command (Phase 4A).
    Rect project_editor_external;
    Rect project_editor_save;
    Rect project_editor_save_as;
    Rect project_editor_cancel;
    // Present after a successful build has loaded an image: close the editor
    // and return to the debugger surface.
    Rect project_editor_debug;
    // Dirty-close confirmation: SAVE / DISCARD / CANCEL over the editor.
    Rect project_editor_confirm_panel;
    Rect project_editor_confirm_save;
    Rect project_editor_confirm_discard;
    Rect project_editor_confirm_cancel;
    // External-build confirmation: the argv card and its TRUST & RUN / CANCEL
    // actions (Phase 4A).
    Rect project_editor_external_panel;
    Rect project_editor_external_trust;
    Rect project_editor_external_cancel;
    // LOAD/OPEN external-project confirmation: the same argv card and TRUST & RUN
    // / CANCEL actions, drawn over the startup chooser or the debugger because a
    // project LOAD needs no open editor.
    Rect load_confirm_panel;
    Rect load_confirm_trust;
    Rect load_confirm_cancel;
    // Read-only build-log overlay: the complete diagnostics text, its COPY and
    // CLOSE actions, and the scrollable text area.
    Rect project_editor_log_panel;
    Rect project_editor_log_copy;
    Rect project_editor_log_close;
    Rect project_editor_log_content;
    Rect project_editor_log_button;

    // Read-only BUILD/SETTINGS ERROR popup for a failed single-source build or
    // rebuild, a failed Settings Apply & Reload rebuild, or a rejected settings
    // apply: the complete host error plus tool output, its COPY and CLOSE
    // actions, and the scrollable text area. Empty while the popup is closed.
    Rect build_error_panel;
    Rect build_error_content;
    Rect build_error_copy;
    Rect build_error_close;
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
    // KERNEL: load the host's kernel/BIOS pair. Hosts without one
    // hide the KERNEL button.
    virtual bool supports_kernel_load() const { return false; }
    virtual bool load_kernel(std::string&) { return false; }
    // RESET and Settings-Apply: reload the current program; rebuild it if it came
    // from source. last_load_was_source() lets the surface decide whether
    // address breakpoints survive.
    virtual bool last_load_was_source() const { return false; }
    virtual bool reload(std::string& error) = 0;
    virtual std::string clipboard_text() = 0;
    // Replaces the host clipboard; false when the platform has no clipboard.
    virtual bool set_clipboard_text(std::string_view /*text*/) { return false; }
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

    // --- Project manager editor (docs/project-manager-plan.md §5.3, Phase 3) --
    //
    // The surface owns the editor's draft model, its tabs, Save/Save As
    // validation and dirty state; the host owns the actions that need a display
    // or the build engine. The loaded project (`--project`, OPEN PROJECT, a
    // PROJECTS row) is exposed here so the toolbar's PROJECT/BUILD entry can copy
    // it into a draft. The surface never re-parses the document.
    virtual const project::Project* open_project() const { return nullptr; }
    virtual project::ProjectLocation open_project_location() const { return {}; }

    // Save writes the draft at its current root/file. Save As writes it into the
    // user-picked new root and reports the resulting location; every path is
    // validated against that root by the shared writer, so a source that would
    // escape the new root blocks the write. A false return leaves the document on
    // disk untouched and fills `error` (or `diagnostics` for a field failure).
    virtual bool save_project(const project::Project& /*project*/,
                              const project::ProjectLocation& /*location*/,
                              project::Diagnostics& /*diagnostics*/,
                              std::string& error) {
        error = "saving projects is not available in this host";
        return false;
    }
    virtual bool save_project_as(const project::Project& /*project*/,
                                 const std::string& /*root*/,
                                 project::ProjectLocation& /*location*/,
                                 project::Diagnostics& /*diagnostics*/,
                                 std::string& error) {
        error = "saving projects is not available in this host";
        return false;
    }

    // The editor's pickers. A cancelled picker returns false with an empty
    // `error`, exactly like the startup chooser's pickers; the draft is untouched.
    // Add Files selects one source per invocation; Add Folder selects a folder
    // whose supported units are added. Both leave path conversion/validation to
    // the surface.
    virtual bool choose_folder_dialog(std::string& /*folder*/,
                                      std::string& error) {
        error = "project folders are not available in this host";
        return false;
    }
    virtual bool choose_source_file_dialog(std::string& /*file*/,
                                           std::string& error) {
        error = "project sources are not available in this host";
        return false;
    }

    // Optional live sink for a native project build. The host calls it with the
    // exact compiler/linker command before it runs and with the captured output
    // after it finishes. The surface installs one for the duration of a build
    // so the BUILD tab can show progress and repaint.
    virtual void set_project_build_progress(
        std::function<void(std::string_view)> /*progress*/) {}

    // Builds (or cleans) the named enabled targets and reports one row apiece.
    // `error` is a document-wide failure beside the rows, such as a missing
    // toolchain. A clean removes only the target's build directory; a failed
    // build reports `preserved_image` when the previous image is still there.
    virtual bool build_project(const project::Project& /*project*/,
                               const project::ProjectLocation& /*location*/,
                               const std::vector<std::string>& /*targets*/,
                               bool /*clean*/,
                               std::vector<ProjectBuildStatus>& results,
                               std::string& error) {
        results.clear();
        error = "the project build is not available in this host";
        return false;
    }

    // --- Advanced project build (docs/project-manager-plan.md §6.3, Phase 4A) -
    //
    // The project's external `build` command is arbitrary code from a document,
    // so the host resolves its argv without running it and the surface shows the
    // expanded command in a confirmation card. Only the explicit TRUST action
    // calls confirm_project_external_build(); build_project_external() refuses a
    // command this host has not confirmed. `target` names the enabled target the
    // row is reported under; the external command itself is project-wide.
    virtual bool project_external_build(
        const project::Project& /*project*/,
        const project::ProjectLocation& /*location*/,
        ProjectExternalBuild& command, std::string& error) {
        command = ProjectExternalBuild{};
        error = "external project builds are not available in this host";
        return false;
    }
    virtual bool confirm_project_external_build(
        const project::Project& /*project*/,
        const project::ProjectLocation& /*location*/, std::string& error) {
        error = "external project builds are not available in this host";
        return false;
    }
    virtual bool build_project_external(
        const project::Project& /*project*/,
        const project::ProjectLocation& /*location*/,
        const std::string& /*target*/,
        std::vector<ProjectBuildStatus>& results, std::string& error) {
        results.clear();
        error = "external project builds are not available in this host";
        return false;
    }

    // --- Project LOAD trust and target coherence -----------------------------
    //
    // A LOAD/OPEN of a `.krproj` whose project declares an external build
    // command is not a plain load: the command is arbitrary code from a document,
    // so the host stops at the same trust boundary the project editor uses. It
    // resolves the project and the expanded argv without running anything and
    // reports the waiting request through pending_project_load(); the surface
    // shows the TRUST & RUN / CANCEL card. confirm_project_load() records the
    // trust and completes the build/load; cancel_project_load() drops the request
    // and runs nothing. The host still refuses to execute an unconfirmed command
    // if a caller invokes load_path() directly.
    virtual ProjectLoadConfirmation pending_project_load() const { return {}; }
    virtual bool confirm_project_load(std::string& error) {
        error = "project loads are not available in this host";
        return false;
    }
    virtual void cancel_project_load() {}

    // The VM target of the program on screen: empty when nothing has fixed a
    // machine or the host keeps no target selection. The surface reads it to
    // select the loaded target in the project editor; the demo host derives the
    // window title and the settings target section from the same value.
    virtual std::string active_target() const { return {}; }
    // A successful build loaded another target's image (the selected target
    // failed and another requested target succeeded) or the load switched
    // machine. The host makes `target` the active target so the window title and
    // the settings target section name the image on screen. Empty never
    // switches, and a successful selected target does not call this.
    virtual void note_active_target(const std::string& /*target*/) {}

    // Load the image a successful project build reported (auto-load after a
    // build). A host without a load path reports the failure; the build result
    // itself is kept either way. The default forwards to load_path().
    virtual bool load_project_image(const std::string& image, std::string& error) {
        return load_path(image, error);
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

    // --- Project manager editor (Phase 3) ------------------------------------
    //
    // The editor's state is observable so interaction tests drive it through the
    // same click/key paths the window uses, and the draw path is the only other
    // consumer. Everything is read-only.
    [[nodiscard]] bool project_editor_visible() const;
    // 0 = General, 1 = Sources, 2 = Targets, 3 = Libraries, 4 = Build.
    [[nodiscard]] int project_editor_tab() const;
    [[nodiscard]] std::string project_editor_tab_title() const;
    [[nodiscard]] std::string project_editor_root() const;
    [[nodiscard]] std::string project_editor_name() const;
    // The draft's current failure as "field: message" (or the message alone);
    // empty while the draft validates and no action failed.
    [[nodiscard]] std::string project_editor_error() const;
    [[nodiscard]] bool project_editor_dirty() const;
    // True while the dirty-close SAVE / DISCARD / CANCEL confirmation is up.
    [[nodiscard]] bool project_editor_confirm_visible() const;
    // The active tab's rows exactly as drawn.
    [[nodiscard]] std::vector<std::string> project_editor_rows() const;
    // The SOURCES tab's ordered source rows, exactly as drawn.
    [[nodiscard]] std::vector<std::string> project_editor_source_rows() const;
    [[nodiscard]] int project_editor_source_count() const;
    // The TARGETS tab: the enable rows ("[x] kr32") and the selected target's
    // override rows ("output  ..."). Both are exactly as drawn.
    [[nodiscard]] std::vector<std::string> project_editor_target_rows() const;
    [[nodiscard]] std::vector<std::string> project_editor_override_rows() const;
    // The TARGETS tab's per-target source overrides, exactly as drawn: the
    // selected target's additions ("+ path"), exclusions ("- path") and the
    // effective source set the build would use ("= path"). Empty when no target
    // is enabled. The shared SOURCES tab list is never modified by this section.
    [[nodiscard]] std::vector<std::string>
    project_editor_target_source_rows() const;
    // The LIBRARIES tab: the selected target's automatic or manual runtime and
    // library selection, and the manual object lists in link order (Phase 4A).
    [[nodiscard]] std::vector<std::string> project_editor_library_rows() const;
    // The BUILD tab: per target build/clean result and the last-good image.
    [[nodiscard]] std::vector<std::string> project_editor_build_rows() const;
    // The read-only build-log view: whether it is up and its complete text.
    [[nodiscard]] bool project_editor_build_log_visible() const;
    [[nodiscard]] std::string project_editor_build_log_text() const;
    // The BUILD tab's one-line status (empty before any build).
    [[nodiscard]] std::string project_editor_build_status() const;
    // True only for the synchronous host build call that is currently running;
    // the matching BUILD/BUILD ALL/CLEAN button is drawn highlighted.
    [[nodiscard]] bool project_editor_build_running() const;
    // The windowed host installs this so project-build progress can repaint
    // immediately; a headless surface leaves it empty.
    void set_repaint_callback(std::function<void()> callback);
    // The project's external build command as resolved for display, without
    // running it: the expanded argv, its project-relative image, and whether this
    // session already trusts it. Empty argv when the project declares no command.
    [[nodiscard]] std::vector<std::string> project_editor_external_command() const;
    [[nodiscard]] std::string project_editor_external_image() const;
    [[nodiscard]] bool project_editor_external_trusted() const;
    // True while the external command's TRUST & RUN / CANCEL card is up.
    [[nodiscard]] bool project_editor_external_confirm_visible() const;

    // --- LOAD/OPEN external-project confirmation -----------------------------
    // True while a LOAD/OPEN of a `.krproj` waits on the TRUST & RUN / CANCEL
    // card for its external build command. The card shows the project name, the
    // enabled target and the expanded argv exactly as the host resolved them,
    // without running anything; the image is the project-relative artifact the
    // command writes.
    [[nodiscard]] bool project_load_confirm_visible() const;
    [[nodiscard]] std::string project_load_confirm_project() const;
    [[nodiscard]] std::string project_load_confirm_target() const;
    [[nodiscard]] std::vector<std::string> project_load_confirm_command() const;
    [[nodiscard]] std::string project_load_confirm_image() const;

    // The BUILD/SETTINGS ERROR popup: whether it is open, the complete failed
    // build text it retains (the host error followed by the compiler and linker
    // output), the notice left by the last COPY attempt, and the index of the
    // first wrapped line it draws. The same read-only card serves a failed
    // single-source BUILD/LOAD/RESET, a failed Settings Apply & Reload rebuild,
    // and a rejected settings validation. The text survives CLOSE so the
    // toolbar's ERROR button can reopen it; a successful action clears it.
    [[nodiscard]] bool build_error_visible() const;
    [[nodiscard]] std::string build_error_text() const;
    // The card heading: "BUILD ERROR" for a build/reload failure and
    // "SETTINGS ERROR" when the settings dialog's apply validation failed.
    [[nodiscard]] std::string build_error_heading() const;
    [[nodiscard]] std::string build_error_notice() const;
    [[nodiscard]] int build_error_scroll() const;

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
    // The DISPLAY grid's cell size in pixels at the current
    // `ui.display_font_scale`, and the client size the next pop-out opens at
    // (the whole grid at those cell metrics; 640x480 before the first rendered
    // frame). Both are read-only observability for the scale's tests: they are
    // independent of `ui.font_scale`.
    [[nodiscard]] Point display_cell_size() const;
    [[nodiscard]] Point display_popout_size() const;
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
