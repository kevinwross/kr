#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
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

// A small in-memory target catalog for surface tests: a required one-of runtime
// group with a fallback, an optional many group, and (for kr232) a boot kernel
// group with a None row. It mirrors the shape of the installed catalogs without
// depending on checkout files, so surface tests run from any build tree.
inline krdbg::TargetCatalog default_test_catalog(std::string target) {
    using namespace krdbg;
    const auto unit = [](const char* path) {
        TargetCatalogUnit value;
        value.path = path;
        value.kind = TargetCatalogUnitKind::Source;
        return value;
    };
    TargetCatalog catalog;
    catalog.target = target;
    catalog.display_name = target == "kr32"    ? "KR32"
                           : target == "kr216" ? "KR216"
                                               : "KR232";
    catalog.project_extension = std::string(project::project_extension_for(target));
    catalog.optimization_levels = {"-O0", "-O1", "-O2", "-Os"};
    catalog.default_optimization = "-O2";
    catalog.supports_listings = true;
    catalog.source_extensions = {".c", ".cc", ".cpp", ".cxx", ".s"};
    catalog.memory_regions = {
        TargetMemoryRegion{"ram", "RAM", 0x00010000, 0x08000000,
                           TargetMemoryRegionKind::Ram},
        TargetMemoryRegion{"device", "Device window", 0xFFF00000, 0x000F0000,
                           TargetMemoryRegionKind::Device},
    };
    TargetCatalogGroup runtime;
    runtime.id = "runtime";
    runtime.label = "Runtime";
    runtime.section = "libraries";
    runtime.selection = TargetCatalogSelection::One;
    runtime.required = true;
    TargetCatalogItem standard;
    standard.id = "standard";
    standard.label = "Standard runtime";
    standard.description = "Startup and the standard package set.";
    standard.is_default = true;
    standard.fallback = "full";
    standard.units = {unit("runtime/crt0.s")};
    TargetCatalogItem full;
    full.id = "full";
    full.label = "Full runtime";
    full.description = "The full C/C++ runtime linked wide.";
    full.far_calls = true;
    full.units = {unit("runtime/crt0.s"), unit("runtime/libc_full.c")};
    runtime.items = {standard, full};
    TargetCatalogGroup libraries;
    libraries.id = "libraries";
    libraries.label = "Optional libraries";
    libraries.section = "libraries";
    libraries.selection = TargetCatalogSelection::Many;
    TargetCatalogItem display;
    display.id = "display";
    display.label = "Display";
    display.description = "Display device support.";
    display.is_default = true;
    display.units = {unit("runtime/display.c")};
    TargetCatalogItem input;
    input.id = "input";
    input.label = "Input";
    input.description = "Keyboard/input helpers.";
    input.is_default = true;
    input.units = {unit("runtime/input.c")};
    TargetCatalogItem gfx;
    gfx.id = "gfx";
    gfx.label = "Graphics";
    gfx.description = "Framebuffer drawing helpers.";
    gfx.units = {unit("runtime/gfx.c")};
    libraries.items = {display, input, gfx};
    catalog.groups = {runtime, libraries};
    catalog.examples = {
        TargetCatalogExample{"Mandelbrot", "examples/mandelbrot.cpp", "Floating-point renderer."},
        TargetCatalogExample{"Form test", "examples/formtest.cpp", "Console form test."},
        TargetCatalogExample{"Balanced tree", "examples/balanced-tree.cpp", "Tree benchmark."},
        TargetCatalogExample{"Counter", "examples/counter.c", "Small C counter."},
    };
    if (target == "kr232") {
        TargetCatalogGroup kernel;
        kernel.id = "kernel";
        kernel.label = "Kernel";
        kernel.section = "boot";
        kernel.selection = TargetCatalogSelection::One;
        kernel.required = false;
        kernel.allow_none = true;
        TargetCatalogItem minimal;
        minimal.id = "minimal";
        minimal.label = "Minimal test kernel";
        minimal.description = "Builds a kernel+user pair; select None for a standalone image.";
        minimal.entry = "_start";
        minimal.units = {unit("kernel/kernel.s")};
        kernel.items = {minimal};
        catalog.groups.push_back(std::move(kernel));
    }
    return catalog;
}

inline std::string default_map_text() {
    return "base=0x2000 entry=0x2000\n"
           "section address size\n"
           ".text 0x2000 256\n"
           ".rodata 0x2100 64\n"
           ".data 0x2140 32\n"
           ".bss 0x2160 32\n"
           ".debug_info 0x0 512\n"
           ".kdbg 0x0 64\n"
           "symbol value size binding\n"
           "_start 0x2000 0 global\n"
           "main 0x2010 42 global\n";
}

inline std::string default_kernel_map_text() {
    return "base=0x0 entry=0x0\n"
           "section address size\n"
           ".text 0x0 128\n"
           ".data 0x80 16\n"
           ".bss 0x90 8\n"
           ".debug_info 0x0 96\n"
           "symbol value size binding\n"
           "_start 0x0 0 global\n";
}

inline void write_fake_map(const std::string& path, const std::string& text,
                           bool enabled) {
    if (!enabled || path.empty()) {
        return;
    }
    std::error_code code;
    const std::filesystem::path file(path);
    std::filesystem::create_directories(file.parent_path(), code);
    std::ofstream output(file, std::ios::binary);
    output << text;
}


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
        last_loaded_path = path;
        if (install_pending_load(error)) {
            return false;
        }
        if (load_path_ok) {
            if (after_load_path) {
                after_load_path();
            }
            return true;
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
        if (project_open_multi.has_value()) {
            opened_multi = project_open_multi;
        } else {
            opened_multi.reset();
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
    bool open_project(const std::string& root, const std::string& target,
                      std::string& error) override {
        last_open_project_target = target;
        return open_project(root, error);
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
    const krdbg::project::MultiTargetProject* open_multi_project() const override {
        return opened_multi.has_value() ? &*opened_multi : nullptr;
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
        const krdbg::TargetCatalog* catalog = nullptr;
        krdbg::TargetCatalog resolved;
        std::string catalog_error;
        if (target_catalog(project.target, resolved, catalog_error)) {
            catalog = &resolved;
        }
        const bool saved = catalog != nullptr
                               ? krdbg::project::save_project_file(
                                     location.file, project, *catalog, diagnostics)
                               : krdbg::project::save_project_file(
                                     location.file, project, diagnostics);
        if (!saved) {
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
        location.file =
            krdbg::project::resolve_project_file(canonical, project.name,
                                                 project.target);
        const krdbg::TargetCatalog* catalog = nullptr;
        krdbg::TargetCatalog resolved;
        std::string catalog_error;
        if (target_catalog(project.target, resolved, catalog_error)) {
            catalog = &resolved;
        }
        const bool saved = catalog != nullptr
                               ? krdbg::project::save_project_file(
                                     location.file, project, *catalog, diagnostics)
                               : krdbg::project::save_project_file(
                                     location.file, project, diagnostics);
        if (!saved) {
            error = "cannot write the project file";
            return false;
        }
        opened_project = project;
        opened_location = location;
        saved_projects.push_back(project);
        ++save_as_writes;
        return true;
    }
    bool save_multi_project(const krdbg::project::MultiTargetProject& project,
                            const std::string& target,
                            const krdbg::project::ProjectLocation& location,
                            krdbg::project::Diagnostics& diagnostics,
                            std::string& error) override {
        ++save_multi_project_calls;
        if (!save_ok) {
            error = save_error;
            return false;
        }
        std::map<std::string, krdbg::TargetCatalog> owned;
        krdbg::project::TargetCatalogMap catalogs;
        for (const std::string& id :
             krdbg::project::target_profile_ids(project)) {
            krdbg::TargetCatalog catalog;
            std::string ignored;
            if (target_catalog(id, catalog, ignored)) {
                auto [it, inserted] = owned.emplace(id, std::move(catalog));
                if (inserted) {
                    catalogs.emplace(id, &it->second);
                }
            }
        }
        krdbg::project::ProjectLocation target_location = location;
        if (target_location.file.empty()) {
            target_location.file = krdbg::project::resolve_project_file(
                project, target_location.root);
        }
        if (!krdbg::project::save_multi_target_project_file(
                target_location.file, project, catalogs, diagnostics)) {
            error = "cannot write the project file";
            return false;
        }
        const krdbg::project::TargetResolutionResult resolved =
            krdbg::project::resolve_target_project(project, target);
        if (resolved.ok) {
            opened_project = resolved.project;
        }
        opened_multi = project;
        opened_location = target_location;
        saved_multi_projects.push_back(project);
        return true;
    }
    bool save_multi_project_as(const krdbg::project::MultiTargetProject& project,
                               const std::string& target,
                               const std::string& root,
                               krdbg::project::ProjectLocation& location,
                               krdbg::project::Diagnostics& diagnostics,
                               std::string& error) override {
        ++save_multi_project_as_calls;
        if (!save_as_ok) {
            error = save_as_error;
            return false;
        }
        const std::string canonical =
            krdbg::project::canonical_project_root(root);
        location.root = canonical;
        location.file =
            krdbg::project::resolve_project_file(project, canonical);
        std::map<std::string, krdbg::TargetCatalog> owned;
        krdbg::project::TargetCatalogMap catalogs;
        for (const std::string& id :
             krdbg::project::target_profile_ids(project)) {
            krdbg::TargetCatalog catalog;
            std::string ignored;
            if (target_catalog(id, catalog, ignored)) {
                auto [it, inserted] = owned.emplace(id, std::move(catalog));
                if (inserted) {
                    catalogs.emplace(id, &it->second);
                }
            }
        }
        if (!krdbg::project::save_multi_target_project_file(
                location.file, project, catalogs, diagnostics)) {
            error = "cannot write the project file";
            return false;
        }
        const krdbg::project::TargetResolutionResult resolved =
            krdbg::project::resolve_target_project(project, target);
        if (resolved.ok) {
            opened_project = resolved.project;
        }
        opened_multi = project;
        opened_location = location;
        saved_multi_projects.push_back(project);
        ++save_as_writes;
        return true;
    }
    bool choose_folder_dialog(std::string& folder, std::string& error,
                              std::string_view initial_directory = {}) override {
        ++choose_folder_calls;
        choose_folder_directory = std::string(initial_directory);
        if (!choose_folder_ok) {
            error = choose_folder_error;
            return false;
        }
        folder = chosen_folder;
        return true;
    }
    bool choose_source_file_dialog(std::string& file, std::string& error,
                                   std::string_view initial_directory = {}) override {
        ++choose_source_file_calls;
        choose_source_file_directory = std::string(initial_directory);
        if (!choose_source_file_ok) {
            error = choose_source_file_error;
            return false;
        }
        file = chosen_source_file;
        return true;
    }
    bool choose_source_files_dialog(std::vector<std::string>& files,
                                    std::string& error,
                                    std::string_view initial_directory = {}) override {
        ++choose_source_files_calls;
        choose_source_files_directory = std::string(initial_directory);
        if (!choose_source_files_ok) {
            error = choose_source_files_error;
            return false;
        }
        files = chosen_source_files;
        return true;
    }
    bool target_catalog(const std::string& target, krdbg::TargetCatalog& catalog,
                        std::string& error) const override {
        ++target_catalog_calls;
        if (!target_catalog_ok) {
            error = target_catalog_error.empty()
                        ? "no target catalog is installed for " + target
                        : target_catalog_error;
            return false;
        }
        const auto stored = target_catalogs.find(target);
        if (stored != target_catalogs.end()) {
            catalog = stored->second;
            return true;
        }
        for (const std::string& id : krdbg::project::target_ids()) {
            if (id == target) {
                catalog = default_test_catalog(target);
                return true;
            }
        }
        error = "unknown target " + target;
        return false;
    }
    // Bumped by a test to simulate the host invalidating its catalog inputs
    // (project root/settings change or an overlay/base document edit).
    mutable std::uint64_t catalog_generation_value = 0;
    std::uint64_t catalog_generation() const override {
        return catalog_generation_value;
    }
    bool target_locked() const override { return target_locked_value; }
    bool load_project_build(const krdbg::ProjectBuildStatus& status,
                            std::string& error) override {
        ++load_project_build_calls;
        last_load_build = status;
        if (!load_project_build_ok) {
            error = load_project_build_error;
            return false;
        }
        last_loaded_image = status.image;
        return true;
    }
    bool pending_legacy_migration(std::string& file,
                                  std::vector<std::string>& target_choices) const override {
        if (pending_legacy_file.empty()) {
            return false;
        }
        file = pending_legacy_file;
        target_choices = pending_legacy_choices;
        return true;
    }
    bool migrate_legacy_project(const std::string& file,
                                const std::string& target,
                                std::string& error) override {
        ++migrate_legacy_calls;
        last_migrated_file = file;
        last_migrated_target = target;
        if (!migrate_legacy_ok) {
            error = migrate_legacy_error;
            return false;
        }
        pending_legacy_file.clear();
        if (project_open_project.has_value()) {
            opened_project = project_open_project;
            opened_location = project_open_location;
        }
        return true;
    }
    void cancel_legacy_migration() override {
        ++cancel_legacy_calls;
        pending_legacy_file.clear();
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
            if (!clean) {
                status.image =
                    krdbg::project::resolve_output(project, location.root);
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
                } else {
                    const std::string absolute_image =
                        krdbg::project::resolve_relative_path(location.root,
                                                              status.image);
                    status.map = next_map_path.empty()
                                     ? absolute_image + ".map"
                                     : next_map_path;
                    write_fake_map(status.map,
                                   next_map_text.empty() ? default_map_text()
                                                         : next_map_text,
                                   write_fake_maps);
                    if (!next_build_kernel.empty()) {
                        status.kernel = next_build_kernel;
                        status.kernel_map =
                            next_build_kernel_map.empty()
                                ? next_build_kernel + ".map"
                                : next_build_kernel_map;
                        write_fake_map(
                            status.kernel_map,
                            next_kernel_map_text.empty()
                                ? default_kernel_map_text()
                                : next_kernel_map_text,
                            write_fake_maps);
                    }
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
    std::optional<krdbg::project::MultiTargetProject> project_open_multi;
    std::optional<krdbg::project::MultiTargetProject> opened_multi;
    krdbg::project::ProjectLocation opened_location;
    std::string last_open_project_target;
    int save_project_calls = 0;
    int save_project_as_calls = 0;
    int save_multi_project_calls = 0;
    int save_multi_project_as_calls = 0;
    int save_as_writes = 0;
    bool save_ok = true;
    std::string save_error;
    bool save_as_ok = true;
    std::string save_as_error;
    std::vector<krdbg::project::Project> saved_projects;
    std::vector<krdbg::project::MultiTargetProject> saved_multi_projects;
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
    std::string last_loaded_path;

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

    // --- Project workflow redesign (task-220) --------------------------------
    mutable std::map<std::string, krdbg::TargetCatalog> target_catalogs;
    bool target_catalog_ok = true;
    std::string target_catalog_error;
    mutable int target_catalog_calls = 0;
    bool target_locked_value = false;
    int choose_source_files_calls = 0;
    std::string choose_source_files_directory;
    std::string choose_source_file_directory;
    std::string choose_folder_directory;
    bool choose_source_files_ok = false;
    std::string choose_source_files_error;
    std::vector<std::string> chosen_source_files;
    int load_project_build_calls = 0;
    bool load_project_build_ok = true;
    std::string load_project_build_error;
    krdbg::ProjectBuildStatus last_load_build;
    std::string pending_legacy_file;
    std::vector<std::string> pending_legacy_choices;
    bool migrate_legacy_ok = true;
    std::string migrate_legacy_error;
    int migrate_legacy_calls = 0;
    int cancel_legacy_calls = 0;
    std::string last_migrated_file;
    std::string last_migrated_target;
    std::string next_map_path;
    std::string next_build_kernel;
    std::string next_build_kernel_map;
    std::string next_map_text;
    std::string next_kernel_map_text;
    bool write_fake_maps = true;

    // --- Home / recents (task-221) -------------------------------------------
    std::vector<krdbg::RecentEntry> recent_entries_list;
    const std::vector<krdbg::RecentEntry>& recent_entries() const override {
        return recent_entries_list;
    }
    int forget_recent_calls = 0;
    bool forget_recent_ok = true;
    std::string forget_recent_error;
    bool forget_recent(const std::string& path, const std::string& target,
                       std::string& error) override {
        ++forget_recent_calls;
        if (!forget_recent_ok) {
            error = forget_recent_error;
            return false;
        }
        const auto before = recent_entries_list.size();
        recent_entries_list.erase(
            std::remove_if(recent_entries_list.begin(), recent_entries_list.end(),
                           [&](const krdbg::RecentEntry& entry) {
                               return krdbg::same_recent_identity(
                                   entry.path, entry.target, path, target);
                           }),
            recent_entries_list.end());
        return recent_entries_list.size() != before;
    }
    int choose_recent_replacement_calls = 0;
    bool choose_recent_replacement_ok = true;
    bool choose_recent_replacement_cancel = false;
    std::string chosen_recent_replacement;
    std::string choose_recent_replacement_error;
    bool choose_recent_replacement(const krdbg::RecentEntry& entry,
                                   std::string& new_path,
                                   std::string& error) override {
        (void)entry;
        ++choose_recent_replacement_calls;
        if (choose_recent_replacement_cancel) {
            return false;
        }
        if (!choose_recent_replacement_ok) {
            error = choose_recent_replacement_error;
            return false;
        }
        new_path = chosen_recent_replacement;
        return true;
    }
    int relocate_recent_calls = 0;
    bool relocate_recent_ok = true;
    std::string relocate_recent_error;
    bool relocate_recent(const std::string& old_path, const std::string& target,
                         const std::string& new_path,
                         std::string& error) override {
        ++relocate_recent_calls;
        if (!relocate_recent_ok) {
            error = relocate_recent_error;
            return false;
        }
        for (krdbg::RecentEntry& entry : recent_entries_list) {
            if (krdbg::same_recent_identity(entry.path, entry.target, old_path,
                                            target)) {
                entry.path = new_path;
                return true;
            }
        }
        return false;
    }
    int load_recent_calls = 0;
    bool load_recent_ok = true;
    std::string load_recent_error;
    krdbg::RecentEntry last_recent_entry;
    std::function<void()> after_recent_load;
    bool load_recent(const krdbg::RecentEntry& entry,
                     std::string& error) override {
        ++load_recent_calls;
        last_recent_entry = entry;
        if (!load_recent_ok) {
            error = load_recent_error;
            return false;
        }
        if (after_recent_load) {
            after_recent_load();
        }
        return true;
    }
    int choose_open_file_calls = 0;
    bool choose_open_file_ok = true;
    bool choose_open_file_cancel = false;
    std::string chosen_open_file;
    std::string choose_open_file_error;
    bool choose_open_file(std::string& path, std::string& error) override {
        ++choose_open_file_calls;
        if (choose_open_file_cancel) {
            return false;
        }
        if (!choose_open_file_ok) {
            error = choose_open_file_error;
            return false;
        }
        path = chosen_open_file;
        return true;
    }
    int select_target_calls = 0;
    bool select_target_ok = true;
    std::string select_target_error;
    bool select_target(const std::string& target, std::string& error) override {
        ++select_target_calls;
        if (target_locked_value) {
            error = "this host has a fixed target";
            return false;
        }
        if (!select_target_ok) {
            error = select_target_error;
            return false;
        }
        active_target_value = target;
        return true;
    }
    // A successful `load_path` (source/image) can report a load through the
    // callback so a test can set the surface's ProgramInfo synchronously.
    bool load_path_ok = false;
    std::function<void()> after_load_path;
};

// Owns the session, host and surface in the order the surface needs. `loaded`
// selects the fake loaded state for the golden baseline. `has_display` adds the
// opt-in text terminal; it defaults off so every golden captured before the
// display existed keeps its hash.
class TestScene {
public:
    explicit TestScene(bool loaded, bool running = false,
                       bool kernel_supported = false, bool has_com = true,
                       bool has_video = true, bool has_display = false,
                       bool auto_continue = true,
                       std::optional<krdbg::DebugInfo> debug_info = std::nullopt,
                       std::uint64_t start_pc = 0)
        : host(kernel_supported) {
        // The scenes assert on interaction, so each tick advances the same small
        // slice they were written against; the application's default is larger.
        // The id is qualified like every aggregated setting.
        host.values.values["vm.time_slice"] = std::int64_t{10000};
        host.values.values["ui.auto_continue"] = auto_continue;
        host.values.origins["ui.auto_continue"] = krdbg::SettingOrigin::Default;
        auto target = std::make_unique<FakeTarget>(has_com, has_video, has_display);
        if (start_pc != 0) {
            target->set_pc(start_pc);
        }
        fake_target = target.get();
        session = std::make_unique<DebugSession>(
            std::move(target),
            std::optional<DebugInfo>{debug_info ? std::move(*debug_info)
                                                : make_fake_debug_info()},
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

// Test-only mutable view of the fake target's layout so a State-panel test can
// mark an existing register or flag read-only (RegisterDef.writable /
// FlagDef.writable). The target itself is non-const; its public accessor just
// returns a const view.
inline krdbg::TargetLayout& mutable_fake_layout(krdbg::FakeTarget& target) {
    return const_cast<krdbg::TargetLayout&>(target.layout(0));
}

} // namespace krdbg::test
