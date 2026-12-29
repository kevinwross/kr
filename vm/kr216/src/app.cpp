#include "commands.h"

#include <krcm/app/app.h>
#include <krcm/app/reader.h>

#include <cstdio>
#include <vector>

#if defined(KR216_WITH_DEBUGGER)
#include "krdbg/embed.h"
#endif

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <krcm/presenter/content.h>

#include "vm_run.h"

namespace {

// Reads a file for an input option; the message is the one the driver prints.
bool read_input_file(const std::string& path, std::string& text, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open " + path;
        return false;
    }
    std::string raw((std::istreambuf_iterator<char>(input)),
                     std::istreambuf_iterator<char>());
    text.clear();
    text.reserve(raw.size());
    for (std::size_t index = 0; index < raw.size(); ++index) {
        if (raw[index] == '\r' && index + 1 < raw.size() && raw[index + 1] == '\n') {
            continue;  // CRLF becomes LF below through the \n
        }
        text.push_back(raw[index]);
    }
    return true;
}

krcm::app::Result out_of_range(std::string_view name, std::string_view value) {
    return {false, "invalid value for '" + std::string(name) + "': '" + std::string(value) +
                       "' (out of range: at most 65535)"};
}

// The presentation font scale is the krdbg DISPLAY scale (default 130%, range
// 50-200%); the package clamps, but a command line gets a named refusal instead
// of a silent clamp so a typo does not change the picture quietly.
krcm::app::Result display_font_scale_out_of_range(std::string_view value) {
    return {false, "invalid value for '--display-font-scale': '" + std::string(value) +
                       "' (out of range: " +
                       std::to_string(krcm::presenter::kMinFontScale) + ".." +
                       std::to_string(krcm::presenter::kMaxFontScale) + ")"};
}

struct DebuggerOptions {
    std::string load;
    std::string toolchain;
    std::string source_root;
    bool source_root_set = false;
    long break_line = 0;
    long instructions = 0;
    long frames = 0;
    bool headless = false;
    bool no_stop_at_main = false;
    bool print_status = false;
    bool dap = false;
    bool http = false;
    std::uint64_t http_port = 0;
    bool no_viewer = false;
    bool http_allow_writes = false;
};
class Kr216App final : public krcm::app::App {
public:
    krcm::app::Result configure(krcm::app::Reader& reader) override {
        command_ = std::string(reader.command());
        image_path_ = std::string(reader.image());
        read_debugger_options(reader);
        if (command_ == "dbg") {
            return {};
        }
        if (command_ == "vm") {
            return configure_vm(reader);
        }
        (void)reader.texts("--dump");
        return {};
    }

    krcm::app::Stop run(const krcm::app::RunContext& context) override {
        stats_ = {};
        if (command_ == "vm") {
            return kr216::run_image(options_, context, stats_);
        }
        if (command_ == "dbg") {
            return run_debugger();
        }
        if (command_ == "dis") {
            return kr216::run_dis(image_path_);
        }
        return kr216::run_size(image_path_);
    }

    krcm::app::Stats stats() const noexcept override { return stats_; }

private:
    krcm::app::Result configure_vm(krcm::app::Reader& reader) {
        options_.load.image_path = image_path_;
        options_.execution.max_steps = reader.number("--max-steps").value;

        const auto symbols = reader.text("--symbols");
        options_.debug.symbols_path = std::string(symbols.value);
        const auto break_address = reader.text("--break");
        if (break_address.set) {
            const auto number = reader.number("--break");
            if (number.value > 0xFFFF) {
                return out_of_range("--break", break_address.value);
            }
            options_.debug.want_break = true;
            options_.debug.break_address = static_cast<std::uint16_t>(number.value);
        }
        const auto break_max = reader.number("--break-max");
        if (break_max.set) {
            options_.debug.break_limit = static_cast<unsigned>(break_max.value);
        }
        const auto watch = reader.text("--watch");
        if (watch.set) {
            const auto number = reader.number("--watch");
            if (number.value > 0xFFFF) {
                return out_of_range("--watch", watch.value);
            }
            options_.debug.want_watch = true;
            options_.debug.watch_address = static_cast<std::uint16_t>(number.value);
        }
        const auto watch_page = reader.text("--watch-page");
        if (watch_page.set) {
            const auto number = reader.number("--watch-page");
            if (number.value > 0xFFFF) {
                return out_of_range("--watch-page", watch_page.value);
            }
            options_.debug.want_watch_page = true;
            options_.debug.watch_page = static_cast<std::uint16_t>(number.value & 0xF000u);
        }
        options_.debug.watch_fp = reader.flag("--watch-fp");
        options_.debug.trace = reader.flag("--trace");
        options_.debug.trace_tail = reader.flag("--trace-tail");
        options_.debug.trace_leave = reader.flag("--trace-leave");
        options_.debug.trace_sp = reader.flag("--trace-sp");
        options_.debug.trace_fault = reader.flag("--trace-fault");

        const auto fs_root = reader.text("--fs-root");
        options_.fs.root = std::string(fs_root.value);
        options_.fs.quota = reader.number("--fs-quota").value;
        options_.fs.read_only = reader.flag("--fs-read-only");

        options_.input.console = reader.flag("--console");
        const auto console_input = reader.text("--console-input");
        if (console_input.set) {
            options_.input.console_input = std::string(console_input.value);
        }
        const auto console_file = reader.text("--console-inputfile");
        if (console_file.set) {
            std::string error;
            if (!read_input_file(std::string(console_file.value), options_.input.console_input,
                                 error)) {
                return {false, error};
            }
        }
        const auto display_input = reader.text("--display-input");
        if (display_input.set) {
            options_.input.display_input = std::string(display_input.value);
            options_.input.display_input_given = true;
        }
        const auto display_file = reader.text("--display-inputfile");
        if (display_file.set) {
            std::string error;
            if (!read_input_file(std::string(display_file.value), options_.input.display_input,
                                 error)) {
                return {false, error};
            }
            options_.input.display_input_given = true;
        }

        const auto display = reader.text("--display");
        options_.presentation.display_given = display.set;
        if (display.set) {
            // Surface 2 admits only auto, window and null (krcm/src/surface2/spec.cpp);
            // "headless" is not a --display spelling, so there is no alias, and an
            // unrecognized word keeps the documented Window default rather than falling back.
            if (display.value == "null") {
                options_.presentation.display = kr216::DisplayMode::Headless;
            } else if (display.value == "window") {
                options_.presentation.display = kr216::DisplayMode::Window;
            } else if (display.value == "auto") {
                options_.presentation.display = kr216::DisplayMode::Auto;
            }
        }
        const auto font_scale = reader.number("--display-font-scale");
        options_.presentation.font_scale = krcm::presenter::kDefaultFontScale;
        if (font_scale.set) {
            if (font_scale.value <
                    static_cast<std::uint64_t>(krcm::presenter::kMinFontScale) ||
                font_scale.value >
                    static_cast<std::uint64_t>(krcm::presenter::kMaxFontScale)) {
                return display_font_scale_out_of_range(
                    reader.text("--display-font-scale").value);
            }
            options_.presentation.font_scale = static_cast<int>(font_scale.value);
        }
        const auto screenshot = reader.text("--screenshot");
        options_.presentation.screenshot = std::string(screenshot.value);

        options_.observation.stats = reader.flag("--stats");
        for (const auto dump : reader.texts("--dump")) {
            if (dump == "display") {
                options_.observation.transcript = true;
            } else if (dump == "disassembly") {
                options_.observation.disassembly = true;
            }
        }
        return {};
    }

    void read_debugger_options(krcm::app::Reader& reader) {
        debugger_.load = std::string(reader.text("--load").value);
        debugger_.toolchain = std::string(reader.text("--toolchain").value);
        const auto root = reader.text("--source-root");
        debugger_.source_root = std::string(root.value);
        debugger_.source_root_set = root.set;
        debugger_.break_line = static_cast<long>(reader.number("--break-line").value);
        debugger_.instructions = static_cast<long>(reader.number("--run").value);
        debugger_.frames = static_cast<long>(reader.number("--frames").value);
        debugger_.headless = reader.flag("--headless");
        debugger_.no_stop_at_main = reader.flag("--no-stop-at-main");
        debugger_.print_status = reader.flag("--print-status");
        debugger_.dap = reader.flag("--dap");
        const auto http = reader.number("--http");
        debugger_.http = http.set;
        debugger_.http_port = http.set ? http.value : 0;
        debugger_.no_viewer = reader.flag("--no-viewer");
        debugger_.http_allow_writes = reader.flag("--http-allow-writes");
    }
    krcm::app::Stop run_debugger() {
#if defined(KR216_WITH_DEBUGGER)
        if (!image_path_.empty() && !debugger_.load.empty()) {
            std::fprintf(stderr, "kr216: dbg takes an image or --load, not both\n");
            return {krcm::app::StopKind::HostError, 0};
        }
        krdbg::embed::DebugOptions options;
        options.target = "kr216";
        options.target_locked = true;
        options.toolchain = debugger_.toolchain.empty()
                                ? krdbg::embed::default_toolchain_prefix()
                                : debugger_.toolchain;
        options.source_root = debugger_.source_root.empty()
                                  ? krdbg::embed::project_root()
                                  : debugger_.source_root;
        options.source_root_set = debugger_.source_root_set;
        options.image = image_path_;
        options.load = debugger_.load;
        options.break_line = debugger_.break_line;
        options.instructions = debugger_.instructions;
        options.frames = debugger_.frames;
        options.headless = debugger_.headless;
        options.no_stop_at_main = debugger_.no_stop_at_main;
        options.print_status = debugger_.print_status;
        options.dap = debugger_.dap;
        if (debugger_.http_port > 65535) {
            std::fprintf(stderr, "kr216: --http needs a port from 0 to 65535\n");
            return {krcm::app::StopKind::HostError, 0};
        }
        options.http = debugger_.http;
        options.http_port = static_cast<int>(debugger_.http_port);
        options.no_viewer = debugger_.no_viewer;
        options.http_allow_writes = debugger_.http_allow_writes;
        const std::vector<std::string> words = krdbg::embed::command_arguments(options, "--kr216");
        std::vector<std::string_view> arguments;
        arguments.reserve(words.size());
        for (const std::string& word : words) {
            arguments.push_back(word);
        }
        const int status = krdbg::embed::run(arguments);
        return status == 0 ? krcm::app::Stop{krcm::app::StopKind::Clean, 0}
                           : krcm::app::Stop{krcm::app::StopKind::HostError, 0};
#else
        std::fprintf(stderr, "kr216: this build has no debugger (KR_WITH_DEBUGGER=OFF)\n");
        return {krcm::app::StopKind::HostError, 0};
#endif
    }
    DebuggerOptions debugger_;
    std::string command_;
    std::string image_path_;
    kr216::RunOptions options_;
    krcm::app::Stats stats_;
};

}  // namespace

namespace krcm::app {

std::unique_ptr<App> make_app() { return std::make_unique<Kr216App>(); }

}  // namespace krcm::app
