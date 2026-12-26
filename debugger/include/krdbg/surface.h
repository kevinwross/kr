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
#include "recent.h"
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
    // Absolute portable paths of the artifacts a successful native build wrote
    // (docs/project-workflow-implementation.md §9): the user image's linker map,
    // and, for a kr232 kernel+user pair, the kernel image and its map. Empty when
    // the build did not produce them. The surface reads and parses the map files
    // once per successful build for the Build card's MEMORY MAP panel.
    std::string map;
    std::string kernel;
    std::string kernel_map;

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

    // --- Recents-first Home (docs/project-workflow-implementation.md §3.1) --
    // Drawn while ProgramInfo.loaded is false and the host is running the
    // interactive frame loop. The whole screen is the Home surface; the left
    // column lists present recents then missing recents, the right column holds
    // the start actions, examples and target context.
    Rect home_panel;
    Rect home_open_file;     // unified Open File (source / image / project doc)
    Rect home_open_project;
    Rect home_new_project;
    Rect home_quit;
    // Every drawn recents row, in draw order: present rows in host order first,
    // then missing rows. `home_row_count` is how many are drawn/hit-tested.
    // Primary: BUILD & DEBUG / OPEN / LOCATE. Secondary: EDIT PROJECT for a
    // present project row. Remove: REMOVE for a missing row. A rectangle is
    // empty when the row does not offer that action (or the row is disabled for
    // another model's target).
    std::array<Rect, 10> home_rows{};
    std::array<Rect, 10> home_row_primary{};
    std::array<Rect, 10> home_row_secondary{};
    std::array<Rect, 10> home_row_remove{};
    int home_row_count = 0;
    // Example rows (first three, or every catalog example when expanded), the
    // All examples link, and the target-selector chips of krdbg_demo. Chips are
    // empty in a target-locked host, which draws its fixed model badge instead.
    std::array<Rect, 8> home_examples{};
    int home_example_count = 0;
    Rect home_examples_all;
    std::array<Rect, 3> home_target_choices{};
    int home_target_count = 0;

    // New Project wizard controls (valid while project_wizard_visible()).
    // Two pages: 0 PROJECT (folder/name/description and a compact single-select
    // target selector), 1 SOURCES + REVIEW (starts empty; only ADD FILES adds
    // multi-selected sources inside the root, CREATE here). Every
    // position/height/pitch is derived from the Canvas scaled text metrics and
    // the wrapped explanatory text, so the card reflows at 100% and 120% font
    // scale and at the minimum window.
    Rect wizard_panel;
    Rect wizard_choose_folder;
    Rect wizard_name;
    Rect wizard_description;
    Rect wizard_back;
    Rect wizard_next;  // NEXT on PROJECT, CREATE on SOURCES.
    Rect wizard_cancel;
    Rect wizard_add_files;
    std::array<Rect, 16> wizard_source_rows{};
    int wizard_source_count = 0;
    std::array<Rect, 4> wizard_target_rows{};
    int wizard_target_count = 0;
    // The review block's box on the SOURCES page (heading plus wrapped lines);
    // empty on the PROJECT page. Tests assert the source rows end above it.
    Rect wizard_review_area;

    // Project workflow editor (docs/project-workflow-implementation.md §7,
    // task-220). ONE scrolling modal of cards (Project, Sources, Runtime &
    // Libraries, Boot, Build); the section chips are in-page jump anchors, not
    // mode tabs. Every rectangle below is recomputed in layout() from the same
    // scroll offset and catalog the draw path uses, so interaction tests hit the
    // pixels the user sees. Empty rectangles are controls that are not drawn
    // (e.g. the Build card is below the viewport, or a target catalog has no
    // boot groups).
    Rect project_editor_panel;
    // Pinned top-right, above the scrolling cards: RETURN TO DEBUGGER when a
    // program is loaded, BACK TO HOME otherwise. Never scrolls away.
    Rect project_editor_return;
    std::array<Rect, 5> project_editor_anchors{};
    // Direct Memory Map jump chip in the anchor row, present only while the Build
    // card has a map to show (empty otherwise). Its label is "MEMORY MAP" when it
    // fits the inner width, otherwise the compact "MAP" fallback.
    Rect project_editor_map_anchor;
    std::string project_editor_map_anchor_label;
    Rect project_editor_content;
    // Visible editor scrollbar on the right margin of the scrolling content; the
    // track/thumb are empty while the content fits the viewport.
    Rect project_editor_scrollbar;
    Rect project_editor_scrollbar_thumb;
    int project_editor_scroll = 0;
    int project_editor_content_height = 0;
    // Card 1, PROJECT: editable fields.
    Rect project_editor_name;
    Rect project_editor_description;
    Rect project_editor_build_root;
    Rect project_editor_output;
    // Card 2, SOURCES: multi-select rows and their action strip.
    Rect project_editor_add_files;
    Rect project_editor_add_folder;
    Rect project_editor_remove;
    Rect project_editor_move_up;
    Rect project_editor_move_down;
    std::array<Rect, 64> project_editor_source_rows{};
    int project_editor_source_row_count = 0;
    int project_editor_source_first = 0;
    // EXTERNAL SOURCES block in the SOURCES card: one row per draft.external
    // entry, the selected row's edit/remove actions, and the prompt overlay
    // (required reason while adding, or editing one entry's path/reason).
    std::array<Rect, 16> project_editor_external_rows{};
    int project_editor_external_row_count = 0;
    int project_editor_external_row_first = 0;
    Rect project_editor_edit_external_path;
    Rect project_editor_edit_external_reason;
    Rect project_editor_remove_external;
    Rect project_editor_external_prompt_panel;
    Rect project_editor_external_prompt_field;
    Rect project_editor_external_prompt_confirm;
    Rect project_editor_external_prompt_cancel;
    // Card 3, RUNTIME & LIBRARIES: one rect per drawn catalog item (radio rows
    // for one-of groups, checkbox rows for many groups, in catalog order),
    // followed by the custom-object rows and their action strip.
    std::vector<Rect> project_editor_library_items;
    std::array<Rect, 32> project_editor_object_rows{};
    int project_editor_object_row_count = 0;
    int project_editor_object_first = 0;
    Rect project_editor_add_object;
    Rect project_editor_move_object_up;
    Rect project_editor_move_object_down;
    Rect project_editor_remove_object;
    // Card 4, BOOT: one rect per drawn boot group item, including the "None"
    // row of an allow_none one-of group. Empty when the catalog has no boot
    // groups (kr32 and kr216).
    std::vector<Rect> project_editor_boot_items;
    // Card 5, BUILD: fields, toggles and actions.
    Rect project_editor_optimization;
    Rect project_editor_listings;
    Rect project_editor_far_calls;
    // The advanced output field drawn on the Build card as well as the Project
    // card's OUTPUT summary; both edit project.output.
    Rect project_editor_build_output;
    Rect project_editor_entry;
    Rect project_editor_base;
    Rect project_editor_includes;
    Rect project_editor_defines;
    Rect project_editor_build_debug;
    Rect project_editor_build;
    // BUILD ALL (multi-target v3 only): builds every profiled target; empty for
    // a v2 project.
    Rect project_editor_build_all;
    Rect project_editor_clean;
    // EXTERNAL BUILD; empty when the draft declares no external command.
    Rect project_editor_external;
    Rect project_editor_save;
    Rect project_editor_save_as;
    Rect project_editor_cancel;
    // SAVE AS… target selector: one row per installed catalog target, then
    // CHOOSE FOLDER & SAVE / CANCEL. Switching target retargets the draft
    // (retarget_project) and the written extension follows the target.
    Rect project_editor_save_as_panel;
    std::array<Rect, 4> project_editor_save_as_targets{};
    // SAVE AS multi-target (.krproj) for a v2 draft: one profile per installed
    // target; hidden for a v3 document (its rows are already profiles).
    Rect project_editor_save_as_multi;
    Rect project_editor_save_as_confirm;
    Rect project_editor_save_as_cancel;
    // MEMORY MAP panel (Build card, shown after a successful build).
    Rect project_editor_map_panel;
    Rect project_editor_map_program_tab;
    Rect project_editor_map_kernel_tab;
    Rect project_editor_open_map;
    Rect project_editor_copy_map;
    // OPEN FULL MAP modal: raw map text + COPY MAP / CLOSE.
    Rect project_editor_full_map_panel;
    Rect project_editor_full_map_content;
    Rect project_editor_full_map_copy;
    Rect project_editor_full_map_close;
    // Dirty-close confirmation: SAVE / DISCARD / CANCEL over the editor.
    Rect project_editor_confirm_panel;
    Rect project_editor_confirm_save;
    Rect project_editor_confirm_discard;
    Rect project_editor_confirm_cancel;
    // Multi-target (v3) profile chips on the Project card, one per profiled
    // target ("(o) kr232" / "( ) kr32"); empty for a v2 project.
    std::array<Rect, 4> project_editor_profile_rows{};
    int project_editor_profile_count = 0;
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

    // PROJECT toolbar picker (shown when no project is open): Open Project /
    // New Project / CANCEL, over the debugger.
    Rect project_picker_panel;
    Rect project_picker_open;
    Rect project_picker_new;
    Rect project_picker_cancel;
    // Legacy v1 migration prompt: choose one target, then convert + Save As the
    // new single-target document (the old file is renamed to .bak).
    Rect legacy_prompt_panel;
    std::array<Rect, 3> legacy_prompt_targets{};
    Rect legacy_prompt_confirm;
    Rect legacy_prompt_cancel;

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
    // Opens one explicit target profile of a multi-target project (a recents
    // row carries path + target). The default forwards to the two-argument open.
    virtual bool open_project(const std::string& root,
                              const std::string& /*target*/,
                              std::string& error) {
        return open_project(root, error);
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
    // The whole version-3 document when the open project is multi-target; null
    // for a v2 project. The surface resolves the active profile with
    // resolve_target_project and writes edits back with target_profile_from_project.
    virtual const project::MultiTargetProject* open_multi_project() const {
        return nullptr;
    }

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
    // Version-3 multi-target saves: the whole document is written as `.krproj`.
    // `target` is the active profile (the returned single-target view). A
    // successful save makes the document the open project.
    virtual bool save_multi_project(const project::MultiTargetProject& /*project*/,
                                    const std::string& /*target*/,
                                    const project::ProjectLocation& /*location*/,
                                    project::Diagnostics& /*diagnostics*/,
                                    std::string& error) {
        error = "saving multi-target projects is not available in this host";
        return false;
    }
    virtual bool save_multi_project_as(
        const project::MultiTargetProject& /*project*/,
        const std::string& /*target*/, const std::string& /*root*/,
        project::ProjectLocation& /*location*/,
        project::Diagnostics& /*diagnostics*/, std::string& error) {
        error = "saving multi-target projects is not available in this host";
        return false;
    }

    // The editor's pickers. A cancelled picker returns false with an empty
    // `error`, exactly like the startup chooser's pickers; the draft is untouched.
    // Add Folder selects a folder whose supported units are added. Path
    // conversion/validation stays in the surface.
    virtual bool choose_folder_dialog(std::string& /*folder*/,
                                      std::string& error,
                                      std::string_view /*initial_directory*/ = {}) {
        error = "project folders are not available in this host";
        return false;
    }
    // Legacy single-file source picker (kept for compatibility; the editor's
    // ADD FILES uses choose_source_files_dialog below).
    virtual bool choose_source_file_dialog(
        std::string& /*file*/, std::string& error,
        std::string_view /*initial_directory*/ = {}) {
        error = "project sources are not available in this host";
        return false;
    }
    // Multi-select ADD FILES / wizard ADD FILES (docs/project-workflow-
    // implementation.md §7): the host opens the platform picker for the active
    // target's source extensions (platform::open_files_dialog) and returns the
    // chosen absolute paths in picker order. A cancelled picker returns false
    // with an empty `error`; a failure leaves `files` untouched and fills it.
    virtual bool choose_source_files_dialog(
        std::vector<std::string>& /*files*/, std::string& error,
        std::string_view /*initial_directory*/ = {}) {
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
    // This is BUILD (compile/link only): it must not load, reset or replace the
    // current debugger program. Build & Debug calls load_project_build() after a
    // successful build.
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
    // Build & Debug: loads the image (or kernel+user pair) of the just-built
    // result row to main, respecting the stop-at-main setting. The host keeps the
    // full build result it cached for `status` (so the kernel image/map and the
    // map files are known without re-parsing the row). A successful load leaves
    // the editor open; the surface switches the return label to RETURN TO
    // DEBUGGER and the memory map to live spans. A failed load leaves the
    // previous program loaded. The default forwards to load_path(status.image).
    virtual bool load_project_build(const ProjectBuildStatus& status,
                                    std::string& error) {
        if (!status.image.empty()) {
            return load_path(status.image, error);
        }
        error = "loading a project build is not available in this host";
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
    // True when the executable is a model-specific VM host (`<vm> dbg`): the
    // target is fixed and other models' targets/projects are refused. False for
    // krdbg_demo, whose target selector may open all models. The editor's Save
    // As target selector and the New Project PROJECT-page target selector show
    // only the locked target, as a fixed/read-only choice.
    virtual bool target_locked() const { return false; }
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

    // --- Project workflow redesign (docs/project-workflow-implementation.md) --
    //
    // The merged catalog for `target`, resolved and validated by the host
    // (installed/source catalog plus the optional user/project overlays, cached
    // per target with content-aware invalidation). The surface reads it for the
    // editor's runtime/library/boot
    // groups, optimization choices, memory regions, Save As target availability
    // and the New Project target selector. `error` names the catalog path and
    // diagnosis when it is missing or invalid; a target with no usable catalog
    // cannot be the target of a new or retargeted project.
    virtual bool target_catalog(const std::string& /*target*/,
                                TargetCatalog& /*catalog*/,
                                std::string& error) const {
        error = "target catalogs are not available in this host";
        return false;
    }
    // Monotonic host generation for catalog inputs: bumped when the toolchain,
    // settings location, project root or an overlay/base catalog document
    // changes (including a content edit detected by the host's cache). The
    // surface clears its per-target catalog cache and re-reads every target
    // when this value differs from the generation of its cached catalogs.
    virtual std::uint64_t catalog_generation() const { return 0; }

    // Legacy v1 migration (§5.2). The host stops an OPEN/LOAD of a `.krproj`
    // and records the pending legacy file; the surface shows the target prompt
    // and calls migrate_legacy_project() with one of the choices. On success the
    // host has converted and saved `<name>.<target>.proj`, renamed the old file
    // to its `.bak` sibling, moved the recents entry and exposed the new project
    // through open_project()/open_project_location(). A failure leaves the legacy
    // file and recents unchanged. cancel_legacy_migration() drops the pending
    // request; nothing is written and the current screen stays as it was.
    virtual bool pending_legacy_migration(
        std::string& /*file*/, std::vector<std::string>& /*target_choices*/) const {
        return false;
    }
    virtual bool migrate_legacy_project(const std::string& /*file*/,
                                        const std::string& /*target*/,
                                        std::string& error) {
        error = "legacy project migration is not available in this host";
        return false;
    }
    virtual void cancel_legacy_migration() {}

    // --- Home recents (docs/project-workflow-implementation.md §3.1, §6) -----
    //
    // The host owns the recents store and records entries on the interactive
    // actions it performs (project open/edit, Build & Debug, successful source
    // and image loads); headless/DAP/golden runs leave the store untouched. The
    // surface only displays the entries and forwards the user's explicit row
    // actions. `recent_entries()` is ordered most recent first, at most five,
    // identity canonical path + target.
    virtual const std::vector<RecentEntry>& recent_entries() const {
        static const std::vector<RecentEntry> kNoEntries;
        return kNoEntries;
    }
    // Forgets one entry by canonical path + target. A false return with an
    // empty error is a no-op (nothing matched); a non-empty error reports why.
    virtual bool forget_recent(const std::string& /*path*/,
                               const std::string& /*target*/,
                               std::string& error) {
        error = "recent history is read-only in this host";
        return false;
    }
    // LOCATE…: opens the host's picker for a replacement path of the missing
    // entry and validates it against the entry's kind and target (project files
    // keep the recorded target; an unresolved entry gains the extension's
    // target). false + empty `error` is a cancelled picker.
    virtual bool choose_recent_replacement(const RecentEntry& /*entry*/,
                                           std::string& /*new_path*/,
                                           std::string& error) {
        error = "locating recent entries is not available in this host";
        return false;
    }
    // The validated relocation following choose_recent_replacement(): keeps the
    // recency position. false leaves the entry unchanged and fills `error`.
    virtual bool relocate_recent(const std::string& /*old_path*/,
                                 const std::string& /*target*/,
                                 const std::string& /*new_path*/,
                                 std::string& error) {
        error = "locating recent entries is not available in this host";
        return false;
    }
    // Home Continue / row primary action: project = open + build & debug to main
    // (leaving the loaded program on the debugger); source = build for the
    // entry's recorded target and load; image = load. A successful load records
    // /re-promotes the entry on the host side. On failure nothing is loaded and
    // the previous program stays. A pending external-build trust or legacy
    // migration is reported through the existing pending_*() hooks exactly like
    // load_path(); the surface checks those before treating the false return as
    // an error.
    virtual bool load_recent(const RecentEntry& /*entry*/, std::string& error) {
        error = "recents are not available in this host";
        return false;
    }
    // Unified Open File picker: returns the chosen path (source, target image or
    // project document), classified by the surface. It does not load or open
    // anything. false + empty error = cancelled; false + error = no picker.
    virtual bool choose_open_file(std::string& /*path*/, std::string& error) {
        error = "Open File is not available in this host";
        return false;
    }
    // Home target selector (krdbg_demo only; a target-locked host refuses /
    // ignores it). Makes `target` the model used for source builds, examples and
    // new projects. false fills `error` (for example a locked host).
    virtual bool select_target(const std::string& /*target*/, std::string& error) {
        error = "this host has a fixed target";
        return false;
    }
};

// One State-panel register (or value) row's exact character hit boxes. The
// surface starts an edit or a memory jump only when the pointer is on the
// label's or the value's rendered characters, never on the empty rest of the
// column cell. Both rectangles already include the State panel's scroll
// offset, so a test can click them directly. `writable` mirrors
// RegisterDef.writable; `integer` is true for Hex/Unsigned/Signed values, the
// only formats whose left click sends the value to the Memory pane.
struct RegisterHit {
    std::string group;
    int index = 0;
    std::string label;
    std::string value;
    Rect label_rect;
    Rect value_rect;
    bool writable = true;
    bool integer = false;
};

// One text row the New Project wizard draws (label, field value, wrapped
// explanation, review line, instruction, error or hint) with its exact drawn
// box. Wrapped rows never exceed the card's inner width and rows from different
// blocks do not overlap, which the 100%/120% and minimum-window tests assert.
struct WizardTextRow {
    Rect rect;
    std::string text;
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
    // The text lines currently loaded in the source pane (diagnostics/tests
    // for external edits and rebuilds).
    [[nodiscard]] std::vector<std::string> displayed_source_lines() const;

    // True when the startup chooser is on screen: no program is loaded, no error
    // is set, and the host has called tick(). Headless renders never call tick(),
    // so the committed empty-state golden keeps the plain "no program loaded"
    // layout while the windowed application starts on the chooser.
    [[nodiscard]] bool chooser_visible() const;

    // Home is the recents-first startup surface; `home_visible()` is the
    // clearer name, `chooser_visible()` remains its historical alias.
    [[nodiscard]] bool home_visible() const;
    // Home's inline message above the footer: the last recents action's failure
    // or notice. Never the status bar, so a failed action leaves the user on
    // Home. `chooser_message()` is the historical alias.
    [[nodiscard]] std::string home_message() const;
    [[nodiscard]] std::string chooser_message() const;
    // The recents rows exactly as drawn, in draw order (present rows in host
    // order, then missing rows): "<KIND>  <name>  <target>  <path>" with
    // "[continue]" on the newest compatible entry. A target-locked VM host
    // draws only entries for its locked target (other-model and unresolved
    // entries are hidden, though the stored history is unchanged); krdbg_demo
    // shows every entry. Missing rows start with "MISSING  ".
    [[nodiscard]] std::vector<std::string> home_rows() const;
    [[nodiscard]] int home_row_count() const;
    [[nodiscard]] int home_selected() const;
    // The row index of the newest compatible entry (the Continue row), or -1
    // when no compatible entry exists. When that entry is missing, its row shows
    // LOCATE / REMOVE and Continue does not silently fall back.
    [[nodiscard]] int home_continue_index() const;
    [[nodiscard]] int home_missing_count() const;
    // The model context: `home_target()` is the selected/locked target id and
    // `home_target_locked()` mirrors the host's fixed-model flag. The selector
    // rows are "(o) kr32"-style chips (one fixed row in a locked host).
    [[nodiscard]] std::string home_target() const;
    [[nodiscard]] bool home_target_locked() const;
    [[nodiscard]] std::vector<std::string> home_target_rows() const;
    // The model-aware EXAMPLES rows exactly as drawn: "<label>  <target>".
    [[nodiscard]] std::vector<std::string> home_example_rows() const;
    [[nodiscard]] bool home_examples_expanded() const;
    // True while Home's category/target pickers wait for a modal answer (the
    // legacy migration prompt or the project picker); used by tests to follow
    // the Home action flow without pixels.
    [[nodiscard]] bool home_busy() const;

    // --- New Project wizard (docs/project-workflow-implementation.md §7) -----
    // The wizard is a modal page over the startup chooser. Two pages: 0 PROJECT
    // (folder/name/description, a compact single-select target selector over
    // the installed catalogs, and the target-dependent project-file preview),
    // 1 SOURCES + REVIEW (multi-select; CREATE here). Its state is observable so
    // interaction tests follow navigation without pixels.
    [[nodiscard]] bool project_wizard_visible() const;
    // 0 = PROJECT, 1 = SOURCES.
    [[nodiscard]] int project_wizard_page() const;
    [[nodiscard]] std::string project_wizard_page_title() const;
    [[nodiscard]] std::string project_wizard_root() const;
    [[nodiscard]] std::string project_wizard_name() const;
    [[nodiscard]] std::string project_wizard_description() const;
    // The current field/banner error: "field: message" when the failure belongs
    // to a field, the message alone otherwise. Empty while the wizard is valid.
    [[nodiscard]] std::string project_wizard_error() const;
    // The SOURCES page rows exactly as drawn ("[x] path"), in ADD FILES order.
    [[nodiscard]] std::vector<std::string> project_wizard_source_rows() const;
    [[nodiscard]] int project_wizard_selected_sources() const;
    // The compact target selector rows on the PROJECT page exactly as drawn
    // ("(o) kr232  KR232" for krdbg_demo; "kr232  KR232  (fixed)" for a
    // target-locked VM host), in canonical order.
    [[nodiscard]] std::vector<std::string> project_wizard_target_rows() const;
    // True when the target at `index` is the single selected target.
    [[nodiscard]] bool project_wizard_target_enabled(int index) const;
    // The selected target id (empty when none / its catalog is missing).
    [[nodiscard]] std::string project_wizard_selected_target() const;
    // The review block on the SOURCES page, one logical line per fact, ending
    // with the artifact the selected target would write.
    [[nodiscard]] std::vector<std::string> project_wizard_review() const;
    // The project document the wizard's PROJECT page previews:
    // "<folder>/<name>.krNproj" with `<folder>` / `<name>` placeholders while
    // the field is empty, and the selected target's extension once known.
    [[nodiscard]] std::string project_wizard_project_file() const;
    // Every text row the wizard draws (labels, field values, wrapped explanatory
    // text, review lines, instruction/error/hint), in draw order, with its exact
    // box. Rows stay inside the card's inner width and never overlap.
    [[nodiscard]] std::vector<WizardTextRow> project_wizard_text_rows() const;

    // --- Project workflow editor (docs/project-workflow-implementation.md §7) --
    //
    // ONE scrolling modal of cards (Project, Sources, Runtime & Libraries, Boot,
    // Build). Its state is observable so interaction tests drive it through the
    // same click/key paths the window uses, and the draw path is the only other
    // consumer. Everything is read-only.
    [[nodiscard]] bool project_editor_visible() const;
    // The section the editor last jumped to via its anchor chips (0 Project,
    // 1 Sources, 2 Runtime & Libraries, 3 Boot, 4 Build). Anchors scroll the one
    // scrolling editor; they are not mode tabs. A successful BUILD / BUILD & DEBUG
    // scrolls to the Build card's Memory Map heading (clamped); a failed build
    // stays at the Build card's status/log area. The anchor row also carries a
    // direct Memory Map jump chip while the map exists (project_editor_map_anchor).
    [[nodiscard]] int project_editor_section() const;
    [[nodiscard]] std::string project_editor_section_title() const;
    // The single scrolling offset in pixels and the visible editor scrollbar
    // (layout().project_editor_scrollbar / _thumb are empty when it fits).
    [[nodiscard]] int project_editor_scroll() const;
    [[nodiscard]] std::string project_editor_root() const;
    [[nodiscard]] std::string project_editor_name() const;
    // The target badge text and whether a usable catalog backs it.
    [[nodiscard]] std::string project_editor_target() const;
    // True when the editor's document is a version-3 multi-target project.
    [[nodiscard]] bool project_editor_multi_target() const;
    // The profile chips exactly as drawn ("(o) kr232"), canonical target order;
    // empty for a v2 project. Clicking a chip switches the active profile.
    [[nodiscard]] std::vector<std::string> project_editor_profile_rows() const;
    [[nodiscard]] bool project_editor_catalog_available() const;
    // The draft's current failure as "field: message" (or the message alone);
    // empty while the draft validates and no action failed.
    [[nodiscard]] std::string project_editor_error() const;
    [[nodiscard]] bool project_editor_dirty() const;
    // True while the dirty-close SAVE / DISCARD / CANCEL confirmation is up.
    [[nodiscard]] bool project_editor_confirm_visible() const;
    // The pinned top-right label: RETURN TO DEBUGGER when a program is loaded,
    // BACK TO HOME otherwise.
    [[nodiscard]] std::string project_editor_return_label() const;
    // SOURCES rows exactly as drawn, with the multi-select state and a missing
    // flag when the referenced file is not on disk. The selection is the row
    // indices the bulk REMOVE/MOVE actions act on.
    [[nodiscard]] std::vector<std::string> project_editor_source_rows() const;
    [[nodiscard]] int project_editor_source_count() const;
    [[nodiscard]] std::vector<int> project_editor_selected_sources() const;
    // EXTERNAL SOURCES rows in the SOURCES card, exactly as drawn
    // ("<path>   <reason>"); the prompt overlay's visibility and its validation
    // error (empty while the reason/path is acceptable).
    [[nodiscard]] std::vector<std::string> project_editor_external_source_rows() const;
    [[nodiscard]] int project_editor_external_source_count() const;
    [[nodiscard]] bool project_editor_external_prompt_visible() const;
    [[nodiscard]] std::string project_editor_external_prompt_error() const;
    // RUNTIME & LIBRARIES rows exactly as drawn (catalog group items, then the
    // custom objects in link order), and the BOOT rows. A one-of group row is
    // marked "(o)"/"( )", a many group "[x]"/"[ ]", and "none" for allow_none.
    [[nodiscard]] std::vector<std::string> project_editor_library_rows() const;
    [[nodiscard]] std::vector<std::string> project_editor_boot_rows() const;
    [[nodiscard]] std::vector<std::string> project_editor_custom_object_rows() const;
    // BUILD rows: per-target build/clean result and the last-good image.
    [[nodiscard]] std::vector<std::string> project_editor_build_rows() const;
    // The read-only build-log view: whether it is up and its complete text.
    [[nodiscard]] bool project_editor_build_log_visible() const;
    [[nodiscard]] std::string project_editor_build_log_text() const;
    // The BUILD card's one-line status (empty before any build).
    [[nodiscard]] std::string project_editor_build_status() const;
    // True only for the synchronous host build call that is currently running;
    // the matching BUILD/BUILD & DEBUG/CLEAN button is drawn highlighted.
    [[nodiscard]] bool project_editor_build_running() const;
    // The windowed host installs this so project-build progress can repaint
    // immediately; a headless surface leaves it empty.
    void set_repaint_callback(std::function<void()> callback);
    // The last build result rows exactly as reported (for live-span matching in
    // tests); empty before any build.
    [[nodiscard]] std::vector<ProjectBuildStatus> project_editor_build_results() const;
    // The Build card's MEMORY MAP panel: visible after a successful build (or
    // when the last successful build's map is retained after a later failure).
    // `map_tab` is 0 Program, 1 Kernel (only when a kernel image was built).
    // `map_text` is the full-map viewer's raw text; `map_summary` is the panel's
    // own lines (summary, regions, spans, sections) for headless assertions.
    [[nodiscard]] bool project_editor_map_visible() const;
    [[nodiscard]] int project_editor_map_tab() const;
    [[nodiscard]] std::string project_editor_map_tab_title() const;
    [[nodiscard]] std::vector<std::string> project_editor_map_summary() const;
    [[nodiscard]] std::string project_editor_map_notice() const;
    [[nodiscard]] bool project_editor_full_map_visible() const;
    [[nodiscard]] std::string project_editor_full_map_text() const;
    // SAVE AS… target selector: rows ("(o) kr32"), selected target id.
    [[nodiscard]] bool project_editor_save_as_visible() const;
    [[nodiscard]] std::vector<std::string> project_editor_save_as_target_rows() const;
    [[nodiscard]] std::string project_editor_save_as_target() const;
    // The project's external build command as resolved for display, without
    // running it: the expanded argv, its project-relative image, and whether this
    // session already trusts it. Empty argv when the project declares no command.
    [[nodiscard]] std::vector<std::string> project_editor_external_command() const;
    [[nodiscard]] std::string project_editor_external_image() const;
    [[nodiscard]] bool project_editor_external_trusted() const;
    // True while the external command's TRUST & RUN / CANCEL card is up.
    [[nodiscard]] bool project_editor_external_confirm_visible() const;

    // --- PROJECT toolbar picker and legacy migration prompt ------------------
    // PROJECT is always drawn immediately after BUILD. With no project open,
    // clicking it shows this small picker (Open Project / New Project / CANCEL).
    [[nodiscard]] bool project_picker_visible() const;
    // The v1 migration prompt: target rows ("(o) kr32"), the pending legacy file
    // and the selected target. Visible after an OPEN/LOAD hit a `.krproj`.
    [[nodiscard]] bool legacy_prompt_visible() const;
    [[nodiscard]] std::string legacy_prompt_file() const;
    [[nodiscard]] std::vector<std::string> legacy_prompt_target_rows() const;
    [[nodiscard]] std::string legacy_prompt_target() const;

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

    // The Memory pane's hexadecimal dump rows: 16 rows of 16 bytes each (256
    // bytes from memory_base(), every VM), formatted exactly as drawn:
    // "<address>  <16 hex bytes>  <16 ASCII bytes>". The hex dump is scrollable
    // within the unchanged Memory panel height.
    [[nodiscard]] std::vector<std::string> memory_dump_lines() const;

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
    // The tooltip last shown: logical lines separated by '\n' (instruction
    // tooltips are three lines: actual text, canonical signature, description)
    // and the wrapped rows the surface actually draws. Both are empty while no
    // tooltip is visible.
    [[nodiscard]] std::string tooltip_text() const;
    [[nodiscard]] std::vector<std::string> tooltip_rows() const;
    // The tooltip's last drawn rectangle; empty while no tooltip is visible.
    [[nodiscard]] Rect tooltip_rect() const;
    // The inline register-value editor (opened by right-clicking a writable
    // register's value characters): whether it is active, its current buffer
    // (prefilled with the displayed value) and the caret index in that buffer.
    [[nodiscard]] bool state_edit_active() const;
    [[nodiscard]] std::string state_edit_value() const;
    [[nodiscard]] int state_edit_cursor() const;
    // Exact-character hit boxes for every drawn register/value row, in draw
    // order. Read-only observability for the register interaction tests.
    [[nodiscard]] std::vector<RegisterHit> register_hits() const;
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
