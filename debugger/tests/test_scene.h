#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fake_debug_info.h"
#include "fake_target.h"
#include "krdbg/project.h"
#include "krdbg/session.h"
#include "krdbg/surface.h"
#include "project_host.h"

namespace krdbg::test {

// A host that supports nothing yet. The M0 shell only asks whether KERNEL is
// supported, so every other action reports "not available".
class FakeHost final : public IHostServices {
public:
    explicit FakeHost(bool kernel = false) : kernel_supported(kernel) {}

    bool choose_and_load(std::string& error) override {
        ++load_calls;
        if (install_pending_load(error)) {
            return false;
        }
        error = load_error.empty() ? "LOAD is not available in the M0 shell"
                                   : load_error;
        last_error = error;
        return false;
    }
    bool load_path(const std::string& path, std::string& error) override {
        (void)path;
        ++load_path_calls;
        if (install_pending_load(error)) {
            return false;
        }
        error = load_error.empty() ? "LOAD is not available in the M0 shell"
                                   : load_error;
        last_error = error;
        return false;
    }
    bool supports_kernel_load() const override { return kernel_supported; }
    bool last_load_was_source() const override { return last_load_source; }
    bool load_kernel(std::string& error) override {
        ++kernel_calls;
        error = "KERNEL is not available in the M0 shell";
        last_error = error;
        return false;
    }
    bool reload(std::string& error) override {
        ++reload_calls;
        if (!reload_ok) {
            error = reload_error.empty() ? "RESET is not available in the M0 shell"
                                         : reload_error;
            last_error = error;
            return false;
        }
        return true;
    }
    std::string clipboard_text() override { return clipboard; }
    bool set_clipboard_text(std::string_view text) override {
        clipboard = std::string(text);
        ++clipboard_writes;
        return clipboard_write_ok;
    }
    void show_error(std::string_view message) override {
        last_error = std::string(message);
    }
    SettingsSchema settings_schema() const override { return schema; }
    SettingsSnapshot settings_values() const override { return values; }
    SettingsApplyResult apply_settings(const SettingsSnapshot& next,
                                       SettingsLayer layer) override {
        ++apply_calls;
        last_layer = layer;
        last_applied = next;
        if (apply_result.ok) {
            values = next;
        }
        return apply_result;
    }

    // --- Project workflow (Phase 2B) ----------------------------------------
    // The surface routes OPEN PROJECT / PROJECTS rows / NEW PROJECT / the wizard's
    // folder step through these exact IHostServices signatures. A test sets the
    // fields before a scene opens; nothing here touches the filesystem, so the
    // surface's own wizard creation is the only code under test that writes.
    // A test sets `project_open_project`/`project_open_location` before an OPEN
    // PROJECT click; the successful host action then exposes it to the surface,
    // which opens the project manager on it.
    void adopt_opened_project() {
        if (project_open_project.has_value()) {
            opened_project = project_open_project;
            opened_location = project_open_location;
        }
    }

    bool open_project_dialog(std::string& error) override {
        ++open_project_dialog_calls;
        if (!project_open_ok) {
            error = project_open_error;
            last_error = error;
            return false;
        }
        adopt_opened_project();
        return true;
    }
    bool open_project(const std::string& root, std::string& error) override {
        ++open_project_calls;
        last_opened_project_root = root;
        if (!project_open_ok) {
            error = project_open_error;
            last_error = error;
            return false;
        }
        adopt_opened_project();
        return true;
    }
    bool choose_new_project_folder(std::string& root, std::string& error) override {
        ++new_project_calls;
        if (!new_project_ok) {
            error = new_project_error;
            last_error = error;
            return false;
        }
        root = new_project_root;
        return true;
    }
    bool remember_project_root(const std::string& root, std::string& error) override {
        remembered_roots.push_back(root);
        if (!remember_project_ok) {
            error = remember_project_error.empty() ? "cannot save recent projects"
                                                   : remember_project_error;
            return false;
        }
        if (std::find(recent_roots.begin(), recent_roots.end(), root) ==
            recent_roots.end()) {
            recent_roots.insert(recent_roots.begin(), root);
        }
        return true;
    }
    const std::vector<std::string>& recent_project_roots() const override {
        return recent_roots;
    }

    // --- Project manager editor (Phase 3) ------------------------------------
    // The fake host exposes an opened project, commits saves through the shared
    // writer (so a surface test can assert the on-disk round-trip), routes the
    // editor's pickers through configurable fields, and answers a build with
    // scripted per-target results. Nothing here compiles a program.
    const krdbg::project::Project* open_project() const override {
        return opened_project.has_value() ? &*opened_project : nullptr;
    }
    krdbg::project::ProjectLocation open_project_location() const override {
        return opened_location;
    }
    bool save_project(const krdbg::project::Project& project,
                      const krdbg::project::ProjectLocation& location,
                      krdbg::project::Diagnostics& diagnostics,
                      std::string& error) override {
        ++save_project_calls;
        if (!save_ok) {
            error = save_error;
            return false;
        }
        if (!krdbg::project::save_project_file(location.file, project,
                                               diagnostics)) {
            error = "cannot write the project file";
            return false;
        }
        opened_project = project;
        opened_location = location;
        saved_projects.push_back(project);
        return true;
    }
    bool save_project_as(const krdbg::project::Project& project,
                         const std::string& root,
                         krdbg::project::ProjectLocation& location,
                         krdbg::project::Diagnostics& diagnostics,
                         std::string& error) override {
        ++save_project_as_calls;
        if (!save_as_ok) {
            error = save_as_error;
            return false;
        }
        const std::string canonical =
            krdbg::project::canonical_project_root(root);
        location.root = canonical;
        location.file = krdbg::project::resolve_project_file(canonical);
        if (!krdbg::project::save_project_file(location.file, project,
                                               diagnostics)) {
            error = "cannot write the project file";
            return false;
        }
        opened_project = project;
        opened_location = location;
        ++save_as_writes;
        return true;
    }
    bool choose_folder_dialog(std::string& folder,
                              std::string& error) override {
        ++choose_folder_calls;
        if (!choose_folder_ok) {
            error = choose_folder_error;
            return false;
        }
        folder = chosen_folder;
        return true;
    }
    bool choose_source_file_dialog(std::string& file,
                                   std::string& error) override {
        ++choose_source_file_calls;
        if (!choose_source_file_ok) {
            error = choose_source_file_error;
            return false;
        }
        file = chosen_source_file;
        return true;
    }
    void set_project_build_progress(
        std::function<void(std::string_view)> progress) override {
        project_build_progress = std::move(progress);
    }
    bool build_project(const krdbg::project::Project& project,
                       const krdbg::project::ProjectLocation& location,
                       const std::vector<std::string>& targets, bool clean,
                       std::vector<krdbg::ProjectBuildStatus>& results,
                       std::string& error) override {
        ++build_project_calls;
        if (project_build_progress) {
            for (const std::string& line : next_build_progress) {
                project_build_progress(line);
            }
        }
        last_build_targets = targets;
        last_build_clean = clean;
        last_build_project = project;
        last_build_location = location;
        if (!build_ok) {
            results.clear();
            error = build_error;
            return false;
        }
        results.clear();
        for (const std::string& target : targets) {
            krdbg::ProjectBuildStatus status;
            status.target = target;
            status.clean = clean;
            status.ok = true;
            status.log = next_build_log;
            status.image = krdbg::project::resolve_output(project, target,
                                                          location.root);
            bool target_ok = next_build_ok;
            const auto target_result = next_build_ok_by_target.find(target);
            if (target_result != next_build_ok_by_target.end()) {
                target_ok = target_result->second;
            }
            if (!target_ok) {
                status.ok = false;
                status.error = next_build_error;
                const auto preserved = preserved_images.find(target);
                if (preserved != preserved_images.end()) {
                    status.preserved_image = preserved->second;
                }
            }
            results.push_back(std::move(status));
        }
        return true;
    }

    // --- Advanced project build (Phase 4A) ---------------------------------
    // The fake host answers the external-command query from configured fields
    // without running anything, records the explicit trust, and reports one
    // scripted result row when the external build is executed. `load_project_image`
    // is separate from LOAD's load_path so a build's auto-load is observable
    // without changing the M0 shell's LOAD behaviour the other rows assert.
    bool project_external_build(
        const krdbg::project::Project& project,
        const krdbg::project::ProjectLocation& location,
        krdbg::ProjectExternalBuild& command, std::string& error) override {
        ++project_external_build_calls;
        last_external_project = project;
        last_external_location = location;
        if (!project_external_ok) {
            command = krdbg::ProjectExternalBuild{};
            error = project_external_error;
            return false;
        }
        command = krdbg::ProjectExternalBuild{};
        command.available = external_available || project.build.has_value();
        if (!command.available) {
            return true;
        }
        command.confirmed = external_confirmed;
        command.argv = external_argv;
        command.image = external_image;
        return true;
    }
    bool confirm_project_external_build(
        const krdbg::project::Project& /*project*/,
        const krdbg::project::ProjectLocation& /*location*/,
        std::string& error) override {
        ++confirm_external_build_calls;
        if (!confirm_external_ok) {
            error = confirm_external_error;
            return false;
        }
        external_confirmed = true;
        return true;
    }
    bool build_project_external(
        const krdbg::project::Project& project,
        const krdbg::project::ProjectLocation& location,
        const std::string& target,
        std::vector<krdbg::ProjectBuildStatus>& results,
        std::string& error) override {
        ++build_project_external_calls;
        last_external_project = project;
        last_external_location = location;
        last_external_target = target;
        if (!external_build_ok) {
            results.clear();
            error = external_build_error;
            return false;
        }
        krdbg::ProjectBuildStatus status;
        status.target = target;
        status.ok = true;
        status.image = external_image;
        results = {std::move(status)};
        return true;
    }
    bool load_project_image(const std::string& image,
                            std::string& error) override {
        ++load_project_image_calls;
        last_loaded_image = image;
        if (!load_project_image_ok) {
            error = load_project_image_error;
            return false;
        }
        return true;
    }

    // --- Project LOAD external trust (Phase 4A) ------------------------------
    // `next_project_load` is what the demo host's LOAD path reports when the
    // picked `.krproj` declares an untrusted external command: choose_and_load /
    // load_path install it as the waiting request and fail. The surface shows the
    // card, then calls confirm_project_load() (which records the trust and
    // performs the build and load) or cancel_project_load() (which runs nothing).
    std::string active_target() const override { return active_target_value; }
    void note_active_target(const std::string& target) override {
        ++note_active_target_calls;
        last_note_active_target = target;
        active_target_value = target;
    }
    krdbg::ProjectLoadConfirmation pending_project_load() const override {
        return pending_load;
    }
    bool confirm_project_load(std::string& error) override {
        ++confirm_project_load_calls;
        if (!pending_load.pending) {
            error = "no project load is waiting for confirmation";
            last_error = error;
            return false;
        }
        // The waiting request is consumed either way, like the demo host: a
        // refusal reports why and leaves nothing to re-confirm implicitly.
        const std::string target = pending_load.target;
        const std::string image = pending_load.command.image;
        pending_load = krdbg::ProjectLoadConfirmation{};
        if (!confirm_project_load_ok) {
            error = confirm_project_load_error;
            last_error = error;
            return false;
        }
        // The real host records the session trust and re-runs the waiting load;
        // the surface only reports the decision.
        ++build_project_external_calls;
        if (!load_project_image_ok) {
            error = load_project_image_error;
            last_error = error;
            return false;
        }
        ++load_project_image_calls;
        last_loaded_image = image;
        active_target_value = target;
        return true;
    }
    void cancel_project_load() override {
        ++cancel_project_load_calls;
        pending_load = krdbg::ProjectLoadConfirmation{};
    }

    bool kernel_supported = false;
    bool last_load_source = false;
    int load_calls = 0;
    int kernel_calls = 0;
    int reload_calls = 0;
    std::string last_error;
    std::string clipboard;
    bool clipboard_write_ok = true;
    int clipboard_writes = 0;
    SettingsSchema schema;
    SettingsSnapshot values;
    SettingsSnapshot last_applied;
    SettingsApplyResult apply_result;
    int apply_calls = 0;
    SettingsLayer last_layer = SettingsLayer::User;
    bool reload_ok = true;
    // The complete text a failed LOAD/BUILD returns. A multi-line value models
    // the host combining its error with the compiler/linker output.
    std::string load_error;
    std::string reload_error;

    bool project_open_ok = true;
    std::string project_open_error;
    int open_project_dialog_calls = 0;
    int open_project_calls = 0;
    std::string last_opened_project_root;
    bool new_project_ok = false;
    std::string new_project_root;
    std::string new_project_error;
    int new_project_calls = 0;
    bool remember_project_ok = true;
    std::string remember_project_error;
    std::vector<std::string> remembered_roots;
    std::vector<std::string> recent_roots;

    // --- Project manager editor state ---------------------------------------
    std::optional<krdbg::project::Project> project_open_project;
    krdbg::project::ProjectLocation project_open_location;
    std::optional<krdbg::project::Project> opened_project;
    krdbg::project::ProjectLocation opened_location;
    int save_project_calls = 0;
    int save_project_as_calls = 0;
    int save_as_writes = 0;
    bool save_ok = true;
    std::string save_error;
    bool save_as_ok = true;
    std::string save_as_error;
    std::vector<krdbg::project::Project> saved_projects;
    int choose_folder_calls = 0;
    bool choose_folder_ok = false;
    std::string chosen_folder;
    std::string choose_folder_error;
    int choose_source_file_calls = 0;
    bool choose_source_file_ok = false;
    std::string chosen_source_file;
    std::string choose_source_file_error;
    int build_project_calls = 0;
    std::function<void(std::string_view)> project_build_progress;
    // Lines a fake build emits through the progress sink before returning.
    std::vector<std::string> next_build_progress;
    bool build_ok = true;
    std::string build_error;
    bool next_build_ok = true;
    std::string next_build_error;
    std::string next_build_log;
    std::map<std::string, bool> next_build_ok_by_target;
    std::map<std::string, std::string> preserved_images;
    std::vector<std::string> last_build_targets;
    bool last_build_clean = false;
    krdbg::project::Project last_build_project;
    krdbg::project::ProjectLocation last_build_location;

    // --- Advanced project build state (Phase 4A) ----------------------------
    int project_external_build_calls = 0;
    bool project_external_ok = true;
    std::string project_external_error;
    bool external_available = false;
    bool external_confirmed = false;
    std::vector<std::string> external_argv;
    std::string external_image;
    int confirm_external_build_calls = 0;
    bool confirm_external_ok = true;
    std::string confirm_external_error;
    int build_project_external_calls = 0;
    bool external_build_ok = true;
    std::string external_build_error;
    std::string last_external_target;
    krdbg::project::Project last_external_project;
    krdbg::project::ProjectLocation last_external_location;
    int load_project_image_calls = 0;
    bool load_project_image_ok = true;
    std::string load_project_image_error;
    std::string last_loaded_image;

    // --- Project LOAD external trust and active target -----------------------
    // `next_project_load` is consumed by the next LOAD/OPEN: the fake host
    // reports it as the waiting request and fails the load, exactly like the demo
    // host on an untrusted external project. A test sets `active_target_value` to
    // model the machine a real load fixed.
    std::string active_target_value;
    int note_active_target_calls = 0;
    std::string last_note_active_target;
    krdbg::ProjectLoadConfirmation next_project_load;
    krdbg::ProjectLoadConfirmation pending_load;
    int confirm_project_load_calls = 0;
    bool confirm_project_load_ok = true;
    std::string confirm_project_load_error;
    int cancel_project_load_calls = 0;
    int load_path_calls = 0;

    // Consumes `next_project_load` into the waiting request and reports the
    // trust failure that made the host stop. Returns false when no request was
    // staged, so the ordinary LOAD failure fields still apply.
    bool install_pending_load(std::string& error) {
        if (!next_project_load.pending) {
            return false;
        }
        pending_load = next_project_load;
        next_project_load = krdbg::ProjectLoadConfirmation{};
        error = "the external build command has not been trusted in this session";
        last_error = error;
        return true;
    }
};

// Owns the session, host and surface in the order the surface needs. `loaded`
// selects the fake loaded state for the golden baseline. `has_display` adds the
// opt-in text terminal; it defaults off so every golden captured before the
// display existed keeps its hash.
class TestScene {
public:
    explicit TestScene(bool loaded, bool running = false,
                       bool kernel_supported = false, bool has_com = true,
                       bool has_video = true, bool has_display = false)
        : host(kernel_supported) {
        // The scenes assert on interaction, so each tick advances the same small
        // slice they were written against; the application's default is larger.
        // The id is qualified like every aggregated setting.
        host.values.values["vm.time_slice"] = std::int64_t{10000};
        auto target = std::make_unique<FakeTarget>(has_com, has_video, has_display);
        fake_target = target.get();
        session = std::make_unique<DebugSession>(
            std::move(target), std::optional<DebugInfo>{make_fake_debug_info()},
            std::function<bool(IDebugTarget&, std::string&)>{});
        surface = std::make_unique<DebuggerSurface>(*session, host);
        surface->resize(1440, 900);
        if (loaded) {
            surface->set_program_info(
                ProgramInfo{"examples/fake/main.c", "fake.kr32", 0x1000, true});
        }
        if (running) {
            send_key(platform::key::F5);
        }
    }

    bool send_key(int key, int character = 0, bool control = false) {
        platform::Event event;
        event.kind = platform::Event::Kind::KeyDown;
        event.key = key;
        event.character = character;
        event.control = control;
        return surface->handle_event(event);
    }

    // The window's close button: handle_event returns false when the application
    // should quit (the window loop's contract). A dirty modal may consume it.
    bool close_window() {
        platform::Event event;
        event.kind = platform::Event::Kind::Quit;
        return surface->handle_event(event);
    }

    bool click(int x, int y, int button = 0) {
        platform::Event event;
        event.kind = platform::Event::Kind::MouseDown;
        event.x = x;
        event.y = y;
        event.button = button;
        return surface->handle_event(event);
    }

    bool mouse_move(int x, int y) {
        platform::Event event;
        event.kind = platform::Event::Kind::MouseMove;
        event.x = x;
        event.y = y;
        return surface->handle_event(event);
    }

    bool mouse_up(int x, int y) {
        platform::Event event;
        event.kind = platform::Event::Kind::MouseUp;
        event.x = x;
        event.y = y;
        return surface->handle_event(event);
    }

    bool wheel(int x, int y, int delta) {
        platform::Event event;
        event.kind = platform::Event::Kind::Wheel;
        event.x = x;
        event.y = y;
        event.wheel = delta;
        return surface->handle_event(event);
    }

    [[nodiscard]] std::uint64_t render_hash() {
        krdbg::Canvas canvas(surface->width(), surface->height());
        surface->render(canvas);
        return canvas.hash();
    }

    FakeHost host;
    FakeTarget* fake_target = nullptr;
    std::unique_ptr<DebugSession> session;
    std::unique_ptr<DebuggerSurface> surface;
};

} // namespace krdbg::test
