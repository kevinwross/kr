#include "krdbg/dap.h"
#include "krdbg/embed.h"
#include "krdbg/http.h"
#include "krdbg/project.h"
#include "krdbg/session.h"
#include "krdbg/surface.h"
#include "krdbg/version.h"
#include "krdbg/window.h"
#include "krdbg/window.h"
#include "krc/target/target.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(KRDBG_HAVE_KR32)
#include "kr32_adapter.h"
#endif
#if defined(KRDBG_HAVE_KR216)
#include "kr216_adapter.h"
#endif
#if defined(KRDBG_HAVE_KR232)
#include "kr232_adapter.h"
#endif

#include "fake_debug_info.h"
#include "fake_target.h"
#include "build_chain.h"
#include "catalog_build.h"
#include "project_builder.h"
#include "project_host.h"
#include "settings_host.h"
#include "settings_json.h"
#include "tool_settings.h"
#include "settings_validation.h"

#include <functional>

namespace {

std::string environment_value(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string result(value);
        std::free(value);
        return result;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
#endif
}

std::string generated_http_token() {
    std::random_device random;
    char buffer[33];
    std::uint64_t words[2] = {
        (static_cast<std::uint64_t>(random()) << 32) ^
            static_cast<std::uint64_t>(random()),
        (static_cast<std::uint64_t>(random()) << 32) ^
            static_cast<std::uint64_t>(random())};
    std::snprintf(buffer, sizeof(buffer), "%016llx%016llx",
                  static_cast<unsigned long long>(words[0]),
                  static_cast<unsigned long long>(words[1]));
    return buffer;
}

// The HTTP mode has no debugger surface: at most it shows the guest's text
// display and/or committed framebuffer in passive, output-only windows.
// Events are polled only to notice a close; input is never forwarded.
class HttpViewer {
public:
    explicit HttpViewer(krdbg::DebugSession& session) : session_(session) {}

    void tick() {
        show_text();
        show_video();
    }

private:
    static krdbg::Color display_color(std::uint32_t value) {
        return krdbg::Color{static_cast<std::uint8_t>((value >> 16) & 0xFF),
                            static_cast<std::uint8_t>((value >> 8) & 0xFF),
                            static_cast<std::uint8_t>(value & 0xFF), 255};
    }

    static std::string display_char(std::uint16_t code) {
        if (code < 0x20 || code == 0x7F) {
            return {};
        }
        if (code < 0x80) {
            return std::string(1, static_cast<char>(code));
        }
        std::string out;
        if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
        return out;
    }

    std::string title(const char* what) const {
        const std::string target = session_.layout().name.empty()
                                       ? std::string("KR")
                                       : session_.layout().name;
        return target + " - HTTP MODE ACTIVE - output only - " + what;
    }

    bool poll_quit(krdbg::platform::IWindow& window) {
        krdbg::platform::Event event;
        while (window.poll(event)) {
            if (event.kind == krdbg::platform::Event::Kind::Quit) {
                return true;
            }
        }
        return false;
    }

    void show_text() {
        if (text_closed_) {
            return;
        }
        krdbg::ITextDisplay* display = session_.text_display();
        if (display == nullptr) {
            return;
        }
        krdbg::TextDisplayView view;
        if (!display->frame(view) || view.rows <= 0 || view.cols <= 0) {
            return;
        }
        if (text_window_ && (view.rows != text_rows_ || view.cols != text_cols_)) {
            text_window_->destroy();
            text_window_.reset();
            text_canvas_.reset();
        }
        if (!text_window_) {
            text_cell_width_ =
                std::max(1, krdbg::Canvas::text_width("M", krdbg::FontRole::Mono, 1,
                                                      krdbg::FontScope::Display));
            text_cell_height_ =
                std::max(1, krdbg::Canvas::text_height(krdbg::FontRole::Mono,
                                                       krdbg::FontScope::Display));
            const int width = view.cols * text_cell_width_;
            const int height = view.rows * text_cell_height_;
            std::unique_ptr<krdbg::platform::IWindow> window =
                krdbg::platform::create_window();
            if (!window || !window->create(title("display"), width, height)) {
                return;
            }
            text_window_ = std::move(window);
            text_canvas_ = std::make_unique<krdbg::Canvas>(width, height);
            text_rows_ = view.rows;
            text_cols_ = view.cols;
        }
        if (poll_quit(*text_window_)) {
            text_window_->destroy();
            text_window_.reset();
            text_canvas_.reset();
            text_closed_ = true;
            return;
        }
        text_canvas_->clear(krdbg::Color{0, 0, 0, 255});
        for (int row = 0; row < view.rows; ++row) {
            for (int col = 0; col < view.cols; ++col) {
                const std::size_t index =
                    static_cast<std::size_t>(row) * static_cast<std::size_t>(view.cols) +
                    static_cast<std::size_t>(col);
                if (index >= view.cells.size()) {
                    continue;
                }
                const krdbg::TextCell& cell = view.cells[index];
                const krdbg::Rect rect{col * text_cell_width_, row * text_cell_height_,
                                       text_cell_width_, text_cell_height_};
                text_canvas_->fill(rect, display_color(cell.background));
                const std::string character = display_char(cell.code);
                if (!character.empty()) {
                    text_canvas_->text(rect.x, rect.y, character,
                                       display_color(cell.foreground),
                                       krdbg::FontRole::Mono, 1,
                                       krdbg::FontScope::Display, rect);
                }
            }
        }
        text_window_->present(*text_canvas_);
    }

    void show_video() {
        if (video_closed_) {
            return;
        }
        const krdbg::IVideoSource* video = session_.video();
        if (video == nullptr) {
            return;
        }
        krdbg::FramebufferView frame;
        if (!video->frame(frame) || frame.width <= 0 || frame.height <= 0) {
            return;
        }
        if (!video_window_) {
            std::unique_ptr<krdbg::platform::IVideoWindow> window =
                krdbg::platform::create_video_window();
            if (!window || !window->create(title("framebuffer"), frame.width,
                                           frame.height)) {
                return;
            }
            video_window_ = std::move(window);
        }
        krdbg::platform::Event event;
        while (video_window_->poll(event)) {
            if (event.kind == krdbg::platform::Event::Kind::Quit) {
                video_window_->destroy();
                video_window_.reset();
                video_closed_ = true;
                return;
            }
        }
        video_window_->present(frame, true);
    }

    krdbg::DebugSession& session_;
    std::unique_ptr<krdbg::platform::IWindow> text_window_;
    std::unique_ptr<krdbg::Canvas> text_canvas_;
    std::unique_ptr<krdbg::platform::IVideoWindow> video_window_;
    int text_rows_ = 0;
    int text_cols_ = 0;
    int text_cell_width_ = 1;
    int text_cell_height_ = 1;
    bool text_closed_ = false;
    bool video_closed_ = false;
};

// The linker GC setting for one project build target. It applies to the active
// target, whose section the user's settings edit names; building another target
// keeps that target's default (kr216 on, the rest off). An unset value lets the
// project builder apply the target default, and a user's false is the opt-out.
std::optional<bool> project_gc_sections_setting(const krdbg::SettingsSnapshot& live,
                                                const std::string& active_target,
                                                const std::string& target) {
    if (target != active_target) {
        return std::nullopt;
    }
    const auto found = live.values.find("ld.gc_sections");
    if (found != live.values.end()) {
        if (const auto* flag = std::get_if<bool>(&found->second)) {
            return *flag;
        }
    }
    return std::nullopt;
}

// True when `path` lies within `root`, used to add the open project root as a
// source root for an image loaded from its `.krdbg` build tree.
bool path_is_within(const std::string& root, const std::string& path) {
    if (root.empty() || path.empty()) {
        return false;
    }
    std::error_code code;
    const std::filesystem::path canonical_root =
        std::filesystem::weakly_canonical(root, code);
    if (code) {
        return false;
    }
    const std::filesystem::path canonical_path =
        std::filesystem::weakly_canonical(path, code);
    if (code) {
        return false;
    }
    const std::filesystem::path relative =
        std::filesystem::relative(canonical_path, canonical_root, code);
    if (code || relative.empty() || relative.is_absolute()) {
        return false;
    }
    const std::string generic = relative.generic_string();
    return generic != ".." && generic.rfind("../", 0) != 0;
}

// The lowest line address in `main`, or 0 when the image has no line for it.
// Only the adapter-enabled build calls this; the adapter-free presets still
// compile the demo and would otherwise warn about an unused static function.
[[maybe_unused]] std::uint64_t first_line_of_main(const krdbg::DebugInfo& info) {
    for (std::size_t index = 0; index < info.functions.size(); ++index) {
        if (info.functions[index].name != "main") {
            continue;
        }
        std::uint64_t first_line = 0;
        for (const krdbg::LineInfo& line : info.lines) {
            if (line.function == index &&
                (first_line == 0 || line.address < first_line)) {
                first_line = line.address;
            }
        }
        return first_line;
    }
    return 0;
}

std::string window_title(const std::string& target, const std::string& image) {
    std::string title = "krdbg";
    if (!target.empty()) {
        title += " " + target;
    }
    if (!image.empty()) {
        // The window manager and screenshot tooling identify the window by its
        // title, so use the loaded module's name rather than its full path.
        title += " " + std::filesystem::path(image).filename().string();
    }
    return title;
}

// The pure inputs for the settings-file resolver: the `--settings` override, the
// `KRDBG_SETTINGS` environment override, the explicitly configured workspace (the
// only workspace eligible for the user-file fallback) and the platform
// environment bases. The resolver itself lives in settings_json so its
// precedence and fallback are tested without a process environment.
krdbg::settings_json::SettingsPathInputs settings_path_inputs(
    const std::string& override_path, const std::string& workspace_root) {
    krdbg::settings_json::SettingsPathInputs inputs;
    inputs.override_path = override_path;
    inputs.environment_path = environment_value("KRDBG_SETTINGS");
    inputs.workspace_root = workspace_root;
#if defined(_WIN32)
    inputs.app_data = environment_value("APPDATA");
    inputs.local_app_data = environment_value("LOCALAPPDATA");
#else
    inputs.app_data = environment_value("XDG_CONFIG_HOME");
    inputs.local_app_data = environment_value("XDG_STATE_HOME");
#endif
    inputs.home = environment_value("HOME");
    return inputs;
}

// True when a settings document exists at `path`. A directory of that name is
// not a document, so it is left for the save path to report as unwritable.
bool settings_file_exists(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code code;
    const bool regular = std::filesystem::is_regular_file(path, code);
    return !code && regular;
}

// Parses one `--set id=value` assignment against the schema's type. The dialog
// would have produced the same typed value; this keeps the headless path honest.
bool parse_setting_value(const krdbg::SettingDescriptor& descriptor,
                         const std::string& text, krdbg::SettingValue& value,
                         std::string& error) {
    const auto parse_int = [&](std::int64_t& out) {
        char* end = nullptr;
        const long long parsed = std::strtoll(text.c_str(), &end, 0);
        if (end == text.c_str() || *end != '\0') {
            error = "expected an integer";
            return false;
        }
        out = static_cast<std::int64_t>(parsed);
        return true;
    };
    switch (descriptor.type) {
    case krdbg::SettingType::Bool:
        if (text == "true" || text == "1") {
            value = true;
            return true;
        }
        if (text == "false" || text == "0") {
            value = false;
            return true;
        }
        error = "expected true or false";
        return false;
    case krdbg::SettingType::Int: {
        std::int64_t parsed = 0;
        if (!parse_int(parsed)) {
            return false;
        }
        value = parsed;
        return true;
    }
    case krdbg::SettingType::Float: {
        char* end = nullptr;
        const double parsed = std::strtod(text.c_str(), &end);
        if (end == text.c_str() || *end != '\0') {
            error = "expected a number";
            return false;
        }
        value = parsed;
        return true;
    }
    case krdbg::SettingType::StringList: {
        std::vector<std::string> list;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t comma = text.find(',', start);
            const std::string item = text.substr(
                start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!item.empty()) {
                list.push_back(item);
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        value = std::move(list);
        return true;
    }
    case krdbg::SettingType::StringMap: {
        std::map<std::string, std::string> map;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t comma = text.find(',', start);
            const std::string item = text.substr(
                start, comma == std::string::npos ? std::string::npos : comma - start);
            const std::size_t equals = item.find('=');
            if (equals != std::string::npos && equals > 0) {
                map[item.substr(0, equals)] = item.substr(equals + 1);
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        value = std::move(map);
        return true;
    }
    case krdbg::SettingType::String:
    case krdbg::SettingType::Enum:
    case krdbg::SettingType::Path:
        value = text;
        return true;
    }
    error = "unsupported setting type";
    return false;
}

class DemoVmProvider final : public krdbg::ISettingsProvider {
public:
    std::string id() const override { return "vm"; }

    krdbg::SettingsSchema schema() const override {
        krdbg::SettingsSchema schema;
        schema.groups = {
            krdbg::SettingsGroup{"device", "Capabilities",
                                 "Guest-visible facts the target fixes", 15},
            krdbg::SettingsGroup{"run", "Run", "Execution limits", 20},
            krdbg::SettingsGroup{"environment", "Environment",
                                 "Guest environment", 30},
        };
        // Guest-visible capabilities. They are read-only: the target fixes them
        // in its own headers, so they are shown but never saved. 0/false/empty is
        // the conservative "this target does not report it" value; no hardware
        // number is invented here.
        const auto capability = [](std::string id, std::string label,
                                   krdbg::SettingType type,
                                   std::string default_json,
                                   std::string description,
                                   std::string unit = {}) {
            krdbg::SettingDescriptor setting;
            setting.id = std::move(id);
            setting.group = "device";
            setting.label = std::move(label);
            setting.description = std::move(description) +
                                  " Read-only target capability.";
            setting.type = type;
            setting.default_json = std::move(default_json);
            setting.unit = std::move(unit);
            setting.read_only = true;
            return setting;
        };
        schema.settings.push_back(capability(
            "console_input", "Console input", krdbg::SettingType::Bool, "false",
            "Whether the guest console accepts input at all."));
        schema.settings.push_back(capability(
            "console_queue", "Console input queue", krdbg::SettingType::Int, "0",
            "Depth of a bounded console input queue; 0 = no queue or not "
            "reported (see the console input capability).",
            "bytes"));
        schema.settings.push_back(capability(
            "console_rx_buffer_bytes", "Console RX buffer",
            krdbg::SettingType::Int, "0",
            "Serial-terminal receive buffer; 0 = not reported. A serial RX "
            "buffer is not a console input queue.",
            "bytes"));
        schema.settings.push_back(capability(
            "console_ports", "Console ports",
            krdbg::SettingType::String, "\"\"",
            "Guest-visible console register addresses; empty = not reported."));
        schema.settings.push_back(capability(
            "keyboard_fifo", "Keyboard FIFO", krdbg::SettingType::Int, "0",
            "Keyboard FIFO depth; 0 = not reported.", "keys"));
        schema.settings.push_back(capability(
            "framebuffer_aperture_mb", "Framebuffer aperture",
            krdbg::SettingType::Int, "0",
            "Guest-visible framebuffer aperture; 0 = not reported or no "
            "framebuffer.",
            "MiB"));
        schema.settings.push_back(capability(
            "framebuffer_default_mode", "Default video mode",
            krdbg::SettingType::String, "\"\"",
            "Guest-visible reset mode; empty = not reported or no framebuffer."));
        schema.settings.push_back(capability(
            "has_video", "Video device", krdbg::SettingType::Bool, "false",
            "Whether the target reports a video device."));
        schema.settings.push_back(capability(
            "terminal_scrollback", "Terminal scrollback",
            krdbg::SettingType::Int, "0",
            "Guest terminal scrollback; 0 = not reported.", "lines"));
        schema.settings.push_back(capability(
            "pointer_bits", "Pointer width", krdbg::SettingType::Int, "0",
            "Target address width; 0 = not reported.", "bits"));
        schema.settings.push_back(capability(
            "memory_kb", "Address space", krdbg::SettingType::Int, "0",
            "Guest-visible address space; 0 = not reported.", "KiB"));
        schema.settings.push_back(capability(
            "ram_kb", "Usable RAM", krdbg::SettingType::Int, "0",
            "Usable guest RAM inside the address space; 0 = not reported.",
            "KiB"));
        schema.settings.push_back(capability(
            "ram_mb", "RAM", krdbg::SettingType::Int, "0",
            "Guest RAM fixed by the target's memory map; 0 = not reported. A "
            "target with a fixed small RAM reports usable RAM in KiB instead.",
            "MiB"));
        schema.settings.push_back(capability(
            "framebuffer_default_stride", "Frame stride",
            krdbg::SettingType::Int, "0",
            "Bytes per scanline of the default frame; 0 = not reported.",
            "bytes"));
        schema.settings.push_back(capability(
            "framebuffer_pixel_format", "Frame pixel format",
            krdbg::SettingType::String, "\"\"",
            "Pixel format of the guest framebuffer; empty = not reported."));
        schema.settings.push_back(capability(
            "framebuffer_max_mode", "Maximum video mode",
            krdbg::SettingType::String, "\"\"",
            "Largest guest-visible video mode; empty = not reported."));
        schema.settings.push_back(capability(
            "terminal_size", "Terminal size", krdbg::SettingType::String, "\"\"",
            "Default guest terminal size, columns x rows; empty = not "
            "reported."));
        schema.settings.push_back(capability(
            "video_presentation", "Video presentation",
            krdbg::SettingType::String, "\"\"",
            "How the guest exposes frames; empty = not reported."));
        schema.settings.push_back(capability(
            "cycles_per_instruction", "Cycles per instruction",
            krdbg::SettingType::Int, "0",
            "Cycles charged per retired instruction; 0 = not reported.",
            "cycles"));
        schema.settings.push_back(capability(
            "device_set", "Device set", krdbg::SettingType::String, "\"\"",
            "Guest devices the target guarantees; empty = not reported."));
        krdbg::SettingDescriptor slice_setting;
        slice_setting.id = "time_slice";
        slice_setting.group = "run";
        slice_setting.label = "Time slice";
        slice_setting.description =
            "Instructions between screen updates while running.";
        slice_setting.type = krdbg::SettingType::Int;
        slice_setting.default_json = "100000";
        slice_setting.has_range = true;
        slice_setting.min = 1000;
        slice_setting.max = 100000000;
        slice_setting.step = 1000;
        slice_setting.unit = "instructions";
        schema.settings.push_back(slice_setting);
        // There is no guest environment: the retired vm.env setting was stored
        // but no consumer ever passed it anywhere. The build target is likewise
        // not a VM setting: the compiler owns the one `cc.target` selection, and
        // the loaded image target is authoritative over it.
        return schema;
    }

    krdbg::SettingsSnapshot values() const override {
        krdbg::SettingsSnapshot snapshot;
        snapshot.values["time_slice"] = time_slice;
        return snapshot;
    }

    krdbg::SettingsApplyResult apply(
        const krdbg::SettingsSnapshot& next) override {
        krdbg::SettingsApplyResult result;
        const krdbg::SettingsSchema current = schema();
        // Named references rather than a structured binding: Clang 14 rejects
        // capturing a structured binding in the lambda below.
        for (const auto& entry : next.values) {
            const std::string& id = entry.first;
            const krdbg::SettingValue& value = entry.second;
            if (id != "time_slice") {
                continue;
            }
            const auto found = std::find_if(
                current.settings.begin(), current.settings.end(),
                [&id](const krdbg::SettingDescriptor& candidate) {
                    return candidate.id == id;
                });
            if (found == current.settings.end()) {
                continue;
            }
            std::string error;
            if (!krdbg::settings_validation::validate(*found, value, error)) {
                result.ok = false;
                result.errors[id] = error;
                continue;
            }
            time_slice = std::get<std::int64_t>(value);
            result.reload_required = true;
        }
        return result;
    }

    std::int64_t time_slice = 100000;
};

class DemoHost final : public krdbg::IHostServices {
public:
    DemoHost() : aggregator_({&vm_, &ui_, &cc_, &ld_, &as_, &dbg_}) {}

    void set_load_directory(std::string directory) {
        load_directory_ = std::move(directory);
    }

    // --- Project workflow host state (docs/project-workflow-implementation.md)
    //
    // Recents are recorded only by the interactive window: run() enables writes
    // after the direct command-line load phase and leaves them off for headless,
    // DAP, golden and test runs. ProjectHost gates every mutation on this flag.
    void set_recent_writes_enabled(bool enabled) {
        projects_.set_recent_writes_enabled(enabled);
    }
    [[nodiscard]] bool recent_writes_enabled() const {
        return projects_.recent_writes_enabled();
    }

    // `<vm> dbg` debugs one machine: the host's target is fixed and a project,
    // source or image for another model is refused. krdbg_demo has the target
    // selector and leaves this false.
    void set_target_locked(bool locked) { target_locked_ = locked; }
    [[nodiscard]] bool target_locked() const override { return target_locked_; }
    void set_locked_target(std::string target) {
        locked_target_ = std::move(target);
    }
    [[nodiscard]] const std::string& locked_target() const {
        return locked_target_;
    }
    // An explicit `--target` on the command line (or a DAP launch target): a
    // project loaded during that phase must agree with it. Cleared once the
    // interactive session begins, so krdbg_demo can follow a later load.
    void set_startup_target(std::string target) {
        startup_target_ = std::move(target);
    }
    [[nodiscard]] const std::string& startup_target_value() const {
        return startup_target_;
    }
    // The target a project/source load must agree with, or empty when the
    // loaded document itself decides the machine.
    [[nodiscard]] std::string required_load_target() const {
        return !locked_target_.empty() ? locked_target_ : startup_target_;
    }
    [[nodiscard]] std::string target_conflict_message(
        const std::string& project_target) const {
        if (!locked_target_.empty()) {
            return "this debugger is locked to '" + locked_target_ +
                   "'; the project target is '" + project_target + "'";
        }
        return "--target '" + startup_target_ + "' conflicts with the project's "
               "target '" + project_target + "'";
    }

    // --- Target catalogs -----------------------------------------------------
    //
    // The catalog is read from the installed toolchain first (prefix
    // share/krc/targets, then the sysroot's ../targets) and falls back to the
    // checkout's source catalogs so a developer build and a released prefix
    // resolve the same data. The result (success or failure) is cached per
    // target; set_toolchain_prefix clears it.
    [[nodiscard]] std::string resolved_toolchain_prefix() const {
        std::string prefix = launch_toolchain_prefix_;
        if (prefix.empty()) {
            prefix = environment_value("KRDBG_KRC_PREFIX");
        }
        if (prefix.empty()) {
            prefix = krdbg::embed::default_toolchain_prefix();
        }
        return prefix;
    }

    [[nodiscard]] std::vector<std::string> target_catalog_candidates(
        const std::string& target) const {
        std::vector<std::string> paths;
        const auto add = [&paths](const std::string& path) {
            if (!path.empty() &&
                std::find(paths.begin(), paths.end(), path) == paths.end()) {
                paths.push_back(path);
            }
        };
        const std::string prefix = resolved_toolchain_prefix();
        if (!prefix.empty()) {
            add(krdbg::target_catalog_path_from_prefix(prefix, target));
            add(krdbg::target_catalog_path_from_sysroot(
                (std::filesystem::path(prefix) / "share" / "krc" / "sysroot")
                    .lexically_normal()
                    .generic_string(),
                target));
        }
        const std::string root = krdbg::embed::project_root();
        if (!root.empty()) {
            add((std::filesystem::path(root) / "krc" / "targets" / target /
                 "catalog.json")
                    .lexically_normal()
                    .generic_string());
            add((std::filesystem::path(root) / "share" / "krc" / "targets" /
                 target / "catalog.json")
                    .lexically_normal()
                    .generic_string());
        }
        return paths;
    }

    // The resolved catalog (or its error) per target, with the content
    // signature of every layer document the result came from. A changed
    // signature reloads the layered catalog and bumps catalog_generation().
    struct CatalogCacheEntry {
        std::string signature;
        std::optional<krdbg::TargetCatalog> catalog;
        std::string error;
    };

    // Directory containing the active user settings document. Its
    // `targets/<id>/overlay.json` is the user catalog overlay layer; empty when
    // no settings location exists.
    [[nodiscard]] std::string user_config_directory() const {
        if (settings_path_.empty()) {
            return {};
        }
        const std::filesystem::path parent =
            std::filesystem::path(settings_path_).parent_path();
        return parent.empty()
                   ? std::string{}
                   : parent.lexically_normal().generic_string();
    }

    // Root whose `.krdbg/targets/<id>/overlay.json` applies to a catalog
    // lookup: an explicit pre-adoption root, else the open project's root.
    [[nodiscard]] std::string catalog_project_root() const {
        if (!catalog_project_root_override_.empty()) {
            return catalog_project_root_override_;
        }
        return opened_location_.root;
    }

    // A temporary catalog project-root context for validating a project that
    // has not been adopted yet (open, legacy migration, Save As, CLI project).
    struct CatalogProjectRootScope {
        DemoHost& host;
        std::string previous;
        CatalogProjectRootScope(DemoHost& owner, std::string root)
            : host(owner),
              previous(std::move(owner.catalog_project_root_override_)) {
            host.catalog_project_root_override_ = std::move(root);
        }
        ~CatalogProjectRootScope() {
            host.catalog_project_root_override_ = std::move(previous);
        }
        CatalogProjectRootScope(const CatalogProjectRootScope&) = delete;
        CatalogProjectRootScope& operator=(const CatalogProjectRootScope&) =
            delete;
    };
    void set_catalog_project_root_override(std::string root) {
        catalog_project_root_override_ = std::move(root);
    }

    // Clears the catalog cache and tells the surface its per-target catalog
    // cache is stale (project root, settings location or toolchain changed).
    void invalidate_catalog_cache() const {
        catalog_cache_.clear();
        ++catalog_generation_;
    }

    [[nodiscard]] std::uint64_t catalog_generation() const override {
        return catalog_generation_;
    }

    bool target_catalog(const std::string& target, krdbg::TargetCatalog& catalog,
                        std::string& error) const override {
        if (!krdbg::project::is_target_id(target)) {
            error = "unknown target '" + target + "' (expected " +
                    krdbg::project::target_ids_text() + ")";
            return false;
        }
        krdbg::TargetCatalogOverlayLayer user_layer;
        const std::string user_directory = user_config_directory();
        if (!user_directory.empty()) {
            user_layer =
                krdbg::target_catalog_user_overlay_layer(user_directory, target);
        }
        krdbg::TargetCatalogOverlayLayer project_layer;
        const std::string project_root = catalog_project_root();
        if (!project_root.empty()) {
            project_layer =
                krdbg::target_catalog_project_overlay_layer(project_root,
                                                           target);
        }
        // With workspace user settings (<root>/.krdbg/user-settings.json) the
        // user and project overlay documents are the same file; load it once
        // as the project layer so its assets resolve against the project root.
        if (!user_layer.file.empty() && !project_layer.file.empty() &&
            std::filesystem::path(user_layer.file).lexically_normal() ==
                std::filesystem::path(project_layer.file).lexically_normal()) {
            user_layer = krdbg::TargetCatalogOverlayLayer{};
        }
        const std::vector<std::string> candidates =
            target_catalog_candidates(target);
        std::string base_path;
        std::string expected = candidates.empty() ? std::string{}
                                                  : candidates.front();
        for (const std::string& path : candidates) {
            std::error_code code;
            if (base_path.empty() &&
                std::filesystem::is_regular_file(path, code) && !code) {
                base_path = path;
                expected = path;
            }
        }
        const std::string signature =
            krdbg::host::catalog_build::catalog_layer_signature(
                candidates, user_layer, project_layer);

        if (const auto cached = catalog_cache_.find(target);
            cached != catalog_cache_.end() &&
            cached->second.signature == signature) {
            if (cached->second.catalog.has_value()) {
                catalog = *cached->second.catalog;
                return true;
            }
            error = cached->second.error;
            return false;
        }

        if (base_path.empty()) {
            error = "no " + target + " target catalog was found" +
                    (expected.empty() ? std::string{}
                                      : " (expected " + expected + ")") +
                    "; install the toolchain target catalogs under "
                    "share/krc/targets";
            catalog_cache_[target] =
                CatalogCacheEntry{signature, std::nullopt, error};
            ++catalog_generation_;
            return false;
        }

        krdbg::TargetCatalogLayerPaths layers;
        layers.toolchain = base_path;
        layers.user = user_layer;
        layers.project = project_layer;
        const krdbg::TargetCatalogLayeredLoadResult loaded =
            krdbg::load_target_catalog_layers(layers);
        if (loaded.ok) {
            catalog_cache_[target] =
                CatalogCacheEntry{signature, loaded.catalog, {}};
            ++catalog_generation_;
            catalog = loaded.catalog;
            return true;
        }
        std::string message =
            "cannot load the " + target + " target catalog: ";
        bool first = true;
        for (const krdbg::TargetCatalogDiagnostic& diagnostic :
             loaded.diagnostics.items) {
            if (diagnostic.severity != krdbg::TargetCatalogSeverity::Error) {
                continue;
            }
            if (!first) {
                message += "; ";
            }
            first = false;
            message += krdbg::format_catalog_diagnostic(diagnostic);
        }
        if (first) {
            message += base_path;
        }
        error = message;
        catalog_cache_[target] =
            CatalogCacheEntry{signature, std::nullopt, message};
        ++catalog_generation_;
        return false;
    }

    // --- Recents -------------------------------------------------------------
    //
    // The recents virtuals are defined by the home/recents UI task; these public
    // methods carry the host side now and are marked `override` when the
    // IHostServices declarations land.
    [[nodiscard]] const std::vector<krdbg::RecentEntry>& recent_entries() const override {
        return projects_.recent_entries();
    }
    [[nodiscard]] std::vector<krdbg::RecentEntry> recent_entries_for(
        const std::string& target) const {
        return projects_.recent_entries_for(target);
    }
    [[nodiscard]] bool newest_compatible(const std::string& target,
                                         krdbg::RecentEntry& entry) const {
        const krdbg::RecentEntry* found = projects_.newest_compatible(target);
        if (found == nullptr) {
            return false;
        }
        entry = *found;
        return true;
    }
    // Persists the history into the user document and the settings file. A
    // write failure is reported to the caller; the in-memory history keeps the
    // change so the session stays coherent.
    bool persist_recents(std::string& error) {
        if (!projects_.recent_writes_enabled()) {
            return true;
        }
        projects_.store(user_document_);
        return save_user_document(error);
    }
    // Records one interactive recents entry non-fatally: a settings file that
    // cannot be written is shown but never fails the action that triggered it.
    void note_recent(krdbg::RecentEntryKind kind, const std::string& path,
                     const std::string& target) {
        if (!projects_.recent_writes_enabled() || path.empty()) {
            return;
        }
        std::string error;
        if (!projects_.record_recent(kind, path, target, &error)) {
            show_error("recents: " + error);
            return;
        }
        if (!persist_recents(error)) {
            show_error("recents: " + error);
        }
    }
    bool record_recent(krdbg::RecentEntryKind kind, const std::string& path,
                       const std::string& target, std::string& error) {
        if (!projects_.recent_writes_enabled()) {
            error = "recent history is read-only in this host";
            return false;
        }
        if (!projects_.record_recent(kind, path, target, &error)) {
            return false;
        }
        return persist_recents(error);
    }
    bool forget_recent(const std::string& path, const std::string& target,
                       std::string& error) override {
        if (!projects_.recent_writes_enabled()) {
            error = "recent history is read-only in this host";
            return false;
        }
        if (!projects_.forget_recent(path, target, &error)) {
            return false;
        }
        return persist_recents(error);
    }
    bool relocate_recent(const std::string& old_path, const std::string& target,
                         const std::string& new_path, std::string& error) override {
        if (!projects_.recent_writes_enabled()) {
            error = "recent history is read-only in this host";
            return false;
        }
        if (!projects_.relocate_recent(old_path, target, new_path, &error)) {
            return false;
        }
        return persist_recents(error);
    }

    // --- Home / recents actions (task-221) -----------------------------------
    // Locate…: choose a replacement for a missing recent row. The surface then
    // calls relocate_recent() with the old path + target, which validates the
    // replacement's extension/target. A cancelled picker is false with an empty
    // error; no picker available is a named failure.
    bool choose_recent_replacement(const krdbg::RecentEntry& entry,
                                   std::string& new_path,
                                   std::string& error) override {
        error.clear();
        std::string start = project_directory_;
        if (!entry.path.empty()) {
            const std::filesystem::path parent =
                std::filesystem::path(entry.path).parent_path();
            std::error_code code;
            if (!parent.empty() &&
                std::filesystem::is_directory(parent, code) && !code) {
                start = parent.generic_string();
            }
        }
        const std::string target =
            entry.target.empty() ? active_target_ : entry.target;
        std::string chosen;
        if (!krdbg::platform::open_file_dialog(chosen, start, target)) {
            if (!krdbg::platform::has_file_picker()) {
                error = "no file picker in this host to locate the recent entry";
            }
            return false;
        }
        new_path = std::move(chosen);
        return true;
    }

    // Continue / a recent row's primary action: a project builds and debugs for
    // its own target, a source builds for its recorded target, an image loads.
    // The load is the same load_any() path as LOAD/--load, so a pending legacy
    // migration or external-build trust is recorded exactly as there (the
    // surface checks those before treating the false return as a failure) and a
    // failure leaves the current program in place.
    bool load_recent(const krdbg::RecentEntry& entry, std::string& error) override {
        error.clear();
        if (!load_callback) {
            error = "this host has no load path";
            return false;
        }
        if (entry.path.empty()) {
            error = "the recent entry has no path";
            return false;
        }
        const std::filesystem::path parent =
            std::filesystem::path(entry.path).parent_path();
        std::error_code code;
        const bool have_parent =
            !parent.empty() && std::filesystem::is_directory(parent, code) &&
            !code;
        if (entry.kind == krdbg::RecentEntryKind::Project) {
            const std::string saved_hint = load_target_hint_;
            load_target_hint_ = entry.target;
            const bool loaded = load_callback(entry.path, error);
            load_target_hint_ = saved_hint;
            return loaded;
        }
        if (entry.kind == krdbg::RecentEntryKind::Source) {
            if (entry.target.empty()) {
                error = "the recent source has no recorded target";
                return false;
            }
            if (!krdbg::project::is_target_id(entry.target)) {
                error = "the recent source's target '" + entry.target +
                        "' is not supported";
                return false;
            }
            if (target_locked_ && !locked_target_.empty() &&
                entry.target != locked_target_) {
                error = "this debugger is locked to '" + locked_target_ +
                        "'; the recent source was built for '" + entry.target +
                        "'";
                return false;
            }
            // The source's folder is the natural source root for a source that
            // is not inside an open project.
            if (have_parent && opened_location_.root.empty()) {
                project_directory_ = parent.generic_string();
            }
            if (have_parent) {
                load_directory_ = parent.generic_string();
            }
            // Build for the recorded target even when the demo's selector or the
            // last-used setting currently names another model.
            const std::string saved_hint = load_target_hint_;
            load_target_hint_ = entry.target;
            const bool loaded = load_callback(entry.path, error);
            load_target_hint_ = saved_hint;
            return loaded;
        }
        // Image: its extension (validated when the entry was recorded) selects
        // the target; a locked host refuses another model inside load_image_as.
        if (target_locked_ && !locked_target_.empty() &&
            !entry.target.empty() && entry.target != locked_target_) {
            error = "this debugger is locked to '" + locked_target_ +
                    "'; the recent image belongs to '" + entry.target + "'";
            return false;
        }
        if (have_parent) {
            load_directory_ = parent.generic_string();
        }
        return load_callback(entry.path, error);
    }

    // Unified Open File: the picker only; the surface classifies the chosen path
    // (project -> open_project/editor, else load_path/debugger). Cancellation is
    // false with an empty error.
    bool choose_open_file(std::string& path, std::string& error) override {
        error.clear();
        std::string chosen;
        if (!krdbg::platform::open_file_dialog(chosen, load_directory_,
                                                active_target_)) {
            if (!krdbg::platform::has_file_picker()) {
                error = "no file picker in this host";
            }
            return false;
        }
        path = std::move(chosen);
        return true;
    }

    // Home target selector (krdbg_demo only): make `target` the model for source
    // builds, examples and new projects. A target-locked VM host never changes
    // its machine. The project document's target stays authoritative for a
    // project load.
    bool select_target(const std::string& target, std::string& error) override {
        error.clear();
        if (!krdbg::project::is_target_id(target)) {
            error = "unknown target '" + target + "' (expected " +
                    krdbg::project::target_ids_text() + ")";
            return false;
        }
        if (target_locked_ && !locked_target_.empty() &&
            target != locked_target_) {
            error = "this debugger is locked to '" + locked_target_ + "'";
            return false;
        }
        const std::string seed = !opened_location_.root.empty()
                                     ? opened_location_.root
                                     : project_directory_;
        // Remember the selector as the last-used target (shared cc.target), then
        // switch the active target and re-resolve the settings layers for it.
        user_document_.shared.values["cc.target"] = target;
        user_document_.shared.origins["cc.target"] =
            krdbg::SettingOrigin::User;
        if (!activate_target(target, seed, error)) {
            return false;
        }
        if (projects_.recent_writes_enabled()) {
            std::string save_error;
            if (!save_user_document(save_error)) {
                show_error("settings: " + save_error);
            }
        }
        return true;
    }

    // --- Legacy v1 project migration (docs §5.2) -----------------------------
    //
    // A `.krproj` is read-only legacy data. An interactive OPEN/LOAD stops here
    // with the file and its target choices pending; the surface draws the
    // migration prompt and calls migrate_legacy_project() with the chosen
    // target. Nothing is written until that confirmation. A direct CLI
    // `--project` of a v1 file is a usage error (no automatic conversion).
    struct PendingLegacy {
        std::string file;
        std::vector<std::string> choices;
    };

    void set_pending_legacy(std::string file,
                            std::vector<std::string> choices) {
        pending_legacy_ = PendingLegacy{std::move(file), std::move(choices)};
    }
    bool pending_legacy_migration(
        std::string& file, std::vector<std::string>& target_choices) const override {
        if (!pending_legacy_.has_value()) {
            return false;
        }
        file = pending_legacy_->file;
        target_choices = pending_legacy_->choices;
        return true;
    }
    void cancel_legacy_migration() override { pending_legacy_.reset(); }
    static std::string legacy_choices_text(
        const std::vector<std::string>& choices) {
        std::string text;
        for (const std::string& choice : choices) {
            if (!text.empty()) {
                text += ", ";
            }
            text += choice;
        }
        return text.empty() ? std::string("none") : text;
    }
    static std::string describe_legacy_error(const std::string& file,
                                             const std::vector<std::string>& choices) {
        return "'" + file + "' is a legacy v1 .krproj; it must be converted to a "
               "single-target project (choose one target: " +
               legacy_choices_text(choices) + ")";
    }
    // Records the pending migration for a read-only v1 document. A target-locked
    // VM host only offers its own machine and refuses a legacy document that
    // cannot be converted to it (no fallback target). Returns false with `error`
    // when no conversion is possible in this host; the caller then reports the
    // error without a pending prompt.
    bool begin_legacy_migration(
        const std::string& file, const krdbg::project::v1::Project& legacy,
        std::string& error) {
        const std::vector<std::string> all =
            krdbg::project::legacy_target_choices(legacy);
        std::vector<std::string> choices = all;
        if (target_locked_ && !locked_target_.empty()) {
            choices.clear();
            for (const std::string& candidate : all) {
                if (candidate == locked_target_) {
                    choices.push_back(candidate);
                }
            }
            if (choices.empty()) {
                error = "the legacy project does not enable this debugger's "
                        "target '" + locked_target_ + "' (choices: " +
                        legacy_choices_text(all) + ")";
                return false;
            }
        }
        set_pending_legacy(file, choices);
        error = describe_legacy_error(file, choices);
        return true;
    }
    bool migrate_legacy_project(const std::string& file, const std::string& target,
                                std::string& error) override;

    // Exposes an opened v2 project as the active editor model. `record` is true
    // for interactive opens (the project kind recents entry is promoted).
    void adopt_project(const krdbg::project::Project& project,
                       const krdbg::project::ProjectLocation& location,
                       bool record) {
        opened_project_ = project;
        opened_multi_.reset();
        opened_location_ = location;
        project_directory_ = location.root;
        load_directory_ = location.root;
        invalidate_catalog_cache();
        if (record) {
            note_recent(krdbg::RecentEntryKind::Project, location.file,
                        project.target);
        }
    }
    // Adopts a version-3 document: the resolved profile is the exposed
    // single-target view and the whole document is kept for the editor.
    void adopt_multi_project(const krdbg::project::MultiTargetProject& multi,
                             const krdbg::project::Project& project,
                             const krdbg::project::ProjectLocation& location,
                             bool record) {
        opened_project_ = project;
        opened_multi_ = multi;
        opened_location_ = location;
        project_directory_ = location.root;
        load_directory_ = location.root;
        invalidate_catalog_cache();
        if (record) {
            note_recent(krdbg::RecentEntryKind::Project, location.file,
                        project.target);
        }
    }

    // --- Project manager host actions (docs/project-manager-plan.md §5.1) -----
    // Phase 2B's startup chooser calls these through IHostServices: OPEN PROJECT
    // is the project-file picker (open_project_file_dialog) + open_project(),
    // NEW PROJECT is choose_new_project_folder(), the PROJECTS list is
    // recent_projects(), and a successful open leaves the model in
    // opened_project() for the surface to build/load. The platform picker stays
    // in the host, and the history lives in the user settings document (not the
    // project file).
    //
    // A false return from one of the "choose" actions with an empty `error` is a
    // cancellation, not a failure: nothing changed.
    void set_project_directory(std::string directory) {
        project_directory_ = std::move(directory);
    }

    const std::string& project_directory() const { return project_directory_; }

    bool open_project_dialog(std::string& error) override {
        // OPEN PROJECT selects an existing project *file* (the project picker's
        // default row follows the active target, with Legacy projects as its
        // own row), starting at the project directory. A cancelled or
        // unavailable picker is a refusal: false with an empty error. The
        // chosen file goes straight to open_project(), which discovers the
        // root from it and validates the document; the folder picker is only
        // for NEW PROJECT and the editor's folder actions.
        error.clear();
        std::string file;
        if (!krdbg::platform::open_project_file_dialog(
                file, project_directory_, active_target_)) {
            return false;
        }
        return open_project(file, error);
    }

    // OPEN PROJECT: discovery, full validation against the selected target's
    // installed catalog, and the recents update. The project's target (or the
    // chosen v3 profile) becomes the active target; this action does not build
    // or load an image. A legacy v1 document is never converted implicitly: it
    // leaves the migration prompt pending and reports why nothing opened yet.
    // `explicit_target` is a profile request (a recents row's target); empty
    // uses the locked target when there is one, else the active profile.
    bool open_project_with_target(const std::string& folder_or_file,
                                  const std::string& explicit_target,
                                  std::string& error) {
        error.clear();
        pending_legacy_.reset();
        const krdbg::project::DiscoveryResult discovered =
            krdbg::project::discover_project(folder_or_file);
        if (!discovered.ok) {
            error = krdbg::project::first_project_error(discovered.diagnostics);
            if (error.empty()) {
                error = "not a project folder";
            }
            return false;
        }
        if (discovered.legacy) {
            const krdbg::project::LoadResult legacy =
                krdbg::project::load_project(discovered.location.file, nullptr);
            if (!legacy.ok || !legacy.legacy) {
                error = krdbg::project::first_project_error(legacy.diagnostics);
                if (error.empty()) {
                    error = "cannot read legacy project " +
                            discovered.location.file;
                }
                return false;
            }
            begin_legacy_migration(discovered.location.file,
                                   legacy.legacy_project, error);
            return false;
        }
        // Read once without the catalog to learn the target/profile, then load
        // again with that target's catalog so selections, optimization and
        // defaults are fully validated before the project is adopted.
        const krdbg::project::LoadResult structural =
            krdbg::project::load_project(discovered.location.file, nullptr);
        std::string target;
        if (structural.multi_target) {
            const std::string required = explicit_target.empty()
                                             ? required_load_target()
                                             : explicit_target;
            const std::string preferred =
                explicit_target.empty() ? active_target_ : std::string{};
            std::string choice_error;
            target = krdbg::project::choose_target_profile(
                structural.multi_project, required, preferred, &choice_error);
            if (target.empty()) {
                error = choice_error.empty()
                            ? "the multi-target project has no selectable target"
                            : choice_error;
                return false;
            }
        } else if (!structural.ok) {
            error = krdbg::project::first_project_error(
                structural.diagnostics);
            if (error.empty()) {
                error = "cannot load project " + discovered.location.file;
            }
            return false;
        } else {
            target = structural.project.target;
        }
        const CatalogProjectRootScope catalog_root_scope(
            *this, discovered.location.root);
        krdbg::TargetCatalog catalog;
        std::string catalog_error;
        if (!target_catalog(target, catalog,
                            catalog_error)) {
            error = catalog_error;
            return false;
        }
        if (target_locked_ && !locked_target_.empty() &&
            target != locked_target_) {
            error = target_conflict_message(target);
            return false;
        }
        const krdbg::project::LoadResult loaded =
            krdbg::project::load_project(discovered.location.file, &catalog,
                                         target);
        if (!loaded.ok) {
            error = krdbg::project::first_project_error(loaded.diagnostics);
            if (error.empty()) {
                error = "cannot load project " + discovered.location.file;
            }
            return false;
        }
        if (loaded.multi_target) {
            adopt_multi_project(loaded.multi_project, loaded.project,
                                loaded.location, true);
        } else {
            adopt_project(loaded.project, loaded.location, true);
        }
        std::string activate_error;
        if (!activate_target(loaded.project.target, loaded.location.root,
                             activate_error)) {
            show_error("settings: " + activate_error);
        }
        return true;
    }
    bool open_project(const std::string& folder_or_file,
                      std::string& error) override {
        return open_project_with_target(folder_or_file, {}, error);
    }
    bool open_project(const std::string& folder_or_file,
                      const std::string& target,
                      std::string& error) override {
        return open_project_with_target(folder_or_file, target, error);
    }

    const std::optional<krdbg::project::Project>& opened_project() const {
        return opened_project_;
    }
    const krdbg::project::ProjectLocation& opened_project_location() const {
        return opened_location_;
    }

    // NEW PROJECT: choose the wizard's folder. A folder that already holds a
    // project is an error naming the document (the wizard offers to open it
    // instead), not a new-project root.
    bool choose_new_project_folder(std::string& folder, std::string& error) override {
        std::string chosen;
        if (!krdbg::platform::open_folder_dialog(chosen, project_directory_)) {
            return false;
        }
        const krdbg::project::NewProjectFolderResult validated =
            krdbg::project::validate_new_project_folder(chosen);
        if (!validated.ok) {
            error = krdbg::project::first_project_error(validated.diagnostics);
            if (error.empty()) {
                error = "not a usable project folder";
            }
            return false;
        }
        new_project_root_ = validated.root;
        project_directory_ = validated.root;
        folder = validated.root;
        return true;
    }

    const std::string& new_project_root() const { return new_project_root_; }

    // Called by the New Project wizard after it writes the v2 document: the new
    // project becomes a recents entry (project kind, path + target) and is
    // persisted. With recents writes off (headless/DAP/test) this only updates
    // the picker directory and reports success.
    bool remember_project_root(const std::string& root, std::string& error) override {
        error.clear();
        const std::string canonical =
            krdbg::project::canonical_project_root(root);
        if (canonical.empty()) {
            error = "\"" + root + "\" is not an existing folder";
            return false;
        }
        project_directory_ = canonical;
        if (!projects_.recent_writes_enabled()) {
            return true;
        }
        if (!projects_.record(root)) {
            error = "\"" + root + "\" is not an existing folder";
            return false;
        }
        return persist_recents(error);
    }

    std::vector<krdbg::project::RecentProjectEntry> recent_projects() const {
        return projects_.recent_projects();
    }

    const std::vector<std::string>& recent_project_roots() const override {
        recent_roots_cache_ = projects_.recent_roots();
        return recent_roots_cache_;
    }

    bool forget_recent_project(const std::string& root, std::string& error) {
        if (!projects_.recent_writes_enabled()) {
            error = "recent history is read-only in this host";
            return false;
        }
        if (!projects_.forget(root)) {
            error = "\"" + root + "\" is not in the recent project list";
            return false;
        }
        return persist_recents(error);
    }

    // --- Project manager editor actions (docs/project-manager-plan.md §5.3) --
    // The surface owns the editor's draft, tabs and validation. These are the
    // steps that need a display or the build engine: the project model it edits,
    // the save writer, the pickers and the native build/clean.

    // The project a `--project` run opened. OPEN PROJECT and the PROJECTS rows
    // set this too, through open_project()/open_project_as() below.
    void set_open_project(const krdbg::project::Project& project,
                          const krdbg::project::ProjectLocation& location,
                          const krdbg::project::MultiTargetProject* multi = nullptr) {
        opened_project_ = project;
        opened_location_ = location;
        if (multi != nullptr) {
            opened_multi_ = *multi;
        } else {
            opened_multi_.reset();
        }
        invalidate_catalog_cache();
    }

    const krdbg::project::Project* open_project() const override {
        return opened_project_.has_value() ? &*opened_project_ : nullptr;
    }
    const krdbg::project::MultiTargetProject* open_multi_project() const override {
        return opened_multi_.has_value() ? &*opened_multi_ : nullptr;
    }
    krdbg::project::ProjectLocation open_project_location() const override {
        return opened_location_;
    }

    // Save writes the draft at its current file through the shared writer,
    // validated against the project target's catalog. A successful save is an
    // edit of the project and promotes its recents entry (path + target).
    bool save_project(const krdbg::project::Project& project,
                      const krdbg::project::ProjectLocation& location,
                      krdbg::project::Diagnostics& diagnostics,
                      std::string& error) override {
        error.clear();
        const CatalogProjectRootScope catalog_root_scope(*this, location.root);
        krdbg::TargetCatalog catalog;
        std::string catalog_error;
        if (!target_catalog(project.target, catalog, catalog_error)) {
            error = catalog_error;
            return false;
        }
        krdbg::project::ProjectLocation target_location = location;
        if (target_location.file.empty()) {
            target_location.file =
                krdbg::project::resolve_project_file(project, target_location.root);
        }
        if (target_location.file.empty() ||
            !krdbg::project::save_project_file(target_location.file, project,
                                               catalog, diagnostics)) {
            error = krdbg::project::first_project_error(diagnostics);
            if (error.empty()) {
                error = "cannot write the project file";
            }
            return false;
        }
        opened_project_ = project;
        opened_location_ = target_location;
        project_directory_ = target_location.root;
        load_directory_ = target_location.root;
        invalidate_catalog_cache();
        note_recent(krdbg::RecentEntryKind::Project, target_location.file,
                    project.target);
        return true;
    }

    // Save As writes the (already retargeted) draft into the picked folder as
    // `<root>/<name>.<target>proj`, validates it against the target catalog and
    // makes it the open project: the new root becomes the debug source root and
    // the project recents entry moves to the new document. A source that would
    // escape the new root is refused with its field; nothing is written then.
    bool save_project_as(const krdbg::project::Project& project,
                         const std::string& new_root,
                         krdbg::project::ProjectLocation& location,
                         krdbg::project::Diagnostics& diagnostics,
                         std::string& error) override {
        error.clear();
        const std::string root =
            krdbg::project::canonical_project_root(new_root);
        std::error_code code;
        if (root.empty() ||
            !std::filesystem::is_directory(std::filesystem::path(root), code) ||
            code) {
            error = "\"" + new_root + "\" is not an existing project folder";
            return false;
        }
        const CatalogProjectRootScope catalog_root_scope(*this, root);
        krdbg::TargetCatalog catalog;
        std::string catalog_error;
        if (!target_catalog(project.target, catalog, catalog_error)) {
            error = catalog_error;
            return false;
        }
        if (target_locked_ && !locked_target_.empty() &&
            project.target != locked_target_) {
            error = target_conflict_message(project.target);
            return false;
        }
        location.root = root;
        location.file =
            krdbg::project::resolve_project_file(project, root);
        if (location.file.empty() ||
            !krdbg::project::save_project_file(location.file, project,
                                               catalog, diagnostics)) {
            error = krdbg::project::first_project_error(diagnostics);
            if (error.empty()) {
                error = "cannot write the project file";
            }
            return false;
        }
        opened_project_ = project;
        opened_location_ = location;
        project_directory_ = root;
        load_directory_ = root;
        invalidate_catalog_cache();
        note_recent(krdbg::RecentEntryKind::Project, location.file,
                    project.target);
        // Save As may have retargeted the draft: the written document's target is
        // now authoritative, so the active target and its settings section
        // follow it.
        std::string activate_error;
        if (!activate_target(project.target, root, activate_error)) {
            show_error("settings: " + activate_error);
        }
        return true;
    }

    // Resolves the installed/overlay catalogs for every profiled target of a v3
    // document. Missing catalogs are skipped: the writer then validates that
    // profile structurally only.
    void resolve_project_catalogs(
        const krdbg::project::MultiTargetProject& project,
        std::map<std::string, krdbg::TargetCatalog>& owned,
        krdbg::project::TargetCatalogMap& catalogs) const {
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
    }

    // Version-3 Save: the surface synced the resolved draft into the whole
    // document. Write it as `.krproj` with every profiled target's catalog
    // (catalog defaults + selection validation), then adopt the active profile.
    bool save_multi_project(const krdbg::project::MultiTargetProject& project,
                            const std::string& target,
                            const krdbg::project::ProjectLocation& location,
                            krdbg::project::Diagnostics& diagnostics,
                            std::string& error) override {
        error.clear();
        const CatalogProjectRootScope catalog_root_scope(*this, location.root);
        std::map<std::string, krdbg::TargetCatalog> owned;
        krdbg::project::TargetCatalogMap catalogs;
        resolve_project_catalogs(project, owned, catalogs);
        krdbg::project::ProjectLocation target_location = location;
        if (target_location.file.empty()) {
            target_location.file = krdbg::project::resolve_project_file(
                project, target_location.root);
        }
        if (target_location.file.empty() ||
            !krdbg::project::save_multi_target_project_file(
                target_location.file, project, catalogs, diagnostics)) {
            error = krdbg::project::first_project_error(diagnostics);
            if (error.empty()) {
                error = "cannot write the project file";
            }
            return false;
        }
        const krdbg::project::TargetResolutionResult resolved =
            krdbg::project::resolve_target_project(project, target);
        if (!resolved.ok) {
            error = krdbg::project::first_project_error(resolved.diagnostics);
            return false;
        }
        opened_project_ = resolved.project;
        opened_multi_ = project;
        opened_location_ = target_location;
        project_directory_ = target_location.root;
        load_directory_ = target_location.root;
        invalidate_catalog_cache();
        note_recent(krdbg::RecentEntryKind::Project, target_location.file,
                    target);
        return true;
    }

    bool save_multi_project_as(const krdbg::project::MultiTargetProject& project,
                               const std::string& target,
                               const std::string& new_root,
                               krdbg::project::ProjectLocation& location,
                               krdbg::project::Diagnostics& diagnostics,
                               std::string& error) override {
        error.clear();
        const std::string root =
            krdbg::project::canonical_project_root(new_root);
        std::error_code code;
        if (root.empty() ||
            !std::filesystem::is_directory(std::filesystem::path(root), code) ||
            code) {
            error = "\"" + new_root + "\" is not an existing project folder";
            return false;
        }
        if (target_locked_ && !locked_target_.empty() &&
            target != locked_target_) {
            error = target_conflict_message(target);
            return false;
        }
        const CatalogProjectRootScope catalog_root_scope(*this, root);
        std::map<std::string, krdbg::TargetCatalog> owned;
        krdbg::project::TargetCatalogMap catalogs;
        resolve_project_catalogs(project, owned, catalogs);
        location.root = root;
        location.file = krdbg::project::resolve_project_file(project, root);
        if (location.file.empty() ||
            !krdbg::project::save_multi_target_project_file(
                location.file, project, catalogs, diagnostics)) {
            error = krdbg::project::first_project_error(diagnostics);
            if (error.empty()) {
                error = "cannot write the project file";
            }
            return false;
        }
        const krdbg::project::TargetResolutionResult resolved =
            krdbg::project::resolve_target_project(project, target);
        if (!resolved.ok) {
            error = krdbg::project::first_project_error(resolved.diagnostics);
            return false;
        }
        opened_project_ = resolved.project;
        opened_multi_ = project;
        opened_location_ = location;
        project_directory_ = root;
        load_directory_ = root;
        invalidate_catalog_cache();
        note_recent(krdbg::RecentEntryKind::Project, location.file, target);
        std::string activate_error;
        if (!activate_target(target, root, activate_error)) {
            show_error("settings: " + activate_error);
        }
        return true;
    }

    // The editor's pickers start where the project lives. A cancelled dialog is
    // a false with an empty error, like OPEN PROJECT's picker.
    bool choose_folder_dialog(std::string& folder, std::string& error,
                              std::string_view initial_directory = {}) override {
        (void)error;
        return krdbg::platform::open_folder_dialog(
            folder, initial_directory.empty() ? project_directory_
                                               : std::string(initial_directory));
    }
    // ADD OBJECT…: a single-file, all-files-friendly picker. An empty target
    // produces the all-files default row so `.o`/`.kro` objects are selectable.
    bool choose_source_file_dialog(std::string& file, std::string& error,
                                   std::string_view initial_directory = {}) override {
        (void)error;
        return krdbg::platform::open_file_dialog(
            file, initial_directory.empty() ? project_directory_
                                            : std::string(initial_directory),
            {});
    }
    // ADD FILES… / the wizard's source step: the platform multi-select picker
    // filtered for the active target's source extensions. `files` is replaced in
    // picker order; a cancelled or unavailable picker leaves it untouched.
    bool choose_source_files_dialog(std::vector<std::string>& files,
                                    std::string& error,
                                    std::string_view initial_directory = {}) override {
        error.clear();
        const std::string editor_target =
            opened_project_.has_value() ? opened_project_->target
                                        : active_target_;
        std::vector<std::string> picked;
        if (!krdbg::platform::open_files_dialog(
                initial_directory.empty() ? project_directory_
                                          : std::string(initial_directory),
                editor_target, picked, error)) {
            return false;
        }
        if (picked.empty()) {
            error = "the picker returned no files";
            return false;
        }
        files = std::move(picked);
        return true;
    }

    // The installed toolchain the project actions run with. Discovery is not
    // cached: the environment can change between actions (a test sets
    // KRDBG_KRC_PREFIX, a user passes --toolchain), and a failed build must
    // report the current reason rather than a stale one.
    bool project_toolchain(krdbg::host::ToolchainPaths& paths,
                           std::string& error) const {
        const std::string prefix = resolved_toolchain_prefix();
        if (prefix.empty()) {
            error = "project builds need the krc toolchain; pass --toolchain "
                    "<prefix> or set KRDBG_KRC_PREFIX";
            return false;
        }
        std::string toolchain_error;
        if (!krdbg::host::discover_toolchain(prefix, paths, toolchain_error)) {
            error = "project builds need a toolchain: " + toolchain_error;
            return false;
        }
        paths.user_config_directory = user_config_directory();
        return true;
    }

    // Fills the Build-tab row from one builder result. The row's `image` stays
    // project-relative (the surface resolves it against the project root); the
    // map/kernel/kernel_map paths are absolute portable paths of what the build
    // actually wrote. A failure reports the image it left in place and never
    // claims the map/kernel artifacts of the failed attempt.
    static krdbg::ProjectBuildStatus build_status(
        const std::string& target, const std::string& relative_image,
        const krdbg::host::ProjectBuildResult& built, bool had_image,
        const std::string& failure_fallback) {
        krdbg::ProjectBuildStatus status;
        status.target = target;
        status.ok = built.ok;
        status.log = built.log;
        if (built.ok) {
            status.image = relative_image;
            status.map = built.map.empty() ? std::string{}
                                           : built.map.generic_string();
            status.kernel = built.kernel.empty()
                                ? std::string{}
                                : built.kernel.generic_string();
            status.kernel_map = built.kernel_map.empty()
                                    ? std::string{}
                                    : built.kernel_map.generic_string();
            return status;
        }
        status.error = built.error;
        if (status.error.empty() && built.plan.diagnostics.has_errors()) {
            status.error =
                krdbg::project::first_project_error(built.plan.diagnostics);
        }
        if (status.error.empty()) {
            status.error = failure_fallback;
        }
        if (had_image) {
            status.preserved_image = relative_image;
        }
        return status;
    }

    // BUILD / CLEAN: compile and link only. A successful build never loads,
    // resets or replaces the current debugger program; Build & Debug is the
    // surface's separate load_project_build() call after this returns. The full
    // result is cached per target for that load (and for the kernel/map paths).
    // Clean removes only `<build_root>/<target>/<config>`.
    bool build_project(const krdbg::project::Project& project,
                       const krdbg::project::ProjectLocation& location,
                       const std::vector<std::string>& targets, bool clean,
                       std::vector<krdbg::ProjectBuildStatus>& results,
                       std::string& error) override {
        results.clear();
        error.clear();
        const std::string config = "debug";
        if (clean) {
            // Clean needs no toolchain or catalog: the builder refuses any path
            // outside the project root, an unknown target and an unsafe config.
            const krdbg::host::ProjectBuilder cleaner(
                krdbg::host::ToolchainPaths{});
            for (const std::string& target : targets) {
                krdbg::ProjectBuildStatus status;
                status.target = target;
                status.clean = true;
                krdbg::host::ProjectBuildOptions options;
                options.target = target;
                options.config = config;
                const krdbg::host::ProjectCleanResult removed =
                    cleaner.clean(project, location, options);
                status.ok = removed.ok;
                if (!removed.ok) {
                    status.error = removed.error;
                    if (status.error.empty()) {
                        status.error = "cannot clean " + target;
                    }
                } else {
                    // A cleaned target has no artifacts to load: drop the cached
                    // result so a stale success cannot be Build & Debugged.
                    last_builds_.erase(target);
                }
                results.push_back(std::move(status));
            }
            return true;
        }

        krdbg::host::ToolchainPaths paths;
        if (!project_toolchain(paths, error)) {
            return false;
        }
        const krdbg::host::ProjectBuilder builder(paths);
        for (const std::string& target : targets) {
            krdbg::ProjectBuildStatus status;
            status.target = target;
            if (target != project.target) {
                // The v2 document has one authoritative target; there is no
                // fallback build for another machine.
                status.error = "the project targets '" + project.target +
                               "', not '" + target + "'";
                results.push_back(std::move(status));
                continue;
            }
            krdbg::host::ProjectBuildOptions build_options;
            build_options.target = target;
            build_options.config = config;
            build_options.source_root = location.root;
            build_options.gc_sections = project_gc_sections(target);
            build_options.progress = project_build_progress_;
            const std::string relative_image =
                krdbg::project::resolve_output(project, location.root);
            const std::string absolute_image =
                krdbg::project::resolve_relative_path(location.root,
                                                      relative_image);
            std::error_code code;
            const bool had_image =
                !absolute_image.empty() &&
                std::filesystem::exists(absolute_image, code) && !code;
            const krdbg::host::ProjectBuildResult built = builder.build(
                project, location, build_options,
                krdbg::host::ProjectBuildMode::Native);
            // Cache every outcome, so a stale success can never be loaded under
            // a later failed row.
            last_builds_[target] = CachedBuild{project, location, target, built};
            results.push_back(build_status(
                target, relative_image, built, had_image,
                "the " + target + " build failed"));
        }
        return true;
    }

    // --- External project build (docs/project-manager-plan.md §6.3, Phase 4A) -
    //
    // The command is resolved and shown before it runs; the trust it records
    // lives in this host for the session and dies with it, because a document
    // can change between sessions. A project root is the trust key: the same
    // document reopened is still the same arbitrary command.
    bool project_external_build(const krdbg::project::Project& project,
                                const krdbg::project::ProjectLocation& location,
                                krdbg::ProjectExternalBuild& command,
                                std::string& error) override {
        command = krdbg::ProjectExternalBuild{};
        if (!project.build.has_value()) {
            return true;
        }
        command.available = true;
        command.image = project.build->image;
        command.confirmed =
            confirmed_external_roots_.find(location.root) !=
            confirmed_external_roots_.end();
        krdbg::host::ToolchainPaths paths;
        if (!project_toolchain(paths, error)) {
            return false;
        }
        krdbg::project::BuildToolchain tools;
        tools.krc = paths.krc.generic_string();
        tools.krld = paths.krld.generic_string();
        tools.sysroot = paths.sysroot.generic_string();
        const krdbg::project::CommandResult expanded =
            krdbg::project::expand_build_command(project.build->command, tools);
        if (!expanded.ok) {
            error = krdbg::project::first_project_error(expanded.diagnostics);
            return false;
        }
        command.argv = expanded.argv;
        return true;
    }

    bool confirm_project_external_build(
        const krdbg::project::Project& project,
        const krdbg::project::ProjectLocation& location,
        std::string& error) override {
        if (!project.build.has_value()) {
            error = "the project declares no external build command";
            return false;
        }
        // Re-resolve before trusting: the argv the user is shown must expand
        // against the toolchain that will run it.
        krdbg::ProjectExternalBuild command;
        std::string resolve_error;
        if (!project_external_build(project, location, command, resolve_error)) {
            error = resolve_error;
            return false;
        }
        if (!command.available || command.argv.empty()) {
            error = "the project declares no runnable external build command";
            return false;
        }
        confirmed_external_roots_.insert(location.root);
        return true;
    }

    bool build_project_external(
        const krdbg::project::Project& project,
        const krdbg::project::ProjectLocation& location,
        const std::string& target,
        std::vector<krdbg::ProjectBuildStatus>& results,
        std::string& error) override {
        results.clear();
        if (!project.build.has_value()) {
            error = "the project declares no external build command";
            return false;
        }
        // The host enforces the trust the surface collected; an untrusted
        // command never runs even if a caller asks directly.
        if (confirmed_external_roots_.find(location.root) ==
            confirmed_external_roots_.end()) {
            error = "the external build command has not been trusted in this "
                    "session";
            return false;
        }
        if (target != project.target) {
            krdbg::ProjectBuildStatus status;
            status.target = target;
            status.error = "the project targets '" + project.target +
                           "', not '" + target + "'";
            results.push_back(std::move(status));
            return true;
        }
        krdbg::host::ToolchainPaths paths;
        if (!project_toolchain(paths, error)) {
            return false;
        }
        const std::string relative_image = project.build->image;
        const std::string absolute_image = krdbg::project::resolve_relative_path(
            location.root, relative_image);
        std::error_code code;
        const bool had_image =
            !absolute_image.empty() &&
            std::filesystem::exists(absolute_image, code) && !code;
        krdbg::host::ProjectBuildOptions options;
        options.target = target;
        options.config = "debug";
        options.source_root = location.root;
        options.external_command_confirmed = true;
        options.progress = project_build_progress_;
        const krdbg::host::ProjectBuilder builder(paths);
        const krdbg::host::ProjectBuildResult built =
            builder.build(project, location, options,
                          krdbg::host::ProjectBuildMode::External);
        // Cache the full result so Build & Debug loads the image from this exact
        // build (the external command is project-wide and writes one image).
        last_builds_[target] = CachedBuild{project, location, target, built};
        krdbg::ProjectBuildStatus status = build_status(
            target, relative_image, built, had_image,
            "the external build command failed");
        // An external recipe may write the conventional `<image>.map` sibling
        // even though the builder does not plan a map for it; surface it when
        // present so the Build card can show the static map.
        if (built.ok && status.map.empty() && !absolute_image.empty()) {
            const std::string sibling = absolute_image + ".map";
            if (std::filesystem::is_regular_file(sibling, code) && !code) {
                status.map = sibling;
            }
        }
        results.push_back(std::move(status));
        return true;
    }

    // Build & Debug's load step: loads the image of the successful row, or the
    // kr232 kernel+user pair when the build selected a boot kernel. The full
    // build result cached by build_project()/build_project_external() supplies
    // the kernel artifacts; a load failure leaves the previous program as it
    // was. On success the project is re-promoted in the recents.
    bool load_project_build(const krdbg::ProjectBuildStatus& status,
                            std::string& error) override {
        error.clear();
        if (!status.ok) {
            error = "the " + status.target + " build did not succeed";
            return false;
        }
        const auto found = last_builds_.find(status.target);
        if (found == last_builds_.end() || !found->second.result.ok) {
            error = "no successful " + status.target +
                    " build result is cached; build again before Build & Debug";
            return false;
        }
        const CachedBuild& cached = found->second;
        if (cached.result.image.empty()) {
            error = "the " + status.target + " build wrote no image to load";
            return false;
        }
        if (target_locked_ && !locked_target_.empty() &&
            cached.target != locked_target_) {
            error = target_conflict_message(cached.target);
            return false;
        }
        if (!load_build_callback) {
            error = "this host has no project load path";
            return false;
        }
        // The build is the editor's current project: expose the same model for
        // the surface's return/map state before the load touches the session.
        opened_project_ = cached.project;
        opened_location_ = cached.location;
        project_directory_ = cached.location.root;
        load_directory_ = cached.location.root;
        invalidate_catalog_cache();
        if (!load_build_callback(cached.project, cached.location,
                                 cached.result, error)) {
            return false;
        }
        note_recent(krdbg::RecentEntryKind::Project, cached.location.file,
                    cached.target);
        return true;
    }

    bool load_project_image(const std::string& image,
                            std::string& error) override {
        if (!load_callback) {
            error = "this host has no image load path";
            return false;
        }
        return load_callback(image, error);
    }

    // --- Project LOAD external trust (Phase 4A) ------------------------------
    //
    // LOAD/OPEN of a `.krproj` runs the same trust boundary as the editor's
    // Build tab: the load path resolves the document and the expanded argv,
    // records the waiting request and refuses to build. The surface shows the
    // TRUST & RUN / CANCEL card and calls confirm_project_load(), which records
    // the trust exactly as the editor does and then re-runs the load through the
    // normal path. A direct load_path() call with no confirmation therefore still
    // runs nothing: the builder refuses the unconfirmed command.
    bool external_build_trusted(const std::string& root) const {
        return confirmed_external_roots_.find(root) !=
               confirmed_external_roots_.end();
    }

    void record_pending_project_load(
        const std::string& document, const krdbg::project::Project& project,
        const krdbg::project::ProjectLocation& location,
        const std::string& target,
        const krdbg::ProjectExternalBuild& command) {
        PendingProjectLoad pending;
        pending.document = document;
        pending.project = project;
        pending.location = location;
        pending.target = target;
        pending.confirmation.pending = true;
        pending.confirmation.name =
            krdbg::project::resolve_name(project, location.root);
        pending.confirmation.target = target;
        pending.confirmation.command = command;
        pending.confirmation.command.confirmed = false;
        pending_project_load_ = std::move(pending);
    }

    krdbg::ProjectLoadConfirmation pending_project_load() const override {
        return pending_project_load_.has_value()
                   ? pending_project_load_->confirmation
                   : krdbg::ProjectLoadConfirmation{};
    }

    bool confirm_project_load(std::string& error) override {
        if (!pending_project_load_.has_value()) {
            error = "no project load is waiting for confirmation";
            return false;
        }
        // Record the trust with the same call the editor uses, then let the
        // normal load path build and load with the command now confirmed.
        const PendingProjectLoad pending = std::move(*pending_project_load_);
        pending_project_load_.reset();
        if (!confirm_project_external_build(pending.project, pending.location,
                                            error)) {
            return false;
        }
        if (!load_callback) {
            error = "this host has no image load path";
            return false;
        }
        const std::string saved_hint = load_target_hint_;
        load_target_hint_ = pending.target;
        const bool loaded = load_callback(pending.document, error);
        load_target_hint_ = saved_hint;
        return loaded;
    }

    void cancel_project_load() override { pending_project_load_.reset(); }

    // The hand-off that keeps the loaded image and the UI coherent: after a
    // fallback build loaded another target's image, the active target follows the
    // image, so the window title and the settings target section name the machine
    // on screen.
    std::string active_target() const override { return active_target_; }

    void note_active_target(const std::string& target) override {
        if (target.empty() || target == active_target_) {
            return;
        }
        // A target-locked `<vm> dbg` session never follows another machine.
        if (target_locked_ && !locked_target_.empty() &&
            target != locked_target_) {
            return;
        }
        std::string error;
        const std::string seed = !opened_location_.root.empty()
                                     ? opened_location_.root
                                     : project_directory_;
        if (!activate_target(target, seed, error)) {
            show_error("settings: " + error);
        }
    }

    bool choose_and_load(std::string& error) override {
        if (!load_callback) {
            error = "LOAD needs a host-provided path";
            return false;
        }
        std::string chosen;
        if (krdbg::platform::open_file_dialog(chosen, load_directory_,
                                              active_target_)) {
            return load_callback(chosen, error);
        }
        if (krdbg::platform::has_file_picker()) {
            // The picker existed and the user cancelled it: that is not a host
            // capability failure, so leave `error` empty and change nothing.
            return false;
        }
        const std::string configured = environment_value("KRDBG_LOAD_PATH");
        if (configured.empty()) {
            error = "no file picker in this host; pass --load <path> or set "
                    "KRDBG_LOAD_PATH";
            return false;
        }
        return load_callback(configured, error);
    }
    bool load_path(const std::string& path, std::string& error) override {
        return load_callback ? load_callback(path, error) : false;
    }
    bool supports_kernel_load() const override { return kernel_supported; }
    bool load_kernel(std::string& error) override {
        return kernel_callback ? kernel_callback(error) : false;
    }
    bool last_load_was_source() const override { return last_load_source; }
    bool reload(std::string& error) override {
        return reload_callback ? reload_callback(error) : true;
    }
    std::string clipboard_text() override {
        return krdbg::platform::clipboard_text();
    }
    bool set_clipboard_text(std::string_view text) override {
        return krdbg::platform::set_clipboard_text(text);
    }
    void show_error(std::string_view message) override {
        std::fprintf(stderr, "krdbg: %.*s\n", static_cast<int>(message.size()),
                     message.data());
    }
    krdbg::SettingsSchema settings_schema() const override {
        return aggregator_.schema();
    }
    krdbg::SettingsSnapshot settings_values() const override {
        return aggregator_.values();
    }
    // The linker GC setting for one project build target; see the free helper.
    // A v2 project's target is authoritative, so its own target section supplies
    // the setting even after a Save As retarget before the surface switches the
    // active target.
    std::optional<bool> project_gc_sections(const std::string& target) const {
        return project_gc_sections_setting(settings_values(), target, target);
    }
    krdbg::SettingsApplyResult apply_settings(const krdbg::SettingsSnapshot& next,
                                              krdbg::SettingsLayer layer) override {
        krdbg::SettingsApplyResult result = aggregator_.apply(next, layer);
        if (!result.ok) {
            return result;
        }
        if (layer == krdbg::SettingsLayer::Project) {
            // The project file configures a checkout; it is read-only in this
            // design, so the change applies to the session and is not written.
            show_error("project settings are read-only; the change applies to "
                       "this session only");
            return result;
        }
        remember_user_values();
        std::string save_error;
        if (!save_user_document(save_error)) {
            show_error("cannot save settings: " + save_error);
        }
        return result;
    }

    // The host owns the settings file: the location was resolved before the
    // documents were loaded (override, environment, user path, local fallback,
    // explicitly configured workspace). The surface only asks for a layer.
    void set_settings_location(krdbg::settings_json::SettingsLocation location) {
        if (settings_path_ != location.path) {
            invalidate_catalog_cache();
        }
        settings_path_ = std::move(location.path);
        settings_fallbacks_ = std::move(location.write_fallbacks);
        settings_explicit_path_ = location.explicit_path;
    }

    // The path whose ancestors are searched for `.krdbg/settings.json` before a
    // load has happened (a command-line image or the configured workspace).
    void set_project_seed_path(std::string path) {
        project_seed_path_ = std::move(path);
    }

    void set_active_target(std::string target_id) {
        active_target_ = std::move(target_id);
    }
    // The target the program on screen fixed: a loaded image's machine, a source
    // build's target, or the explicit command-line --target. While it is set, a
    // persisted `cc.target` that disagrees is not a user choice the dialog may
    // present; `normalize_documents` drops it with a diagnostic.
    void set_authoritative_target(std::string target_id) {
        active_target_ = std::move(target_id);
        authoritative_target_ = std::move(target_id);
    }
    // The toolchain prefix `--toolchain` named. The interactive project actions
    // use it first, so they resolve the same tools the command line would.
    void set_toolchain_prefix(std::string prefix) {
        launch_toolchain_prefix_ = std::move(prefix);
        invalidate_catalog_cache();
    }

    // Reads the user document and the project document the seed path names. A
    // missing file is not an error; a malformed one is. Documents are parsed
    // against the legacy-tolerant schema and normalised at once, so a stale
    // target value never becomes the session's selection.
    bool load_documents(std::string& error) {
        user_document_ = {};
        error.clear();
        if (settings_file_exists(settings_path_)) {
            std::string load_error;
            if (!krdbg::settings_json::load_document_file(
                    settings_path_, document_schema(), user_document_,
                    load_error)) {
                // A malformed or unreadable user document is reported by name
                // and the session continues from no overrides; it does not take
                // the project layer or the recent-project history with it.
                error = settings_path_ + ": " + load_error;
                user_document_ = {};
            } else {
                std::fprintf(stderr, "krdbg: settings: loaded %s\n",
                             settings_path_.c_str());
            }
        }
        std::string project_error;
        if (!load_project_document(project_seed_path_, project_error) &&
            error.empty()) {
            error = project_error;
        }
        normalize_documents();
        // The recent history is a user-document field, not a schema value;
        // reading it through the store validates/dedups/bounds it. Only an
        // interactive host writes the cleaned form back, so a headless/DAP/golden
        // run leaves a pre-existing settings document's history fields exactly as
        // it read them (docs §6.2).
        projects_.load(user_document_);
        if (projects_.recent_writes_enabled()) {
            projects_.store(user_document_);
        }
        return error.empty();
    }

    // The target the user last selected, from the shared section the layers
    // resolve first. Empty when no document names a supported target.
    std::string last_used_target() const {
        const auto from = [](const krdbg::SettingsSnapshot& section) {
            const auto found = section.values.find("cc.target");
            if (found == section.values.end()) {
                return std::string{};
            }
            const auto* text = std::get_if<std::string>(&found->second);
            return text != nullptr && krdbg::is_supported_target(*text)
                       ? *text
                       : std::string{};
        };
        // Project shared outranks user shared, so it wins as the last selection.
        const std::string project = from(project_document_.shared);
        return project.empty() ? from(user_document_.shared) : project;
    }

    // Applies the documents for the active target: user shared, user target,
    // project shared, project target over the code and target defaults.
    bool apply_layers(std::string& error) {
        normalize_documents();
        aggregator_.set_active_target(active_target_);
        const krdbg::SettingsApplyResult result =
            aggregator_.apply_layer_documents(&user_document_,
                                               &project_document_);
        if (!result.ok) {
            error = result.errors.empty() ? "settings apply failed"
                                          : result.errors.begin()->second;
            return false;
        }
        return true;
    }

    // Switches to `target_id`, re-discovers the project file from the path being
    // loaded, and re-resolves the layers. An empty path is a load with no file
    // behind it (an embedded kernel), so the previous project document goes.
    // The target a load names is authoritative: it is the machine of the program
    // being debugged, not a preference.
    bool activate_target(const std::string& target_id,
                         const std::string& loaded_path, std::string& error) {
        active_target_ = target_id;
        authoritative_target_ = target_id;
        return load_project_document(loaded_path, error) && apply_layers(error);
    }

    // `--set ID=VALUE`: updates the user document's section for the setting and
    // persists it. A Target setting goes to the active target's section when one
    // is known, otherwise to shared (where it applies to every target).
    bool set_setting(const std::string& id, const krdbg::SettingValue& value,
                     std::string& error) {
        const krdbg::SettingDescriptor* descriptor = nullptr;
        for (const krdbg::SettingDescriptor& candidate :
             aggregator_.schema().settings) {
            if (candidate.id == id) {
                descriptor = &candidate;
                break;
            }
        }
        if (descriptor == nullptr) {
            error = "unknown setting '" + id + "'";
            return false;
        }
        if (descriptor->read_only) {
            error = "'" + id + "' is a read-only target capability";
            return false;
        }
        // Validate before mutating the document: a rejected --set must leave the
        // persisted selection alone. The normalisation pass would otherwise drop
        // an invalid target with a note and report the command as successful.
        std::string value_error;
        if (!krdbg::settings_validation::validate(*descriptor, value,
                                                  value_error)) {
            error = value_error;
            return false;
        }
        krdbg::SettingsSnapshot* home = &user_document_.shared;
        if (descriptor->scope == krdbg::SettingScope::Target &&
            !active_target_.empty()) {
            home = &user_document_.targets[active_target_];
        } else if (descriptor->scope == krdbg::SettingScope::Shared) {
            // A Shared setting has one home; drop a stale target copy so it
            // cannot shadow the shared value.
            for (auto& [target, section] : user_document_.targets) {
                (void)target;
                section.values.erase(id);
                section.origins.erase(id);
            }
        }
        home->values[id] = value;
        home->origins[id] = krdbg::SettingOrigin::User;
        if (id == "cc.target") {
            // An explicit selection is the build target from now on. Switching
            // the active target here also sends a following --set for a
            // target-scoped setting to the section it belongs to.
            if (const auto* text = std::get_if<std::string>(&value);
                text != nullptr && krdbg::is_supported_target(*text)) {
                active_target_ = *text;
                authoritative_target_ = *text;
            }
        }
        if (!apply_layers(error)) {
            return false;
        }
        return save_user_document(error);
    }

    std::string load_directory_;
    // Where the project folder pickers start: the current project root (or the
    // configured source root before one is open), set by run() and by an open.
    std::string project_directory_;
    std::string new_project_root_;
    std::optional<krdbg::project::Project> opened_project_;
    std::optional<krdbg::project::MultiTargetProject> opened_multi_;
    krdbg::project::ProjectLocation opened_location_;
    // The project roots whose external build command the user trusted this
    // session (Phase 4A). Session-scoped on purpose: a document's command is
    // arbitrary code and a new session means a new consent.
    std::set<std::string> confirmed_external_roots_;

    // The project editor installs this for one native build; the builder calls
    // it with each compiler/linker command and its captured output.
    std::function<void(std::string_view)> project_build_progress_;

    void set_project_build_progress(
        std::function<void(std::string_view)> progress) override {
        project_build_progress_ = std::move(progress);
    }
    // The LOAD/OPEN a `.krproj` is waiting on: the picked document, its resolved
    // project/location (the trust key and re-run inputs) and what the confirmation
    // card displays. Empty when no load is waiting.
    struct PendingProjectLoad {
        std::string document;
        krdbg::project::Project project;
        krdbg::project::ProjectLocation location;
        std::string target;
        krdbg::ProjectLoadConfirmation confirmation;
    };
    std::optional<PendingProjectLoad> pending_project_load_;
    // The toolchain prefix the demo was launched with (`--toolchain`), so an
    // interactive project action resolves the same krc/krld/sysroot a command-line
    // build would. Empty keeps the environment/embedded default.
    std::string launch_toolchain_prefix_;
    // The target catalog cache: the resolved catalog (or its error) and the
    // content signature of the layer documents it came from. Mutable because
    // target_catalog() is a const IHostServices query. Invalidated when the
    // toolchain prefix, settings location or project root changes; an overlay
    // or base document edit is detected by the signature on the next lookup.
    mutable std::map<std::string, CatalogCacheEntry> catalog_cache_;
    mutable std::uint64_t catalog_generation_ = 0;
    // Temporary catalog project root for a project being validated before it is
    // adopted (open/migration/Save As/CLI); empty then uses opened_location_.
    std::string catalog_project_root_override_;
    // The target-locked/machine and startup-target constraints (see the public
    // accessors above); empty when the loaded document decides the machine.
    bool target_locked_ = false;
    std::string locked_target_;
    std::string startup_target_;
    // The recorded target of a source being continued from recents: the next
    // load_any() source build uses it instead of the current selector.
    std::string load_target_hint_;
    std::optional<PendingLegacy> pending_legacy_;
    mutable std::vector<std::string> recent_roots_cache_;
    krdbg::project::ProjectHost projects_;
    // The full outcome of the last build of each target, kept so Build & Debug
    // can load the kernel+user pair (and the surface's map panel can name the
    // kernel artifacts) from the successful row without rebuilding.
    struct CachedBuild {
        krdbg::project::Project project;
        krdbg::project::ProjectLocation location;
        std::string target;
        krdbg::host::ProjectBuildResult result;
    };
    std::map<std::string, CachedBuild> last_builds_;
    // Build & Debug's load step. Installed by run() where the session, surface
    // and adapter paths live; it loads the image or kernel pair to main without
    // touching the previous program when the adapter rejects it.
    std::function<bool(const krdbg::project::Project&,
                       const krdbg::project::ProjectLocation&,
                       const krdbg::host::ProjectBuildResult&, std::string&)>
        load_build_callback;
    std::function<bool(const std::string&, std::string&)> load_callback;
    std::function<bool(std::string&)> reload_callback;
    std::function<bool(std::string&)> kernel_callback;
    bool kernel_supported = false;
    bool last_load_source = false;
    std::string settings_path_;
    // Paths tried, in order, when the active user settings path cannot be
    // created or written. Always empty for an explicit path (--settings or
    // KRDBG_SETTINGS), which is used exactly as given.
    std::vector<std::string> settings_fallbacks_;
    bool settings_explicit_path_ = false;
    DemoVmProvider vm_;
    krdbg::PresentationSettingsProvider ui_;
    krdbg::CompilerSettingsProvider cc_;
    krdbg::LinkerSettingsProvider ld_;
    krdbg::AssemblerSettingsProvider as_;
    krdbg::DebugSettingsProvider dbg_;
    krdbg::SettingsAggregator aggregator_;

private:
    // Documents are parsed against the aggregated schema plus the retired
    // `vm.target` id, so an older user file migrates its selection instead of
    // losing it as an unknown key. The synthetic descriptor never reaches the
    // dialog.
    krdbg::SettingsSchema document_schema() const {
        return krdbg::legacy_document_schema(aggregator_.schema());
    }

    // Migrates a retired or stale target selection, and drops a persisted
    // selection the authoritative target contradicts; each change is reported so
    // the user can see why the value changed instead of finding it silently
    // rewritten on screen.
    void normalize_documents() {
        for (const std::string& note : krdbg::normalize_target_selection(
                 user_document_, authoritative_target_)) {
            show_error("settings (user): " + note);
        }
        for (const std::string& note : krdbg::normalize_target_selection(
                 project_document_, authoritative_target_)) {
            show_error("settings (project): " + note);
        }
    }

    bool load_project_document(const std::string& path, std::string& error) {
        project_document_ = {};
        if (path.empty()) {
            return true;
        }
        const std::string project_path =
            krdbg::settings_json::discover_project_file(path);
        if (project_path.empty()) {
            return true;
        }
        if (!krdbg::settings_json::load_document_file(
                project_path, document_schema(), project_document_, error)) {
            error = project_path + ": " + error;
            return false;
        }
        return true;
    }

    // Writes the user document: the values whose effective origin is User go to
    // their scope's section, a value back at Default loses the user override,
    // and a Project-shadowed value keeps whatever the user file already held.
    void remember_user_values() {
        const krdbg::SettingsSnapshot snapshot = aggregator_.values();
        for (const krdbg::SettingDescriptor& descriptor :
             aggregator_.schema().settings) {
            if (descriptor.read_only) {
                continue;
            }
            krdbg::SettingOrigin origin = krdbg::SettingOrigin::Default;
            if (const auto found = snapshot.origins.find(descriptor.id);
                found != snapshot.origins.end()) {
                origin = found->second;
            }
            const bool shared_scope =
                descriptor.scope == krdbg::SettingScope::Shared;
            krdbg::SettingsSnapshot* home =
                shared_scope || active_target_.empty()
                    ? &user_document_.shared
                    : &user_document_.targets[active_target_];
            if (shared_scope) {
                for (auto& [target, section] : user_document_.targets) {
                    (void)target;
                    section.values.erase(descriptor.id);
                    section.origins.erase(descriptor.id);
                }
            }
            if (origin == krdbg::SettingOrigin::User) {
                const auto value = snapshot.values.find(descriptor.id);
                if (value != snapshot.values.end()) {
                    home->values[descriptor.id] = value->second;
                    home->origins[descriptor.id] = krdbg::SettingOrigin::User;
                }
            } else if (origin == krdbg::SettingOrigin::Default) {
                home->values.erase(descriptor.id);
                home->origins.erase(descriptor.id);
            }
        }
    }

    // Writes the user document to the active path. A user path that cannot be
    // created or written falls through the deterministic chain (LOCALAPPDATA /
    // XDG state, then an explicitly configured workspace) and the file that
    // accepted the write becomes the active one for the rest of the session. An
    // explicit `--settings`/`KRDBG_SETTINGS` path is never redirected: its
    // failure is reported. Every attempt names the path and the reason.
    bool save_user_document(std::string& error) {
        if (settings_path_.empty()) {
            return true;  // no user configuration location: session-only
        }
        std::string write_error;
        if (krdbg::settings_json::save_document_file(
                settings_path_, aggregator_.schema(), user_document_,
                write_error)) {
            std::fprintf(stderr, "krdbg: settings: wrote %s\n",
                         settings_path_.c_str());
            return true;
        }
        if (settings_explicit_path_) {
            error = "cannot write " + settings_path_ + ": " + write_error;
            return false;
        }
        std::string tried = settings_path_ + " (" + write_error + ")";
        while (!settings_fallbacks_.empty()) {
            const std::string candidate = settings_fallbacks_.front();
            settings_fallbacks_.erase(settings_fallbacks_.begin());
            std::string fallback_error;
            if (krdbg::settings_json::save_document_file(
                    candidate, aggregator_.schema(), user_document_,
                    fallback_error)) {
                show_error("settings: cannot write " + tried +
                           "; now using " + candidate);
                settings_path_ = candidate;
                invalidate_catalog_cache();
                return true;
            }
            tried += ", " + candidate + " (" + fallback_error + ")";
        }
        error = "cannot write settings file " + tried;
        return false;
    }

    std::string project_seed_path_;
    std::string active_target_;
    // The target a load or the command line fixed; empty means no program has
    // decided the machine yet, so a persisted selection is a real choice.
    std::string authoritative_target_;
    krdbg::SettingsDocument user_document_;
    krdbg::SettingsDocument project_document_;
};

// Legacy v1 migration (docs §5.2): load the read-only v1 document, convert it to
// the chosen single target, write the new target-extension document and rename
// the legacy file to its `.bak` sibling. Only after the save (including the
// rename) succeeds are the open project, recents and target switched; any
// failure leaves the legacy file and recents exactly as they were.
bool DemoHost::migrate_legacy_project(const std::string& file,
                                      const std::string& target,
                                      std::string& error) {
    error.clear();
    const std::string legacy_file =
        !file.empty() ? file
                      : (pending_legacy_.has_value() ? pending_legacy_->file
                                                     : std::string{});
    if (pending_legacy_.has_value() && !legacy_file.empty() &&
        file != pending_legacy_->file &&
        krdbg::canonical_recent_path(file) !=
            krdbg::canonical_recent_path(pending_legacy_->file)) {
        error = "legacy project '" + file +
                "' does not match the pending '" + pending_legacy_->file + "'";
        return false;
    }
    if (legacy_file.empty()) {
        error = "no legacy project is waiting for migration";
        return false;
    }
    const krdbg::project::LoadResult legacy =
        krdbg::project::load_project(legacy_file, nullptr);
    if (!legacy.ok || !legacy.legacy) {
        error = krdbg::project::first_project_error(legacy.diagnostics);
        if (error.empty()) {
            error = "cannot read legacy project " + legacy_file;
        }
        return false;
    }
    const std::vector<std::string> choices =
        krdbg::project::legacy_target_choices(legacy.legacy_project);
    if (std::find(choices.begin(), choices.end(), target) == choices.end()) {
        error = "target '" + target +
                "' is not enabled by the legacy project (choices: " +
                legacy_choices_text(choices) + ")";
        return false;
    }
    if (target_locked_ && !locked_target_.empty() &&
        target != locked_target_) {
        error = "this debugger is locked to '" + locked_target_ +
                "'; cannot convert the legacy project to '" + target + "'";
        return false;
    }
    const CatalogProjectRootScope catalog_root_scope(*this,
                                                     legacy.location.root);
    krdbg::TargetCatalog catalog;
    std::string catalog_error;
    if (!target_catalog(target, catalog, catalog_error)) {
        error = catalog_error;
        return false;
    }
    const krdbg::project::LegacyConversionResult converted =
        krdbg::project::convert_legacy_project(legacy.legacy_project, catalog,
                                               target);
    if (!converted.ok) {
        error = krdbg::project::first_project_error(converted.diagnostics);
        if (error.empty()) {
            error = "cannot convert legacy project " + legacy_file + " to " +
                    target;
        }
        return false;
    }
    const std::string new_file =
        krdbg::project::resolve_project_file(converted.project,
                                             legacy.location.root);
    if (new_file.empty()) {
        error = "cannot resolve the converted project's file name";
        return false;
    }
    const krdbg::project::LegacySaveResult saved =
        krdbg::project::save_converted_legacy_project(legacy_file, new_file,
                                                      converted.project, catalog);
    if (!saved.ok) {
        error = krdbg::project::first_project_error(saved.diagnostics);
        if (error.empty()) {
            error = "cannot save the converted project";
        }
        // The prompt stays pending so the user can choose another target or
        // cancel; nothing was changed on disk.
        return false;
    }
    krdbg::project::ProjectLocation location = saved.location;
    if (location.file.empty()) {
        location.file = new_file;
    }
    if (location.root.empty()) {
        location.root = legacy.location.root;
    }
    pending_legacy_.reset();
    opened_project_ = converted.project;
    opened_location_ = location;
    project_directory_ = location.root;
    load_directory_ = location.root;
    invalidate_catalog_cache();
    // Move the recents entry to the new document (project kind, chosen target);
    // the legacy path is replaced rather than kept beside the new file.
    if (projects_.recent_writes_enabled()) {
        std::string recent_error;
        if (!projects_.record_conversion(legacy_file, location.file, target,
                                         &recent_error)) {
            show_error("recents: " + recent_error);
        } else if (!persist_recents(recent_error)) {
            show_error("recents: " + recent_error);
        }
    }
    std::string activate_error;
    if (!activate_target(target, location.root, activate_error)) {
        show_error("settings: " + activate_error);
    }
    return true;
}

struct Options {
    bool headless = false;
    bool loaded = false;
    bool running = false;
    bool video = false;
    bool error = false;
    bool settings = false;
    bool context = false;
    bool tooltip = false;
    bool variables = false;
    bool com = false;
    bool video16 = false;
    bool display = false;
    bool no_com = false;
    bool no_video = false;
    bool reset = false;
    bool version = false;
    bool help = false;
    int frames = -1;
    // Headless ticks to run before the frame is rendered: exercises the surface
    // tick path (run slices, stop reasons) without a window.
    int ticks = 0;
    // Scripted line breakpoint in the first source file, for interaction
    // screenshots (a line with no code shows the unresolved marker).
    int break_line = 0;
    // Golden captures skip the deferred main stop: a run makes the header's
    // instructions-per-second reading time-dependent, so the frame would not be
    // reproducible.
    bool no_stop_at_main = false;
    // Headless: print the surface status text, so a CTest row can assert the
    // stop reason without reading pixels.
    bool print_status = false;
    // `--dap`: serve the Debug Adapter Protocol on stdin/stdout instead of
    // opening the surface (PLAN.md M6.6.1, docs/dap.md).
    bool dap = false;
    // `--http <port>`: serve the loopback HTTP debug API. Port 0 asks for a
    // free port. Mutually exclusive with --dap.
    bool http = false;
    int http_port = 0;
    bool no_viewer = false;
    bool http_allow_writes = false;
    // Headless: print the State panel's MEMORY summary (`--dump memory`), the
    // numbers-only view a test can assert without a screenshot.
    bool dump_memory = false;
    // `--set id=value`, in order, applied before any load. Values are persisted
    // by the host, so a following run sees them.
    std::vector<std::string> set_values;
    // `--settings FILE`: the explicit user settings document to load and save.
    // `KRDBG_SETTINGS` is the environment equivalent; an explicit path is used
    // exactly as given and its failure to write is reported, never redirected.
    std::string settings_path;
    // Synthetic clicks for interaction screenshots: `--click X,Y`.
    std::vector<std::pair<int, int>> clicks;
    // Instructions to execute before the first render, so a scripted screenshot
    // can show what the guest committed without a click on RUN.
    int run_instructions = 0;
    std::string screenshot;
    std::string kr32_image;
    std::string kr216_image;
    std::string kr232_image;
    std::string kr232_kernel_path;
    std::string kr232_program_path;
    std::string load_path;
    std::string toolchain;
    std::string build_target = "kr32";
    bool build_target_set = false;
    std::string source_root;
    bool source_root_set = false;
    // Phase 1B project flow: `--project <folder-or-file>` (or auto-discovery in
    // the working directory), `--build` and the explicit external-command
    // confirmation. A project build loads the image it produced through the same
    // adapter path as `--load`.
    std::string project_path;
    bool build = false;
    bool trust_external_build = false;
    // `--state` names a synthetic demo program, so it suppresses project
    // auto-discovery the same way an image or source path does.
    bool state_set = false;
    // `<vm> dbg` is locked to one machine. The VM host sets this through
    // embed::DebugOptions; the internal `--lock-target` word carries it here.
    // krdbg_demo leaves it false and offers the selector.
    bool lock_target = false;
};

// True when the command line names a program to debug, so the project flow must
// not take over: an explicit image/source/kernel load or a synthetic demo state.
bool names_a_program(const Options& options) {
    return !options.load_path.empty() ||
           !options.kr32_image.empty() || !options.kr216_image.empty() ||
           !options.kr232_image.empty() ||
           !options.kr232_kernel_path.empty() ||
           !options.kr232_program_path.empty() ||
           options.loaded || options.running || options.video ||
           options.video16 || options.display || options.error ||
           options.settings || options.context || options.tooltip ||
           options.variables || options.com || options.no_com ||
           options.no_video || options.state_set;
}

void print_project_diagnostics(const krdbg::project::Diagnostics& diagnostics) {
    for (const krdbg::project::Diagnostic& diagnostic : diagnostics.items) {
        std::fprintf(stderr, "krdbg: project: %s\n",
                     krdbg::project::format_diagnostic(diagnostic).c_str());
    }
}

void print_usage() {
    std::printf(
        "krdbg %s — KR virtual-machine debugger\n"
        "\n"
        "Usage: krdbg_demo [options]\n"
        "\n"
        "Options:\n"
        "  --headless             Render one frame, print its hash, and exit\n"
        "  --screenshot FILE      With --headless, write the frame as a PPM\n"
        "  --state NAME           Initial demo state: empty, loaded, running,\n"
        "                         video, video16, display, error, settings, context,\n"
        "                         tooltip, variables, com, no-com, or no-video\n"
        "  --kr32 FILE            Load a KR32 image\n"
        "  --kr216 FILE           Load a KR216 image\n"
        "  --kr232 FILE           Load a KR232 image\n"
        "  --kr232-kernel FILE    With --kr232-program, load a kr232 kernel\n"
        "  --kr232-program FILE   and run a user program under it\n"
        "  --load PATH            Load a source, image or v2 project at startup;\n"
        "                         a source or project may need --toolchain\n"
        "  --toolchain DIR        krc installation prefix for building sources\n"
        "                         (default: KRDBG_KRC_PREFIX)\n"
        "  --target NAME          Build target for a source loaded with --load\n"
        "                         (also selects the settings target section) or a\n"
        "                         project: it must match the project's target;\n"
        "                         kr32, kr216, or kr232 (default kr32)\n"
        "  --project PATH         Open a single-target project folder (or a\n"
        "                         .kr32proj/.kr216proj/.kr232proj file) and load\n"
        "                         its image; a legacy .krproj is converted only\n"
        "                         through the interactive migration prompt\n"
        "  --build                Build the project's target before loading it\n"
        "                         (needs a toolchain; loads kernel+user for kr232)\n"
        "  --trust-external-build Allow the project's external build command to\n"
        "                         run; without it the command is never executed\n"
        "  --source-root DIR      Root for source paths in debug information\n"
        "  --reset                Reset the loaded program after it is loaded\n"
        "  --run N                Execute N instructions before the first render\n"
        "  --frames N             Exit after rendering N frames (windowed mode)\n"
        "  --ticks N              Headless: run N surface ticks before rendering\n"
        "  --break-line N         Add a line breakpoint in the first source\n"
        "  --no-stop-at-main      Do not run to main on the first frame\n"
        "  --print-status         Headless: print the status-bar text\n"
        "  --dap                  Serve the Debug Adapter Protocol on stdin/stdout\n"
        "                         instead of opening the surface (see docs/dap.md)\n"
        "  --http PORT            Serve the loopback HTTP debug API on PORT (0\n"
        "                         picks a free port); no debugger UI opens\n"
        "  --no-viewer            With --http, do not open the output-only viewer\n"
        "  --http-allow-writes    With --http, enable POST /v1/memory/write\n"
        "  --dump memory          Headless: print the State panel's MEMORY rows\n"
        "                         (used/reserved byte counts, \"?\" when unknown)\n"
        "  --set ID=VALUE         Apply and persist one setting before loading\n"
        "                         (the active target's section for a VM setting)\n"
        "  --settings FILE        User settings document to load and save\n"
        "                         (default: the platform user config path; also\n"
        "                         KRDBG_SETTINGS; an explicit path is used as given)\n"
        "  --click X,Y            Synthesize a click before the frame renders\n"
        "  --version              Print the version\n"
        "  --help, -h             Print this help\n"
        "\n"
        "If no program is loaded, the demo uses a synthetic target for the\n"
        "named --state.\n",
        krdbg::kVersionString);
}

bool parse_long(std::string_view text, long& value) {
    const std::string copy(text);
    char* end = nullptr;
    value = std::strtol(copy.c_str(), &end, 10);
    return end != copy.c_str() && *end == '\0';
}

bool parse_options(std::span<const std::string_view> arguments, Options& options) {
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const std::string_view argument = arguments[index];
        if (argument == "--headless") {
            options.headless = true;
        } else if (argument == "--screenshot" && index + 1 < arguments.size()) {
            options.screenshot = std::string(arguments[++index]);
        } else if (argument == "--kr32" && index + 1 < arguments.size()) {
            options.kr32_image = arguments[++index];
        } else if (argument == "--kr232" && index + 1 < arguments.size()) {
            options.kr232_image = arguments[++index];
        } else if (argument == "--kr232-kernel" && index + 1 < arguments.size()) {
            options.kr232_kernel_path = arguments[++index];
        } else if (argument == "--kr232-program" && index + 1 < arguments.size()) {
            options.kr232_program_path = arguments[++index];
        } else if (argument == "--reset") {
            options.reset = true;
        } else if (argument == "--version") {
            options.version = true;
        } else if (argument == "--kr216" && index + 1 < arguments.size()) {
            options.kr216_image = arguments[++index];
        } else if (argument == "--load" && index + 1 < arguments.size()) {
            options.load_path = std::string(arguments[++index]);
        } else if (argument == "--toolchain" && index + 1 < arguments.size()) {
            options.toolchain = std::string(arguments[++index]);
        } else if (argument == "--target" && index + 1 < arguments.size()) {
            options.build_target = std::string(arguments[++index]);
            options.build_target_set = true;
        } else if (argument == "--source-root" && index + 1 < arguments.size()) {
            options.source_root = std::string(arguments[++index]);
            options.source_root_set = true;
        } else if (argument == "--project" && index + 1 < arguments.size()) {
            options.project_path = std::string(arguments[++index]);
        } else if (argument == "--build") {
            options.build = true;
        } else if (argument == "--trust-external-build") {
            options.trust_external_build = true;
        } else if (argument == "--lock-target") {
            // Internal: the VM host's `dbg` entry fixes the machine. Not a user
            // facing option; krdbg_demo never passes it.
            options.lock_target = true;
        } else if (argument == "--frames" && index + 1 < arguments.size()) {
            long frames = 0;
            if (!parse_long(arguments[++index], frames) || frames <= 0 || frames > 100000) {
                std::fprintf(stderr, "krdbg: --frames needs a positive count\n");
                return false;
            }
            options.frames = static_cast<int>(frames);
        } else if (argument == "--ticks" && index + 1 < arguments.size()) {
            long ticks = 0;
            if (!parse_long(arguments[++index], ticks) || ticks < 0 || ticks > 100000) {
                std::fprintf(stderr, "krdbg: --ticks needs a count\n");
                return false;
            }
            options.ticks = static_cast<int>(ticks);
        } else if (argument == "--run" && index + 1 < arguments.size()) {
            long count = 0;
            if (!parse_long(arguments[++index], count) || count < 0 || count > 100000000) {
                std::fprintf(stderr, "krdbg: --run needs an instruction count\n");
                return false;
            }
            options.run_instructions = static_cast<int>(count);
        } else if (argument == "--break-line" && index + 1 < arguments.size()) {
            long line = 0;
            if (!parse_long(arguments[++index], line) || line <= 0 || line > 100000) {
                std::fprintf(stderr, "krdbg: --break-line needs a line\n");
                return false;
            }
            options.break_line = static_cast<int>(line);
        } else if (argument == "--no-stop-at-main") {
            options.no_stop_at_main = true;
        } else if (argument == "--print-status") {
            options.print_status = true;
        } else if (argument == "--dap") {
            options.dap = true;
        } else if (argument == "--http") {
            if (index + 1 >= arguments.size()) {
                std::fprintf(stderr, "krdbg: --http needs a port\n");
                return false;
            }
            long port = 0;
            if (!parse_long(arguments[++index], port) || port < 0 || port > 65535) {
                std::fprintf(stderr, "krdbg: --http needs a port from 0 to 65535\n");
                return false;
            }
            options.http = true;
            options.http_port = static_cast<int>(port);
        } else if (argument == "--no-viewer") {
            options.no_viewer = true;
        } else if (argument == "--http-allow-writes") {
            options.http_allow_writes = true;
        } else if (argument == "--dump" && index + 1 < arguments.size()) {
            const std::string_view kind = arguments[++index];
            if (kind == "memory") {
                options.dump_memory = true;
            } else {
                std::fprintf(stderr, "krdbg: unknown dump kind '%.*s'\n",
                             static_cast<int>(kind.size()), kind.data());
                return false;
            }
        } else if (argument == "--set" && index + 1 < arguments.size()) {
            options.set_values.push_back(std::string(arguments[++index]));
        } else if (argument == "--settings" && index + 1 < arguments.size()) {
            options.settings_path = std::string(arguments[++index]);
        } else if (argument == "--click" && index + 1 < arguments.size()) {
            const std::string position(arguments[++index]);
            const std::size_t comma = position.find(',');
            char* end = nullptr;
            const long x = comma == std::string::npos
                               ? -1
                               : std::strtol(position.c_str(), &end, 10);
            const long y = comma == std::string::npos
                               ? -1
                               : std::strtol(position.c_str() + comma + 1, &end, 10);
            if (comma == std::string::npos || x < 0 || y < 0) {
                std::fprintf(stderr, "krdbg: --click needs X,Y\n");
                return false;
            }
            options.clicks.emplace_back(static_cast<int>(x), static_cast<int>(y));
        } else if (argument == "--state" && index + 1 < arguments.size()) {
            options.state_set = true;
            const std::string_view state = arguments[++index];
            if (state == "loaded") {
                options.loaded = true;
                options.running = false;
            } else if (state == "empty") {
                options.loaded = false;
                options.running = false;
            } else if (state == "running") {
                options.loaded = true;
                options.running = true;
            } else if (state == "video") {
                options.loaded = true;
                options.video = true;
            } else if (state == "video16") {
                options.loaded = true;
                options.video = true;
                options.video16 = true;
            } else if (state == "display") {
                options.loaded = true;
                options.display = true;
            } else if (state == "error") {
                options.loaded = true;
                options.error = true;
            } else if (state == "settings") {
                options.loaded = true;
                options.settings = true;
            } else if (state == "context") {
                options.loaded = true;
                options.context = true;
            } else if (state == "tooltip") {
                options.loaded = true;
                options.tooltip = true;
            } else if (state == "variables") {
                options.loaded = true;
                options.variables = true;
            } else if (state == "com") {
                options.loaded = true;
                options.com = true;
            } else if (state == "no-com") {
                options.loaded = true;
                options.no_com = true;
            } else if (state == "no-video") {
                options.loaded = true;
                options.no_video = true;
            } else {
                std::fprintf(stderr, "krdbg: unknown state '%.*s'\n",
                             static_cast<int>(state.size()), state.data());
                return false;
            }
        } else if (argument == "--help" || argument == "-h") {
            options.help = true;
            return true;
        } else {
            std::fprintf(stderr, "krdbg: unknown argument '%.*s'\n",
                         static_cast<int>(argument.size()), argument.data());
            return false;
        }
    }
    return true;
}

} // namespace

namespace krdbg::embed {

int run(std::span<const std::string_view> arguments) {
    Options options;
    if (!parse_options(arguments, options)) {
        return 2;
    }
    if (options.help) {
        print_usage();
        return 0;
    }
    if (options.version) {
        std::printf("krdbg %s\n", krdbg::kVersionString);
        return 0;
    }
    if (options.dap && options.http) {
        std::fprintf(stderr, "krdbg: --dap and --http are mutually exclusive\n");
        return 2;
    }
    if (options.source_root.empty()) {
        const std::string root = krdbg::embed::project_root();
        options.source_root =
            root.empty() ? std::filesystem::current_path().string() : root;
    }
    if (options.kr232_kernel_path.empty() != options.kr232_program_path.empty()) {
        std::fprintf(stderr,
                     "krdbg: --kr232-kernel and --kr232-program go together\n");
        return 2;
    }
    if (options.build_target_set &&
        !krdbg::is_supported_target(options.build_target)) {
        std::fprintf(stderr, "krdbg: unsupported target '%s' (expected %s)\n",
                     options.build_target.c_str(),
                     krdbg::supported_targets_text().c_str());
        return 2;
    }

    // The toolchain prefix feeds the build chain, the interactive project actions
    // and the target-catalog resolver: `--toolchain` wins over KRDBG_KRC_PREFIX
    // and the embedded default.
    std::string toolchain_prefix = options.toolchain;
    if (toolchain_prefix.empty()) {
        toolchain_prefix = environment_value("KRDBG_KRC_PREFIX");
    }
    if (toolchain_prefix.empty()) {
        toolchain_prefix = krdbg::embed::default_toolchain_prefix();
    }

    // The settings host resolves the user document and the project document
    // before any load. The user file's location comes from `--settings`, then
    // `KRDBG_SETTINGS`, then the platform user config path, its local fallback
    // and an explicitly configured workspace (docs/settings.md §Files). The
    // project file is `.krdbg/settings.json` in the nearest ancestor of the path
    // named on the command line; it is never written.
    DemoHost host;
    host.set_toolchain_prefix(toolchain_prefix);
    host.set_target_locked(options.lock_target);
    if (options.lock_target) {
        host.set_locked_target(options.build_target);
    }
    // Recents stay read-only for the whole direct command-line phase: a
    // headless/DAP run never enables them, and a windowed run enables writes
    // only once the interactive surface takes over (below). Direct CLI
    // `--project`/`--load` therefore do not record, per docs §3.1/§6.1.

    // Project flow (docs/project-workflow-implementation.md §5). A project is a
    // folder holding exactly one active project file (`.kr32proj`/`.kr216proj`/
    // `.kr232proj`; a legacy `.krproj` is migration-only). `--project` names the
    // folder or the file. With no program named on the command line, the working
    // directory's v2 project file is discovered, which is what lets
    // `krdbg_demo --build` run from a project root.
    std::optional<krdbg::project::Project> project;
    std::optional<krdbg::project::MultiTargetProject> project_multi;
    krdbg::project::ProjectLocation project_location;
    if (!options.project_path.empty() && names_a_program(options)) {
        std::fprintf(stderr,
                     "krdbg: --project cannot be combined with --load, an "
                     "image, a kernel or a demo state\n");
        return 2;
    }
    if (options.project_path.empty() && !names_a_program(options)) {
        std::error_code code;
        const std::filesystem::path directory =
            std::filesystem::current_path(code);
        if (!code) {
            const krdbg::project::DiscoveryResult discovered =
                krdbg::project::discover_project(directory.generic_string());
            if (discovered.ok) {
                options.project_path = discovered.location.file;
            } else if (discovered.diagnostics.contains(
                           krdbg::project::DiagnosticCode::MultipleProjectFiles)) {
                print_project_diagnostics(discovered.diagnostics);
                return 2;
            }
        }
    }
    // Resolve the settings location before project validation so the active
    // user catalog overlay applies to the CLI --project validation too. The
    // workspace fallback needs the project root when one is being opened.
    std::string settings_workspace =
        options.source_root_set ? options.source_root : std::string{};
    // Interactive startup without a project or explicit workspace still needs a
    // writable last-resort settings location when the user profile is blocked
    // (for example a restricted terminal); use the current directory's
    // .krdbg/user-settings.json in that case. Headless/DAP runs and explicitly
    // configured workspaces keep the documented resolver chain unchanged.
    if (settings_workspace.empty() && options.project_path.empty() &&
        !options.headless && !options.dap && !options.http) {
        std::error_code cwd_code;
        const auto cwd = std::filesystem::current_path(cwd_code);
        if (!cwd_code) {
            settings_workspace = cwd.generic_string();
        }
    }
    std::optional<krdbg::settings_json::SettingsLocation> settings_location;
    if (!options.project_path.empty()) {
        // Read without a catalog first: v1 documents are recognizable that way,
        // and a v2 document's single target then selects its catalog for the full
        // validation (defaults applied, selections/optimization checked).
        const krdbg::project::LoadResult first =
            krdbg::project::load_project(options.project_path, nullptr);
        if (!first.ok && !first.multi_target) {
            print_project_diagnostics(first.diagnostics);
            return 2;
        }
        if (first.legacy) {
            // A direct CLI open of a v1 file never converts implicitly: the
            // migration prompt is the only conversion path (docs §5.2/§3.1).
            std::fprintf(
                stderr,
                "krdbg: project: %s is a legacy v1 .krproj; it must be "
                "converted interactively (open it in the window and choose "
                "one target); no automatic conversion is performed\n",
                first.location.file.c_str());
            return 2;
        }
        if (settings_workspace.empty()) {
            settings_workspace = first.location.root;
        }
        settings_location = krdbg::settings_json::resolve_settings_location(
            settings_path_inputs(options.settings_path, settings_workspace));
        host.set_settings_location(*settings_location);
        std::string chosen_target;
        if (first.multi_target) {
            std::string choice_error;
            const std::string required =
                options.lock_target || options.build_target_set
                    ? options.build_target
                    : std::string{};
            chosen_target = krdbg::project::choose_target_profile(
                first.multi_project, required, host.active_target(),
                &choice_error);
            if (chosen_target.empty()) {
                const std::string message =
                    choice_error.empty()
                        ? "the multi-target project has no selectable target"
                        : choice_error;
                std::fprintf(stderr, "krdbg: project: %s\n", message.c_str());
                return 2;
            }
        } else {
            chosen_target = first.project.target;
        }
        krdbg::TargetCatalog catalog;
        std::string catalog_error;
        host.set_catalog_project_root_override(first.location.root);
        if (!host.target_catalog(chosen_target, catalog,
                                 catalog_error)) {
            std::fprintf(stderr, "krdbg: project: %s\n",
                         catalog_error.c_str());
            return 2;
        }
        const krdbg::project::LoadResult loaded =
            krdbg::project::load_project(options.project_path, &catalog,
                                         chosen_target);
        if (!loaded.ok) {
            print_project_diagnostics(loaded.diagnostics);
            return 2;
        }
        project = loaded.project;
        project_location = loaded.location;
        if (loaded.multi_target) {
            project_multi = loaded.multi_project;
        }
        if (options.build_target_set &&
            options.build_target != project->target) {
            std::fprintf(
                stderr,
                "krdbg: project: --target %s conflicts with the project's "
                "target %s (%s)\n",
                options.build_target.c_str(), project->target.c_str(),
                project_location.file.c_str());
            return 2;
        }
        if (options.lock_target && options.build_target != project->target) {
            std::fprintf(
                stderr,
                "krdbg: project: this debugger is locked to '%s'; the project "
                "target is '%s' (%s)\n",
                options.build_target.c_str(), project->target.c_str(),
                project_location.file.c_str());
            return 2;
        }
        // The project selects the machine: no target fallback exists.
        options.build_target = project->target;
        options.build_target_set = true;
        // The project root is the debug source root and the project-settings
        // seed unless the user named a root explicitly.
        if (!options.source_root_set) {
            options.source_root = project_location.root;
        }
    } else if (options.build) {
        std::fprintf(stderr,
                     "krdbg: --build needs --project <folder-or-file> (or a "
                     "project file in the working directory)\n");
        return 2;
    }

    host.set_load_directory(options.source_root);
    // OPEN PROJECT's picker starts at the current project root when one was named
    // on the command line, else at the configured source root.
    host.set_project_directory(
        project.has_value() ? project_location.root : options.source_root);
    // An explicit `--target` (not a VM lock) only constrains the direct CLI
    // load: a later interactive load in krdbg_demo follows the loaded document.
    if (options.build_target_set && !options.lock_target) {
        host.set_startup_target(options.build_target);
    }
    // The workspace is a settings-fallback candidate when the user configured it
    // explicitly (--source-root or --project), or, for interactive no-project
    // startup, the current directory as a last resort when the profile paths
    // cannot be written. Headless/DAP and explicit-workspace runs are unchanged.
    // A named project already resolved it above (before catalog validation);
    // this is the non-project path.
    if (!settings_location.has_value()) {
        settings_location = krdbg::settings_json::resolve_settings_location(
            settings_path_inputs(options.settings_path, settings_workspace));
        host.set_settings_location(*settings_location);
    }
    const krdbg::settings_json::SettingsLocation& resolved_settings =
        *settings_location;
    if (resolved_settings.path.empty()) {
        std::fprintf(stderr,
                     "krdbg: settings: no user settings location; changes are "
                     "session-only\n");
    } else {
        std::fprintf(
            stderr, "krdbg: settings: using %s (%s)\n",
            resolved_settings.path.c_str(),
            krdbg::settings_json::settings_path_origin_name(
                resolved_settings.origin));
    }

    std::string project_seed;
    if (project.has_value()) {
        // `.krdbg/settings.json` discovery starts at the project root, not at an
        // image path inside its build tree.
        project_seed = project_location.root;
    } else if (!options.load_path.empty()) {
        project_seed = options.load_path;
    } else if (!options.kr232_program_path.empty()) {
        project_seed = options.kr232_program_path;
    } else if (!options.kr232_image.empty()) {
        project_seed = options.kr232_image;
    } else if (!options.kr216_image.empty()) {
        project_seed = options.kr216_image;
    } else if (!options.kr32_image.empty()) {
        project_seed = options.kr32_image;
    } else if (options.source_root_set) {
        project_seed = options.source_root;
    }
    host.set_project_seed_path(project_seed);
    // A `--project` run is an open project for the editor: the PROJECT/BUILD
    // toolbar entry and the editor's Save/build act on the same model the command
    // line validated. It is not added to the recents here (direct CLI load).
    if (project.has_value()) {
        host.set_open_project(*project, project_location,
                              project_multi.has_value() ? &*project_multi
                                                        : nullptr);
        host.set_catalog_project_root_override(std::string{});
    }

    std::string settings_error;
    if (!host.load_documents(settings_error)) {
        host.show_error("settings: " + settings_error);
    }
    // Before a load the active target is the command-line build target, the
    // image the command line names, or the target the user last selected. The
    // first two are authoritative; the last one is a persisted selection. After a
    // load the target switches to what the loaded program actually is.
    const auto command_line_image_target = [&options]() -> std::string {
        if (!options.kr232_image.empty() || !options.kr232_program_path.empty()) {
            return "kr232";
        }
        if (!options.kr216_image.empty()) {
            return "kr216";
        }
        if (!options.kr32_image.empty()) {
            return "kr32";
        }
        return {};
    };
    std::string startup_target = options.build_target_set
                                     ? options.build_target
                                     : command_line_image_target();
    const bool startup_target_authoritative = !startup_target.empty();
    if (startup_target.empty()) {
        startup_target = host.last_used_target();
    }
    if (startup_target_authoritative) {
        host.set_authoritative_target(startup_target);
    } else {
        host.set_active_target(startup_target);
    }
    if (!host.apply_layers(settings_error)) {
        host.show_error("settings: " + settings_error);
    }

    // Source roots for an adapter load: the command-line root plus the settings'
    // extra roots, unless the command line named a root itself.
    [[maybe_unused]] const auto configured_source_roots = [&host, &options]() {
        std::vector<std::string> roots{options.source_root};
        if (options.source_root_set) {
            return roots;
        }
        const krdbg::SettingsSnapshot live = host.settings_values();
        const auto found = live.values.find("dbg.source_roots");
        if (found != live.values.end()) {
            if (const auto* list =
                    std::get_if<std::vector<std::string>>(&found->second)) {
                for (const std::string& root : *list) {
                    if (!root.empty()) {
                        roots.push_back(root);
                    }
                }
            }
        }
        return roots;
    };

    // `dbg.stop_at_main` gates the automatic run into the loaded program,
    // including the kernel+user pair (which otherwise runs to the user entry and
    // would ignore the setting).
    [[maybe_unused]] const auto stop_at_main_enabled = [&host]() {
        const krdbg::SettingsSnapshot live = host.settings_values();
        const auto found = live.values.find("dbg.stop_at_main");
        if (found != live.values.end()) {
            if (const auto* flag = std::get_if<bool>(&found->second)) {
                return *flag;
            }
        }
        return true;
    };

    // `--set ID=VALUE` applies and persists one settings edit before any load.
    // A Target setting goes to the active target's section; a Shared setting to
    // the document's shared section.
    for (const std::string& assignment : options.set_values) {
        const std::size_t equals = assignment.find('=');
        if (equals == std::string::npos || equals == 0) {
            std::fprintf(stderr, "krdbg: --set needs ID=VALUE\n");
            return 2;
        }
        const std::string id = assignment.substr(0, equals);
        const std::string text = assignment.substr(equals + 1);
        const krdbg::SettingsSchema schema = host.settings_schema();
        const auto found = std::find_if(
            schema.settings.begin(), schema.settings.end(),
            [&id](const krdbg::SettingDescriptor& candidate) {
                return candidate.id == id;
            });
        if (found == schema.settings.end()) {
            std::fprintf(stderr, "krdbg: unknown setting '%s'\n", id.c_str());
            return 2;
        }
        krdbg::SettingValue value;
        std::string value_error;
        if (!parse_setting_value(*found, text, value, value_error)) {
            std::fprintf(stderr, "krdbg: --set %s: %s\n", id.c_str(),
                         value_error.c_str());
            return 2;
        }
        if (!host.set_setting(id, value, settings_error)) {
            std::fprintf(stderr, "krdbg: --set %s: %s\n", id.c_str(),
                         settings_error.c_str());
            return 2;
        }
    }

    std::unique_ptr<krdbg::DebugSession> session;
    krdbg::FakeTarget* fake_target = nullptr;
    std::optional<krdbg::ProgramInfo> real_program;
    std::string loaded_source;
    std::string loaded_image;
    std::string loaded_kernel;
    std::string loaded_program;
    std::uint64_t pending_initial_stop = 0;

    // A command-line image load knows its target before the adapter runs, so the
    // settings sections and the project file are switched first.
    [[maybe_unused]] const auto activate_for_load = [&host](const std::string& target,
                                           const std::string& path) {
        std::string error;
        if (!host.activate_target(target, path, error)) {
            std::fprintf(stderr, "krdbg: settings: %s\n", error.c_str());
            return false;
        }
        return true;
    };
#if defined(KRDBG_HAVE_KR32)
    if (!options.kr32_image.empty()) {
        if (!activate_for_load("kr32", options.kr32_image)) {
            return 1;
        }
        krdbg::kr32adapter::LoadedProgram loaded;
        krdbg::kr32adapter::Options adapter_options;
        adapter_options.source_roots = configured_source_roots();
        std::string error;
        if (!krdbg::kr32adapter::load_standalone(
                       options.kr32_image, adapter_options, loaded, error)) {
            std::fprintf(stderr, "krdbg: KR32 load failed: %s\n", error.c_str());
            return 1;
        } else {
            const std::string name =
                std::filesystem::path(options.kr32_image).filename().string();
            loaded_image = options.kr32_image;
            real_program = krdbg::ProgramInfo{
                options.kr32_image, name, loaded.target->pc(), true};
        }
        session = std::make_unique<krdbg::DebugSession>(
            std::move(loaded.target), loaded.info,
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
        // The first frame runs to main when the stop-at-main setting is on;
        // headless renders apply the same pending stop before drawing.
        pending_initial_stop =
            stop_at_main_enabled() ? first_line_of_main(session->info()) : 0;
    }
#endif
#if defined(KRDBG_HAVE_KR216)
    if (!session && !options.kr216_image.empty()) {
        if (!activate_for_load("kr216", options.kr216_image)) {
            return 1;
        }
        krdbg::kr216adapter::LoadedProgram loaded;
        krdbg::kr216adapter::Options adapter_options;
        adapter_options.source_roots = configured_source_roots();
        std::string error;
        if (!krdbg::kr216adapter::load_image(options.kr216_image,
                                             adapter_options, loaded, error)) {
            std::fprintf(stderr, "krdbg: kr216 load failed: %s\n",
                         error.c_str());
            return 1;
        }
        const std::string name =
            std::filesystem::path(options.kr216_image).filename().string();
        loaded_image = options.kr216_image;
        real_program = krdbg::ProgramInfo{
            options.kr216_image, name, loaded.target->pc(), true};
        session = std::make_unique<krdbg::DebugSession>(
            std::move(loaded.target), loaded.info,
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
        pending_initial_stop =
            stop_at_main_enabled() ? first_line_of_main(session->info()) : 0;
    }
#endif
#if defined(KRDBG_HAVE_KR232)
    if (!session && !options.kr232_image.empty()) {
        if (!activate_for_load("kr232", options.kr232_image)) {
            return 1;
        }
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = configured_source_roots();
        std::string error;
        if (!krdbg::kr232adapter::load_image(options.kr232_image,
                                             adapter_options, loaded, error)) {
            std::fprintf(stderr, "krdbg: kr232 load failed: %s\n",
                         error.c_str());
            return 1;
        }
        const std::string name =
            std::filesystem::path(options.kr232_image).filename().string();
        loaded_image = options.kr232_image;
        real_program = krdbg::ProgramInfo{
            options.kr232_image, name, loaded.target->pc(), true};
        // No reload callback: the adapter reloads from the image it loaded, so a
        // fresh target carries the same memory and the same computed entry.
        session = std::make_unique<krdbg::DebugSession>(
            std::move(loaded.target), loaded.info,
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
        pending_initial_stop =
            stop_at_main_enabled() ? first_line_of_main(session->info()) : 0;
    }
    if (!session && !options.kr232_kernel_path.empty() &&
        !options.kr232_program_path.empty()) {
        if (!activate_for_load("kr232", options.kr232_program_path)) {
            return 1;
        }
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = configured_source_roots();
        std::string error;
        if (!krdbg::kr232adapter::load_kernel(
                options.kr232_kernel_path, options.kr232_program_path,
                adapter_options, loaded, error)) {
            std::fprintf(stderr, "krdbg: kr232 kernel load failed: %s\n",
                         error.c_str());
            return 1;
        }
        loaded_kernel = options.kr232_kernel_path;
        loaded_program = options.kr232_program_path;
        loaded_image = options.kr232_program_path;
        const std::string name =
            std::filesystem::path(options.kr232_program_path).filename().string();
        real_program = krdbg::ProgramInfo{
            options.kr232_program_path, name, loaded.entry, true};
        session = std::make_unique<krdbg::DebugSession>(
            std::move(loaded.target), loaded.info,
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
        // The pair starts at the kernel entry with the user entry in R2. With
        // stop-at-main on, run until the user program is entered so the source
        // view is the program; with it off, stay at the kernel entry.
        if (stop_at_main_enabled() && loaded.entry != 0) {
            session->run_to_address(loaded.entry);
            real_program->entry = session->pc();
        }
    }
#endif
    if (!session) {
        auto target = std::make_unique<krdbg::FakeTarget>(
            !options.no_com, !options.no_video, options.display);
        fake_target = target.get();
        if (options.video16) {
            fake_target->video_source().set_mode(320, 180);
        }
        session = std::make_unique<krdbg::DebugSession>(
            std::move(target),
            std::optional<krdbg::DebugInfo>{krdbg::make_fake_debug_info()},
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
    }
    if (options.break_line > 0 && session != nullptr) {
        const krdbg::DebugInfo& info = session->info();
        const krdbg::SourceFile* source =
            info.sources.empty() ? nullptr : &info.sources.front();
        if (const krdbg::LineInfo* line = session->line_at(session->pc());
            line != nullptr) {
            for (const krdbg::SourceFile& candidate : info.sources) {
                if (candidate.id == line->source) {
                    source = &candidate;
                    break;
                }
            }
        }
        if (source != nullptr) {
            session->add_line_breakpoint(source->path, options.break_line);
        }
    }

    krdbg::DebuggerSurface surface(*session, host);
    surface.resize(1440, 900);

    // The load paths record main's first line instead of running to it: the
    // first frame does the bounded run, so a large image never blocks the window
    // from opening (M7.13). Headless renders run it before drawing.
    const auto apply_pending_stop = [&]() {
        if (pending_initial_stop == 0) {
            return;
        }
        const std::uint64_t target = pending_initial_stop;
        pending_initial_stop = 0;
        (void)session->run_to_address(target);
        if (surface.program_info().loaded) {
            krdbg::ProgramInfo info = surface.program_info();
            info.entry = session->pc();
            surface.set_program_info(std::move(info));
        }
    };

    std::unique_ptr<krdbg::host::BuildChain> build_chain;
    if (!toolchain_prefix.empty()) {
        krdbg::host::ToolchainPaths paths;
        std::string error;
        if (krdbg::host::discover_toolchain(toolchain_prefix, paths, error)) {
            paths.user_config_directory = host.user_config_directory();
            build_chain =
                std::make_unique<krdbg::host::BuildChain>(std::move(paths));
        } else if (!options.load_path.empty()) {
            std::fprintf(stderr, "krdbg: toolchain: %s\n", error.c_str());
            return 1;
        }
    }

    const auto set_program = [&surface](const std::string& path,
                                        const std::string& name,
                                        std::uint64_t entry) {
        surface.set_program_info(krdbg::ProgramInfo{path, name, entry, true});
        surface.resize(surface.width(), surface.height());
    };

    // The source roots for one adapter load: the configured roots plus the open
    // project's root when the loaded file lives under it (the command-line
    // source root is the launch cwd when a project was opened interactively).
    const auto roots_for_load = [&](const std::string& loaded_path) {
        std::vector<std::string> roots = configured_source_roots();
        const std::string& root = host.project_directory();
        if (!options.source_root_set && !root.empty() &&
            path_is_within(root, loaded_path) &&
            std::find(roots.begin(), roots.end(), root) == roots.end()) {
            roots.insert(roots.begin(), root);
        }
        return roots;
    };

    // Loads one image for a known target through that target's adapter. On
    // success the session's target is replaced, the program info is set and the
    // initial stop is armed; when the adapter rejects the image the previous
    // program stays exactly as it was (the adapter loads into temporaries).
    // `display_source` is the source file that produced the image, or empty for
    // an image/project load.
    const auto load_image_as = [&](const std::string& target_name,
                                   const std::string& image_path,
                                   const std::string& display_source,
                                   const std::vector<std::string>& source_roots,
                                   std::string& error) -> bool {
        if (host.target_locked() && !host.locked_target().empty() &&
            target_name != host.locked_target()) {
            error = "this debugger is locked to '" + host.locked_target() +
                    "'; cannot load a '" + target_name + "' image";
            return false;
        }
        if (target_name == "kr32") {
#if defined(KRDBG_HAVE_KR32)
            krdbg::kr32adapter::LoadedProgram loaded;
            krdbg::kr32adapter::Options adapter_options;
            adapter_options.source_roots = source_roots;
            if (!krdbg::kr32adapter::load_standalone(image_path, adapter_options,
                                                      loaded, error)) {
                return false;
            }
            session->replace_target(std::move(loaded.target), loaded.info);
#else
            error = "this build has no KR32 adapter";
            return false;
#endif
        } else if (target_name == "kr216") {
#if defined(KRDBG_HAVE_KR216)
            krdbg::kr216adapter::LoadedProgram loaded;
            krdbg::kr216adapter::Options adapter_options;
            adapter_options.source_roots = source_roots;
            if (!krdbg::kr216adapter::load_image(image_path, adapter_options,
                                                 loaded, error)) {
                return false;
            }
            session->replace_target(std::move(loaded.target), loaded.info);
#else
            error = "this build has no kr216 adapter";
            return false;
#endif
        } else if (target_name == "kr232") {
#if defined(KRDBG_HAVE_KR232)
            krdbg::kr232adapter::LoadedProgram loaded;
            krdbg::kr232adapter::Options adapter_options;
            adapter_options.source_roots = source_roots;
            if (!krdbg::kr232adapter::load_image(image_path, adapter_options,
                                                 loaded, error)) {
                return false;
            }
            session->replace_target(std::move(loaded.target), loaded.info);
#else
            error = "this build has no kr232 adapter";
            return false;
#endif
        } else {
            error = "unknown target '" + target_name + "'";
            return false;
        }
        pending_initial_stop =
            stop_at_main_enabled() ? first_line_of_main(session->info()) : 0;
        loaded_source = display_source;
        loaded_image = image_path;
        loaded_kernel.clear();
        loaded_program.clear();
        host.last_load_source = !display_source.empty();
        set_program(image_path,
                    std::filesystem::path(display_source.empty() ? image_path
                                                                 : display_source)
                        .filename()
                        .string(),
                    session->pc());
        return true;
    };

#if defined(KRDBG_HAVE_KR232)
    // Loads a kr232 kernel+user pair through kr232adapter::load_kernel. The pair
    // starts at the kernel entry with the user entry in R2; with stop-at-main on
    // the session runs to the user entry so the source pane shows the program
    // under debug, and with it off it stays at the kernel entry. Both images are
    // recorded so RESET reloads the pair. The adapter loads into temporaries, so
    // a rejected pair leaves the previous program untouched.
    const auto load_kr232_pair = [&](const std::string& kernel_path,
                                     const std::string& program_path,
                                     std::string& error) -> bool {
        if (host.target_locked() && !host.locked_target().empty() &&
            host.locked_target() != "kr232") {
            error = "this debugger is locked to '" + host.locked_target() +
                    "'; cannot load a kr232 kernel pair";
            return false;
        }
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = roots_for_load(program_path);
        if (!krdbg::kr232adapter::load_kernel(kernel_path, program_path,
                                              adapter_options, loaded, error)) {
            return false;
        }
        if (!host.activate_target("kr232", program_path, error)) {
            return false;
        }
        session->replace_target(std::move(loaded.target), loaded.info);
        loaded_kernel = kernel_path;
        loaded_program = program_path;
        loaded_image = program_path;
        loaded_source.clear();
        host.last_load_source = false;
        host.kernel_supported = true;
        pending_initial_stop = 0;
        std::uint64_t entry = loaded.entry;
        if (stop_at_main_enabled() && entry != 0) {
            session->run_to_address(entry);
            entry = session->pc();
        }
        set_program(program_path,
                    std::filesystem::path(program_path).filename().string(),
                    entry);
        return true;
    };
#endif

#if defined(KRDBG_HAVE_KR32) || defined(KRDBG_HAVE_KR216) || \
    defined(KRDBG_HAVE_KR232)
    const auto load_any = [&](const std::string& path, std::string& error) -> bool {
        if (path.empty()) {
            error = "empty load path";
            return false;
        }
        // A new load supersedes any earlier wait for external-build trust; the
        // superseded request is dropped rather than left to surface later.
        host.cancel_project_load();
        // Likewise a stale v1 migration prompt belongs to the previous attempt.
        host.cancel_legacy_migration();
        std::string lower = path;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char ch) {
                           return static_cast<char>(std::tolower(ch));
                       });
        const bool source = lower.ends_with(".c") ||
                            lower.ends_with(".cpp") ||
                            lower.ends_with(".cc") ||
                            lower.ends_with(".cxx") ||
                            lower.ends_with(".s");
        const bool project_file = krdbg::project::is_project_file_name(
            std::filesystem::path(path).filename().string());
        std::string image_path = path;

        // Which target does this load use? A project's own target is
        // authoritative (its extension only has to agree with it); a source uses
        // the selected/active target; an image its extension when the compiler
        // table knows it. The settings sections switch before the values read.
        const krdbg::SettingsSnapshot picked = host.settings_values();
        const auto picked_string = [&picked](std::string_view id) {
            const auto found = picked.values.find(std::string(id));
            if (found != picked.values.end()) {
                if (const auto* text = std::get_if<std::string>(&found->second)) {
                    return *text;
                }
            }
            return std::string{};
        };
        const auto selected_target = [&]() {
            if (host.target_locked() && !host.locked_target().empty()) {
                return host.locked_target();
            }
            // A source continued from the recents builds for the target recorded
            // on that row, even when the selector currently names another model.
            if (!host.load_target_hint_.empty()) {
                return host.load_target_hint_;
            }
            // An explicit startup `--target` (or a DAP launch target) selects the
            // build target for this startup load. Once the interactive window
            // owns the session that pin is cleared and the active target — which
            // follows every loaded image/project — decides, so krdbg_demo's
            // selector tracks the loaded machine as documented.
            if (!host.startup_target_value().empty()) {
                return host.startup_target_value();
            }
            if (!host.active_target().empty()) {
                return host.active_target();
            }
            std::string picked_target = picked_string("cc.target");
            if (picked_target.empty()) {
                picked_target = options.build_target;
            }
            return picked_target;
        };
        std::string target_name;
        if (project_file) {
            // LOAD accepts a v2 project document. The document is resolved first,
            // without touching the session, so an external build command this
            // session has not trusted reaches the surface's confirmation card
            // instead of running: nothing is opened, built or loaded until
            // TRUST & RUN. A legacy `.krproj` is never converted implicitly; the
            // pending migration prompt is how it moves to v2.
            const krdbg::project::LoadResult resolved =
                krdbg::project::load_project(path, nullptr);
            if (!resolved.ok && !resolved.multi_target) {
                error = krdbg::project::first_project_error(
                    resolved.diagnostics);
                if (error.empty()) {
                    error = "cannot load project " + path;
                }
                return false;
            }
            if (resolved.legacy) {
                host.begin_legacy_migration(resolved.location.file,
                                            resolved.legacy_project, error);
                return false;
            }
            // Select the v2 target, or the v3 profile a locked host / explicit
            // `--target` requires, else the recorded/active target when
            // profiled, else the first profile. There is no fallback to another
            // machine for a required target.
            const std::string required = host.required_load_target();
            std::string selected;
            if (resolved.multi_target) {
                const std::string preferred =
                    !host.load_target_hint_.empty()
                        ? host.load_target_hint_
                        : host.active_target();
                std::string choice_error;
                selected = krdbg::project::choose_target_profile(
                    resolved.multi_project, required, preferred, &choice_error);
                if (selected.empty()) {
                    error = choice_error.empty()
                                ? "the multi-target project has no selectable "
                                  "target"
                                : choice_error;
                    return false;
                }
            } else {
                selected = resolved.project.target;
            }
            if (!required.empty() && required != selected) {
                error = host.target_conflict_message(selected);
                return false;
            }
            krdbg::TargetCatalog catalog;
            std::string catalog_error;
            if (!host.target_catalog(selected, catalog,
                                     catalog_error)) {
                error = catalog_error;
                return false;
            }
            const krdbg::project::LoadResult loaded =
                krdbg::project::load_project(path, &catalog, selected);
            if (!loaded.ok) {
                error = krdbg::project::first_project_error(loaded.diagnostics);
                if (error.empty()) {
                    error = "cannot load project " + path;
                }
                return false;
            }
            target_name = loaded.project.target;
            if (build_chain == nullptr) {
                error = "loading a project needs --toolchain <krc-install-prefix> "
                        "or KRDBG_KRC_PREFIX";
                return false;
            }
            const krdbg::project::Project& loaded_project = loaded.project;
            const krdbg::project::ProjectLocation& location = loaded.location;
            const bool external = loaded_project.build.has_value();
            const bool external_confirmed =
                !external || options.trust_external_build ||
                host.external_build_trusted(location.root);
            if (external && !external_confirmed) {
                // Resolve the argv the user is about to trust; the host stores
                // the waiting load and refuses it until confirm_project_load().
                krdbg::ProjectExternalBuild command;
                std::string resolve_error;
                if (!host.project_external_build(loaded_project, location,
                                                 command, resolve_error)) {
                    error = resolve_error.empty()
                                ? "cannot resolve the project's external build "
                                  "command"
                                : resolve_error;
                    return false;
                }
                if (!command.available || command.argv.empty()) {
                    error = "the project declares no runnable external build "
                            "command";
                    return false;
                }
                host.record_pending_project_load(path, loaded_project, location,
                                                 target_name, command);
                error = "the external build command has not been trusted in this "
                        "session";
                return false;
            }
            // The document is loadable and trusted: make it the open project and
            // build the project's own target. A native build whose link fails is
            // not retried on another machine; the kr232 standard->full runtime
            // retry is catalog metadata inside the builder. Recents are recorded
            // only once the load has succeeded (a failed build changes none).
            if (loaded.multi_target) {
                host.adopt_multi_project(loaded.multi_project, loaded_project,
                                         location, false);
            } else {
                host.adopt_project(loaded_project, location, false);
            }
            if (!host.activate_target(target_name, location.root, error)) {
                return false;
            }
            krdbg::host::ProjectBuildOptions build_options;
            build_options.target = target_name;
            build_options.config = "debug";
            build_options.source_root = location.root;
            build_options.gc_sections = project_gc_sections_setting(
                host.settings_values(), host.active_target(), target_name);
            build_options.external_command_confirmed = external_confirmed;
            const krdbg::host::ProjectBuilder builder(build_chain->paths());
            const krdbg::host::ProjectBuildResult built = builder.build(
                loaded_project, location, build_options,
                krdbg::host::ProjectBuildMode::Auto);
            if (!built.ok) {
                error = built.error;
                if (error.empty() && built.plan.diagnostics.has_errors()) {
                    error = krdbg::project::first_project_error(
                        built.plan.diagnostics);
                }
                if (error.empty()) {
                    error = "the " + target_name + " project build failed";
                }
                if (!built.log.empty()) {
                    error += "\n" + built.log;
                }
                return false;
            }
            image_path = built.image.generic_string();
            // A selected kr232 boot kernel builds and loads the kernel+user pair;
            // the program image is the user program, the kernel is its loader.
#if defined(KRDBG_HAVE_KR232)
            if (!built.kernel.empty()) {
                if (!load_kr232_pair(built.kernel.generic_string(), image_path,
                                     error)) {
                    return false;
                }
                host.note_recent(krdbg::RecentEntryKind::Project, location.file,
                                 target_name);
                return true;
            }
#endif
            if (!load_image_as(target_name, image_path, "",
                               roots_for_load(image_path), error)) {
                return false;
            }
            host.note_recent(krdbg::RecentEntryKind::Project, location.file,
                             target_name);
            return true;
        }
        if (source) {
            target_name = selected_target();
        } else if (const auto named = krc::target::target_for_extension(
                       std::filesystem::path(lower).extension().string());
                   named.has_value()) {
            // One table, owned by the compiler: a new VM needs no row here, and
            // an unknown suffix falls back to the selected target.
            target_name = std::string(krc::target::get_target(*named).name);
        } else {
            target_name = selected_target();
        }
        if (!krdbg::is_supported_target(target_name)) {
            error = "unsupported target '" + target_name +
                    "' (this debugger builds and loads " +
                    krdbg::supported_targets_text() + ")";
            return false;
        }
        if (host.target_locked() && !host.locked_target().empty() &&
            target_name != host.locked_target()) {
            error = "this debugger is locked to '" + host.locked_target() +
                    "'; cannot load a '" + target_name + "' image";
            return false;
        }
        if (!host.activate_target(target_name, path, error)) {
            return false;
        }

        const krdbg::SettingsSnapshot live = host.settings_values();
        const auto setting_string = [&live](std::string_view id,
                                            std::string fallback) {
            const auto found = live.values.find(std::string(id));
            if (found != live.values.end()) {
                if (const auto* text = std::get_if<std::string>(&found->second)) {
                    return *text;
                }
            }
            return fallback;
        };
        const auto setting_bool = [&live](std::string_view id, bool fallback) {
            const auto found = live.values.find(std::string(id));
            if (found != live.values.end()) {
                if (const auto* flag = std::get_if<bool>(&found->second)) {
                    return *flag;
                }
            }
            return fallback;
        };
        const auto setting_list = [&live](std::string_view id) {
            std::vector<std::string> roots;
            const auto found = live.values.find(std::string(id));
            if (found != live.values.end()) {
                if (const auto* list =
                        std::get_if<std::vector<std::string>>(&found->second)) {
                    roots = *list;
                }
            }
            return roots;
        };
        std::vector<std::string> source_roots = roots_for_load(path);
        if (source) {
            if (build_chain == nullptr) {
                error = "source loading needs --toolchain <krc-install-prefix> "
                        "or KRDBG_KRC_PREFIX";
                return false;
            }
            krdbg::host::BuildOptions build_options;
            build_options.target = target_name;
            // The family default is -O2 for every target; a user or project
            // value overrides it.
            build_options.optimization = setting_string("cc.optimization", "-O2");
            // Settings the dialog shows must be the settings the compiler sees;
            // anything not passed here would be a control nobody reads.
            build_options.defines = setting_list("cc.defines");
            build_options.include_paths = setting_list("cc.include_paths");
            build_options.base = setting_string("ld.base", build_options.base);
            build_options.entry = setting_string("ld.entry", build_options.entry);
            build_options.map = setting_bool("ld.map", false);
            // `ld.gc_sections` is on by default for kr216 and kr232; the
            // setting value, including a user's false, is the explicit override.
            build_options.gc_sections =
                setting_bool("ld.gc_sections", target_name == "kr216" ||
                                                   target_name == "kr232");
            build_options.listing = setting_bool("as.listing", false);
            build_options.source_root =
                options.source_root_set
                    ? options.source_root
                    : (source_roots.empty() ? options.source_root
                                            : source_roots.front());
            // A single-source build has no project document; its workspace or
            // source root carries the optional project catalog overlay.
            build_options.project_overlay_root = build_options.source_root;
            const krdbg::host::BuildResult built =
                build_chain->build(path, build_options);
            if (!built.ok) {
                error = built.error;
                if (!built.log.empty()) {
                    error += "\n" + built.log;
                }
                return false;
            }
            image_path = built.image.string();
        }

        if (!load_image_as(target_name, image_path,
                           source ? path : std::string{}, source_roots,
                           error)) {
            return false;
        }
        // Only a successful interactive source/image load records; the CLI
        // startup phase and DAP/headless runs keep recents writes off, so
        // note_recent is a no-op for them.
        if (source) {
            host.note_recent(krdbg::RecentEntryKind::Source, path, target_name);
        } else if (krdbg::infer_recent_kind(image_path) ==
                   krdbg::RecentEntryKind::Image) {
            // Only a target image (`.kr32`/`.kr216`/`.kr232`) is a recordable
            // image recent; a custom-named external artifact is not.
            host.note_recent(krdbg::RecentEntryKind::Image, image_path,
                             target_name);
        }
        return true;
    };
#else
    const auto load_any = [](const std::string&, std::string& error) {
        error = "this build has no VM adapter";
        return false;
    };
#endif
    host.load_callback = load_any;
    host.reload_callback = [&](std::string& error) {
#if defined(KRDBG_HAVE_KR232)
        if (!loaded_kernel.empty() && !loaded_program.empty()) {
            return load_kr232_pair(loaded_kernel, loaded_program, error);
        }
#endif
        if (!loaded_source.empty()) {
            return load_any(loaded_source, error);
        }
        if (!session->restart(error)) {
            return false;
        }
        set_program(loaded_image, std::filesystem::path(loaded_image).filename().string(),
                    session->pc());
        return true;
    };
#if defined(KRDBG_HAVE_KR232)
    host.kernel_callback = [&](std::string& error) {
        if (loaded_kernel.empty() || loaded_program.empty()) {
            error = "no kernel pair is loaded";
            return false;
        }
        return load_kr232_pair(loaded_kernel, loaded_program, error);
    };
    if (!loaded_kernel.empty()) {
        host.kernel_supported = true;
    }
#endif

    // Build & Debug's load step: the image of the cached build, or the kr232
    // kernel+user pair when the build selected a boot kernel. Loading uses the
    // same adapter path as LOAD/RESET, so a rejected image leaves the previous
    // program loaded.
    host.load_build_callback =
        [&](const krdbg::project::Project& loaded_project,
            const krdbg::project::ProjectLocation& location,
            const krdbg::host::ProjectBuildResult& built,
            std::string& error) -> bool {
        (void)location;
        if (!built.ok || built.image.empty()) {
            error = "the build has no loadable image";
            return false;
        }
        const std::string image = built.image.generic_string();
        const std::string target = built.plan.target.empty()
                                       ? loaded_project.target
                                       : built.plan.target;
#if defined(KRDBG_HAVE_KR232)
        if (!built.kernel.empty()) {
            return load_kr232_pair(built.kernel.generic_string(), image,
                                   error);
        }
#endif
        // The built target is the project's target; make it the active settings
        // target before the adapter load, then load the single image.
        if (!host.activate_target(target, image, error)) {
            return false;
        }
        return load_image_as(target, image, "", roots_for_load(image), error);
    };

    // Project build/load (CLI contract, docs §8): `--build` builds the project's
    // single target and loads the result; without it the existing image is
    // loaded. A kr232 project with a selected boot kernel loads the kernel+user
    // pair. The project's target is authoritative; there is no fallback target.
    std::string startup_kernel;
    if (project.has_value()) {
        krdbg::host::ToolchainPaths project_paths;
        bool have_toolchain = false;
        std::string toolchain_failure;
        if (build_chain != nullptr) {
            project_paths = build_chain->paths();
            have_toolchain = true;
        } else if (!toolchain_prefix.empty()) {
            have_toolchain = krdbg::host::discover_toolchain(
                toolchain_prefix, project_paths, toolchain_failure);
        }
        if (have_toolchain) {
            project_paths.user_config_directory = host.user_config_directory();
        }
        krdbg::host::ProjectBuildOptions build_options;
        build_options.target = options.build_target;
        build_options.source_root = options.source_root_set
                                        ? options.source_root
                                        : project_location.root;
        build_options.gc_sections = project_gc_sections_setting(
            host.settings_values(), host.active_target(), options.build_target);
        build_options.external_command_confirmed =
            options.trust_external_build;
        if (options.build) {
            if (!have_toolchain) {
                std::fprintf(
                    stderr,
                    "krdbg: project builds need a toolchain: %s (pass "
                    "--toolchain <prefix> or set KRDBG_KRC_PREFIX)\n",
                    toolchain_failure.empty()
                        ? "krc/krld and the sysroot were not found"
                        : toolchain_failure.c_str());
                return 1;
            }
            const krdbg::host::ProjectBuilder builder(project_paths);
            // Auto: the project's trusted external command when it declares one,
            // otherwise the native catalog-driven build.
            const krdbg::host::ProjectBuildResult built =
                builder.build(*project, project_location, build_options,
                              krdbg::host::ProjectBuildMode::Auto);
            if (!built.ok) {
                print_project_diagnostics(built.plan.diagnostics);
                std::fprintf(stderr, "krdbg: project build failed: %s\n",
                             built.error.c_str());
                if (!built.log.empty()) {
                    std::fprintf(stderr, "%s", built.log.c_str());
                }
                return 1;
            }
            options.load_path = built.image.string();
            startup_kernel = built.kernel.empty()
                                 ? std::string{}
                                 : built.kernel.string();
            std::printf("project: built %s %s\n", options.build_target.c_str(),
                        built.image.generic_string().c_str());
        } else {
            const std::string relative =
                project->build.has_value()
                    ? project->build->image
                    : krdbg::project::resolve_output(*project,
                                                     project_location.root);
            const std::string image = krdbg::project::resolve_relative_path(
                project_location.root, relative);
            std::error_code code;
            if (image.empty() ||
                !std::filesystem::exists(image, code) || code) {
                std::fprintf(stderr,
                             "krdbg: project: no image at %s for target %s; "
                             "pass --build\n",
                             image.c_str(), options.build_target.c_str());
                return 1;
            }
            options.load_path = image;
            // Load-only kernel project: the kernel artifact is the builder's
            // deterministic plan path `<build_root>/<target>/debug/kernel/
            // <item>.<target>`; when the catalog selects a boot item and that
            // file exists, load the existing pair instead of the bare user image.
            if (!project->build.has_value()) {
                krdbg::TargetCatalog catalog;
                std::string catalog_error;
                if (host.target_catalog(project->target, catalog,
                                        catalog_error)) {
                    for (const krdbg::TargetCatalogGroup& group :
                         catalog.groups) {
                        if (group.section != "boot") {
                            continue;
                        }
                        for (const std::string& item_id :
                             project->selections.for_group(group.id)) {
                            const std::string kernel =
                                krdbg::project::resolve_relative_path(
                                    project_location.root,
                                    krdbg::project::resolve_build_root(
                                        *project) +
                                        "/" + project->target +
                                        "/debug/kernel/" + item_id + "." +
                                        project->target);
                            std::error_code kernel_code;
                            if (!kernel.empty() &&
                                std::filesystem::is_regular_file(
                                    kernel, kernel_code) &&
                                !kernel_code) {
                                startup_kernel = kernel;
                            } else {
                                std::fprintf(
                                    stderr,
                                    "krdbg: project: no kernel image at %s; "
                                    "pass --build\n",
                                    kernel.c_str());
                                return 1;
                            }
                        }
                    }
                }
            }
        }
    }

    if (!options.load_path.empty()) {
        std::string error;
        bool loaded = false;
#if defined(KRDBG_HAVE_KR232)
        if (!startup_kernel.empty()) {
            loaded = load_kr232_pair(startup_kernel, options.load_path, error);
        } else
#endif
        {
            loaded = load_any(options.load_path, error);
        }
        if (!loaded) {
            std::fprintf(stderr, "krdbg: load failed: %s\n", error.c_str());
            return 1;
        }
    }
    if (options.reset) {
        std::string error;
        if (!host.reload(error)) {
            std::fprintf(stderr, "krdbg: reset failed: %s\n", error.c_str());
            return 1;
        }
    }
    if (options.no_stop_at_main) {
        pending_initial_stop = 0;
    }

    if (real_program.has_value()) {
        surface.set_program_info(*real_program);
    } else if (options.loaded) {
        surface.set_program_info(
            krdbg::ProgramInfo{"examples/fake/main.c", "fake.kr32", 0x1000, true});
    }

    // The DAP front end (PLAN.md M6.6.1, docs/dap.md). It runs after every
    // command-line/project load, so the session, the source roots, the toolchain
    // and the settings are exactly the GUI's; a launch request that names a
    // program reuses load_any, which is the debugger's single load path (the
    // same one --load, --project and the LOAD dialog use). --dap owns stdout: no
    // frame is rendered and no demo status line is printed, so the stream stays
    // a protocol stream.
    if (options.dap || options.http) {
        const bool preloaded =
            !options.load_path.empty() ||
            !options.kr32_image.empty() || !options.kr216_image.empty() ||
            !options.kr232_image.empty() ||
            !options.kr232_kernel_path.empty();
        krdbg::dap::ServerConfig dap_config;
        dap_config.preloaded = preloaded;
        dap_config.source_roots = configured_source_roots();
        dap_config.initial_stop = apply_pending_stop;
        dap_config.launch =
            [&](const krdbg::dap::LaunchRequest& request,
                krdbg::dap::LaunchResult& result, std::string& error) {
                std::string path;
                if (!request.program.empty()) {
                    path = request.program;
                } else if (!request.source.empty()) {
                    path = request.source;
                } else if (!request.project.empty()) {
                    path = request.project;
                }
                if (!path.empty()) {
                    if (!request.target.empty()) {
                        if (!krdbg::is_supported_target(request.target)) {
                            error = "unsupported target '" + request.target +
                                    "' (expected " +
                                    krdbg::supported_targets_text() + ")";
                            return false;
                        }
                        options.build_target = request.target;
                        options.build_target_set = true;
                    }
                    if (!request.source_root.empty()) {
                        options.source_root = request.source_root;
                        options.source_root_set = true;
                    }
                    // A launch target is explicit for this launch only: a project
                    // whose target disagrees is a conflict, never a fallback.
                    const std::string saved_startup = host.startup_target_value();
                    if (!request.target.empty()) {
                        host.set_startup_target(request.target);
                    }
                    const bool launched = load_any(path, error);
                    host.set_startup_target(saved_startup);
                    if (!launched) {
                        return false;
                    }
                    result.loaded = true;
                    result.program_path = path;
                    result.program_name =
                        std::filesystem::path(path).filename().string();
                    // The server applies the initial stop (run-to-main) at
                    // configurationDone; a stopAtEntry launch means entry is
                    // where the client wants to start, so drop the pending run.
                    if (request.stop_at_entry) {
                        pending_initial_stop = 0;
                    }
                    return true;
                }
                if (!preloaded) {
                    error =
                        "launch names no program (program, source or project) "
                        "and the command line loaded none";
                    return false;
                }
                return true;
            };
        if (options.http) {
            std::string token = environment_value("KRDBG_HTTP_TOKEN");
            if (token.empty()) {
                token = generated_http_token();
            }
            krdbg::http::ServerConfig http_config;
            http_config.frontend = std::move(dap_config);
            http_config.port = static_cast<std::uint16_t>(options.http_port);
            http_config.token = std::move(token);
            http_config.allow_writes = options.http_allow_writes;
            http_config.viewer = !options.no_viewer;
            std::unique_ptr<HttpViewer> viewer;
            if (http_config.viewer) {
                viewer = std::make_unique<HttpViewer>(*session);
                http_config.idle_tick = [viewer = viewer.get()]() {
                    viewer->tick();
                };
            }
            return krdbg::http::serve(*session, std::move(http_config));
        }
        return krdbg::dap::serve_stdio(*session, std::move(dap_config));
    }

    // From here on the interactive window owns the session: opens, edits,
    // successful source/image loads and Build & Debug may now record recents.
    // The direct command-line load phase above never recorded; DAP returned
    // before this and headless renders never enable writes (docs §3.1/§6.1).
    if (!options.headless && !options.dap && !options.http) {
        // The startup `--target` no longer pins later interactive loads: the
        // krdbg_demo selector follows whatever document the user opens next.
        host.set_startup_target("");
        host.set_recent_writes_enabled(true);
    }

    if (options.error) {
        surface.set_error("could not load examples/fake/fake.kr32");
    }
    if (options.com && fake_target != nullptr) {
        fake_target->com().reset();
        fake_target->com().push_output("hello\nworld\n");
    }
    for (const auto& [x, y] : options.clicks) {
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::MouseDown;
        event.x = x;
        event.y = y;
        surface.handle_event(event);
    }
    if (options.settings) {
        const krdbg::Rect gear = surface.layout().toolbar_gear;
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::MouseDown;
        event.x = gear.x + gear.width / 2;
        event.y = gear.y + gear.height / 2;
        surface.handle_event(event);
    }
    if (options.context) {
        const krdbg::Rect source = surface.layout().source;
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::MouseDown;
        event.button = 1;
        event.x = source.x + 120;
        event.y = source.y + 28 + 3 * 16 + 8;
        surface.handle_event(event);
    }
    if (options.tooltip) {
        const krdbg::Rect state = surface.layout().state;
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::MouseMove;
        event.x = state.x + 20;
        event.y = state.y + 28 + 3 * 16 + 8;
        surface.handle_event(event);
    }
    if (options.variables) {
        const krdbg::Rect variables = surface.layout().variables;
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::MouseDown;
        event.x = variables.x + 20;
        event.y = variables.y + 28 + 4 * 16 + 8;
        surface.handle_event(event);
    }
    if (options.running) {
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::KeyDown;
        event.key = krdbg::platform::key::F5;
        surface.handle_event(event);
    }
    if (options.run_instructions > 0) {
        // A scripted run, so a screenshot can show the committed frame or a
        // populated stack without anyone pressing RUN.
        apply_pending_stop();
        for (;;) {
            const krdbg::StopResult result =
                session->run(static_cast<std::uint64_t>(options.run_instructions));
            if (result.kind != krdbg::StopKind::Budget || result.message != "sleep") {
                break;
            }
        }
        options.loaded = true;
    }
    if (options.video) {
        const krdbg::Rect video = surface.layout().toolbar_video;
        krdbg::platform::Event event;
        event.kind = krdbg::platform::Event::Kind::MouseDown;
        event.x = video.x + video.width / 2;
        event.y = video.y + video.height / 2;
        surface.handle_event(event);
    }

    if (options.headless) {
        apply_pending_stop();
        for (int index = 0; index < options.ticks; ++index) {
            surface.tick();
        }
        if (options.print_status) {
            std::printf("status: %s\n", surface.status_text().c_str());
        }
        if (options.dump_memory) {
            std::printf("%s\n", surface.memory_summary_text().c_str());
        }
        krdbg::Canvas canvas(surface.width(), surface.height());
        surface.render(canvas);
        std::printf("frame hash %016llX %dx%d\n",
                    static_cast<unsigned long long>(canvas.hash()), canvas.width(),
                    canvas.height());
        if (!options.screenshot.empty() && !canvas.write_ppm(options.screenshot)) {
            std::fprintf(stderr, "krdbg: cannot write %s\n", options.screenshot.c_str());
            return 1;
        }
        return 0;
    }

    if (options.dump_memory) {
        std::printf("%s\n", surface.memory_summary_text().c_str());
    }

    std::unique_ptr<krdbg::platform::IWindow> window =
        krdbg::platform::create_window();
    if (!window->create("krdbg", surface.width(), surface.height())) {
        std::fprintf(stderr, "krdbg: cannot create the platform window\n");
        return 1;
    }

    bool running = true;
    int rendered = 0;
    int canvas_width = 0;
    int canvas_height = 0;
    std::string last_window_title;
    std::unique_ptr<krdbg::Canvas> canvas;
    // Project builds run synchronously on this thread. The surface asks for a
    // repaint after each compiler/linker progress line; use the frame canvas so
    // the highlighted action and BUILD LOG update while the command runs.
    surface.set_repaint_callback([&]() {
        if (canvas == nullptr) {
            return;
        }
        surface.render(*canvas);
        window->present(*canvas);
    });
    while (running) {
        // The title follows the active target and the last loaded image, so a
        // LOAD or a target switch renames the window without reopening it. The
        // path is absolute: two images with the same filename are still
        // distinguishable.
        const std::string title = window_title(host.active_target(), loaded_image);
        if (title != last_window_title) {
            window->set_title(title);
            last_window_title = title;
        }
        krdbg::platform::Event event;
        while (window->poll(event)) {
            if (!surface.handle_event(event)) {
                running = false;
                break;
            }
        }
        if (!running) {
            break;
        }
        if (canvas == nullptr || canvas_width != surface.width() ||
            canvas_height != surface.height()) {
            canvas_width = surface.width();
            canvas_height = surface.height();
            canvas = std::make_unique<krdbg::Canvas>(canvas_width, canvas_height);
        }
        apply_pending_stop();
        surface.tick();
        surface.render(*canvas);
        window->present(*canvas);
        ++rendered;
        if (options.frames > 0 && rendered >= options.frames) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    window->destroy();
    return 0;
}

std::vector<std::string> command_arguments(const DebugOptions& options,
                                           std::string_view image_flag) {
    std::vector<std::string> words;
    if (!options.image.empty()) {
        words.emplace_back(image_flag);
        words.push_back(options.image);
    }
    if (!options.target.empty()) {
        words.emplace_back("--target");
        words.push_back(options.target);
    }
    if (options.target_locked) {
        words.emplace_back("--lock-target");
    }
    if (!options.load.empty()) {
        words.emplace_back("--load");
        words.push_back(options.load);
    }
    if (!options.toolchain.empty()) {
        words.emplace_back("--toolchain");
        words.push_back(options.toolchain);
    }
    if (options.source_root_set && !options.source_root.empty()) {
        words.emplace_back("--source-root");
        words.push_back(options.source_root);
    }
    if (options.break_line > 0) {
        words.emplace_back("--break-line");
        words.push_back(std::to_string(options.break_line));
    }
    if (options.instructions > 0) {
        words.emplace_back("--run");
        words.push_back(std::to_string(options.instructions));
    }
    if (options.frames > 0) {
        words.emplace_back("--frames");
        words.push_back(std::to_string(options.frames));
    }
    if (options.headless) {
        words.emplace_back("--headless");
    }
    if (options.no_stop_at_main) {
        words.emplace_back("--no-stop-at-main");
    }
    if (options.print_status) {
        words.emplace_back("--print-status");
    }
    if (options.dap) {
        words.emplace_back("--dap");
    }
    if (options.http) {
        words.emplace_back("--http");
        words.push_back(std::to_string(options.http_port));
    }
    if (options.no_viewer) {
        words.emplace_back("--no-viewer");
    }
    if (options.http_allow_writes) {
        words.emplace_back("--http-allow-writes");
    }
    return words;
}

namespace {

bool is_toolchain(const std::filesystem::path& directory) {
    std::error_code error;
#if defined(_WIN32)
    const auto tool = [&](const std::filesystem::path& base) {
        return std::filesystem::exists(base / "krc.exe", error) &&
               std::filesystem::exists(base / "krld.exe", error);
    };
#else
    const auto tool = [&](const std::filesystem::path& base) {
        return std::filesystem::exists(base / "krc", error) &&
               std::filesystem::exists(base / "krld", error);
    };
#endif
    return (tool(directory / "bin") || tool(directory)) &&
           std::filesystem::exists(directory / "share" / "krc" / "sysroot", error);
}

}  // namespace

std::string default_toolchain_prefix() {
    const std::filesystem::path directory = krdbg::platform::executable_directory();
    if (directory.empty()) {
        return {};
    }
    for (const std::filesystem::path& candidate : {directory, directory.parent_path()}) {
        if (is_toolchain(candidate)) {
            return candidate.lexically_normal().string();
        }
    }
    return {};
}

std::string project_root() {
    const std::filesystem::path directory = krdbg::platform::executable_directory();
    if (directory.empty()) {
        return {};
    }
    // A released prefix has bin/ beside share/krc/sysroot and keeps its
    // source trees under that same root (examples/, runtime/, kros/). Prefer
    // the prefix that owns the running executable so `kr32 dbg` resolves
    // release-relative debug paths without requiring the caller's cwd.
    std::error_code error;
    std::filesystem::path prefix = directory;
    for (int depth = 0; depth < 8; ++depth) {
        if (is_toolchain(prefix)) {
            return prefix.lexically_normal().string();
        }
        if (!prefix.has_parent_path() || prefix.parent_path() == prefix) {
            break;
        }
        prefix = prefix.parent_path();
    }
    std::filesystem::path candidate = directory;
    for (int depth = 0; depth < 8; ++depth) {
        if (std::filesystem::exists(candidate / "CMakePresets.json", error) ||
            std::filesystem::exists(candidate / "migration.md", error)) {
            return candidate.string();
        }
        if (!candidate.has_parent_path() || candidate.parent_path() == candidate) {
            break;
        }
        candidate = candidate.parent_path();
    }
    return directory.string();
}

}  // namespace krdbg::embed
