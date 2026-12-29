#include "commands.h"

#include <krcm/app/app.h>
#include <krcm/app/reader.h>

#include <cstdio>
#include <vector>

#if defined(KR32_WITH_DEBUGGER)
#include "krdbg/embed.h"
#endif

#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

#include <krcm/presenter/content.h>

#include "vm_run.h"

namespace {

// The presentation font scale is the krdbg DISPLAY scale (default 130%, range
// 50-200%); the package clamps, but a command line gets a named refusal instead of
// a silent clamp so a typo does not change the picture quietly.
krcm::app::Result display_font_scale_out_of_range(std::string_view value) {
    return {false, "invalid value for '--display-font-scale': '" + std::string(value) +
                       "' (out of range: " +
                       std::to_string(krcm::presenter::kMinFontScale) + ".." +
                       std::to_string(krcm::presenter::kMaxFontScale) + ")"};
}

krcm::app::Result number_out_of_range(std::string_view option, std::string_view value,
                                      std::uint64_t maximum) {
    return {false, "invalid value for '" + std::string(option) + "': '" +
                       std::string(value) + "' (out of range: at most " +
                       std::to_string(maximum) + ")"};
}

constexpr std::uint64_t kMaxU32 = 0xFFFF'FFFFULL;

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
class Kr32App final : public krcm::app::App {
public:
    krcm::app::Result configure(krcm::app::Reader& reader) override {
        command_ = std::string(reader.command());
        image_path_ = std::string(reader.image());
        const krcm::app::Result debugger_options = read_debugger_options(reader);
        if (!debugger_options.ok) {
            return debugger_options;
        }
        if (command_ == "dbg") {
            return {};
        }
        if (command_ == "vm") {
            return configure_run(reader);
        }
        (void)reader.texts("--dump");
        return {};
    }

    krcm::app::Stop run(const krcm::app::RunContext& context) override {
        stats_ = {};
        if (command_ == "vm") {
            return kr32::run_image(options_, context, stats_);
        }
        if (command_ == "dbg") {
            return run_debugger();
        }
        if (command_ == "dis") {
            return kr32::run_dis(image_path_);
        }
        return kr32::run_size(image_path_);
    }

    krcm::app::Stats stats() const noexcept override { return stats_; }

private:
    krcm::app::Result configure_run(krcm::app::Reader& reader) {
        options_.load.program = image_path_;
        options_.load.flat = reader.flag("--flat");
        const auto base = reader.number("--base");
        if (base.set) {
            if (base.value > kMaxU32) {
                return number_out_of_range("--base", reader.text("--base").value, kMaxU32);
            }
            options_.load.base = static_cast<std::uint32_t>(base.value);
        }
        const auto ram = reader.number("--ram");
        if (ram.set) {
            if (ram.value > kMaxU32) {
                return number_out_of_range("--ram", reader.text("--ram").value, kMaxU32);
            }
            options_.load.ram_size = static_cast<std::uint32_t>(ram.value);
        }

        const auto max_steps = reader.number("--max-steps");
        // The family default is 0 = run until the machine stops (cli-contract
        // §4.9 and the help/schema text). kr32 alone used to apply an implicit
        // one-million-step budget, which made a run stop with LIMIT although
        // the flag was never given and the contract promises no limit.
        options_.execution.max_steps = max_steps.set ? max_steps.value : 0;
        options_.execution.trace = reader.flag("--trace");

        options_.debug.trace_tail = reader.flag("--trace-tail");
        options_.debug.trace_leave = reader.flag("--trace-leave");
        options_.debug.trace_sp = reader.flag("--trace-sp");
        options_.debug.trace_fault = reader.flag("--trace-fault");

        const auto symbols = reader.text("--symbols");
        options_.debug.symbols_path = std::string(symbols.value);
        const auto break_address = reader.number("--break");
        if (break_address.set) {
            if (break_address.value > kMaxU32) {
                return number_out_of_range("--break", reader.text("--break").value, kMaxU32);
            }
            options_.debug.want_break = true;
            options_.debug.break_address = static_cast<std::uint32_t>(break_address.value);
        }
        const auto break_max = reader.number("--break-max");
        if (break_max.set) {
            constexpr std::uint64_t kMaxUnsigned =
                static_cast<std::uint64_t>(std::numeric_limits<unsigned>::max());
            if (break_max.value > kMaxUnsigned) {
                return number_out_of_range("--break-max", reader.text("--break-max").value,
                                           kMaxUnsigned);
            }
            options_.debug.break_limit = static_cast<unsigned>(break_max.value);
        }
        const auto watch = reader.number("--watch");
        if (watch.set) {
            if (watch.value > kMaxU32) {
                return number_out_of_range("--watch", reader.text("--watch").value, kMaxU32);
            }
            options_.debug.want_watch = true;
            options_.debug.watch_address = static_cast<std::uint32_t>(watch.value);
        }
        const auto watch_page = reader.number("--watch-page");
        if (watch_page.set) {
            if (watch_page.value > kMaxU32) {
                return number_out_of_range("--watch-page", reader.text("--watch-page").value,
                                           kMaxU32);
            }
            options_.debug.want_watch_page = true;
            options_.debug.watch_page = static_cast<std::uint32_t>(watch_page.value) & ~0xFFFu;
        }
        options_.debug.watch_fp = reader.flag("--watch-fp");

        const auto fs_root = reader.text("--fs-root");
        options_.fs.root = std::string(fs_root.value);
        const auto fs_quota = reader.number("--fs-quota");
        if (fs_quota.set) {
            if (fs_quota.value > kMaxU32) {
                return number_out_of_range("--fs-quota", reader.text("--fs-quota").value,
                                           kMaxU32);
            }
            options_.fs.quota = static_cast<std::uint32_t>(fs_quota.value);
        }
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
        const auto serial = reader.text("--serial-input");
        if (serial.set) {
            options_.input.serial_input = std::string(serial.value);
        }
        const auto keyboard = reader.text("--keyboard-input");
        if (keyboard.set) {
            options_.input.keyboard_input = std::string(keyboard.value);
        }
        const auto keyboard_file = reader.text("--keyboard-inputfile");
        if (keyboard_file.set) {
            std::string error;
            if (!read_input_file(std::string(keyboard_file.value), options_.input.keyboard_input,
                                 error)) {
                return {false, error};
            }
        }

        const auto serial_file = reader.text("--serial-inputfile");
        if (serial_file.set) {
            std::string error;
            if (!read_input_file(std::string(serial_file.value), options_.input.serial_input,
                                 error)) {
                return {false, error};
            }
        }

        const auto display = reader.text("--display");
        options_.presentation.display_given = display.set;
        if (display.set) {
            if (display.value == "null") {
                options_.presentation.display.backend = kr32::DisplayBackend::Headless;
            } else if (display.value == "auto") {
                options_.presentation.display.backend = kr32::DisplayBackend::Auto;
            } else if (display.value == "window") {
                options_.presentation.display.backend = kr32::DisplayBackend::Window;
            }
            // surface2::parse already rejects every other value for kr32
            // (auto|window|null); this only maps the parser-approved spellings.
        }
        const auto source = reader.text("--display-source");
        if (source.set) {
            // "auto" is the default. surface2::parse already rejects every value
            // outside kr32's auto|framebuffer cell.
            if (source.value == "framebuffer") {
                options_.presentation.display.source = kr32::DisplaySource::Framebuffer;
            }
        }
        const auto font_scale = reader.number("--display-font-scale");
        options_.presentation.display.font_scale = krcm::presenter::kDefaultFontScale;
        if (font_scale.set) {
            if (font_scale.value <
                    static_cast<std::uint64_t>(krcm::presenter::kMinFontScale) ||
                font_scale.value >
                    static_cast<std::uint64_t>(krcm::presenter::kMaxFontScale)) {
                return display_font_scale_out_of_range(
                    reader.text("--display-font-scale").value);
            }
            options_.presentation.display.font_scale = static_cast<int>(font_scale.value);
        }
        const auto screenshot = reader.text("--screenshot");
        options_.presentation.display.screenshot = std::string(screenshot.value);

        const auto display_input = reader.text("--display-input");
        if (display_input.set) {
            options_.input.display_input = std::string(display_input.value);
            options_.input.display_input_given = true;
        }
        const auto display_input_file = reader.text("--display-inputfile");
        if (display_input_file.set) {
            std::string error;
            if (!read_input_file(std::string(display_input_file.value),
                                 options_.input.display_input, error)) {
                return {false, error};
            }
            options_.input.display_input_given = true;
        }

        options_.observation.stats = reader.flag("--stats");
        for (const auto dump : reader.texts("--dump")) {
            if (dump == "disassembly") {
                options_.observation.disassembly = true;
            } else if (dump == "display") {
                options_.observation.transcript = true;
            } else if (dump == "frame-hash") {
                options_.observation.frame_hash = true;
            }
            // surface2::parse already rejects any other dump kind for kr32.
        }
        return {};
    }

    krcm::app::Result read_debugger_options(krcm::app::Reader& reader) {
        debugger_.load = std::string(reader.text("--load").value);
        debugger_.toolchain = std::string(reader.text("--toolchain").value);
        const auto root = reader.text("--source-root");
        debugger_.source_root = std::string(root.value);
        debugger_.source_root_set = root.set;
        // Fixed width: Windows' long is 32 bits and Linux's is 64, so using
        // LONG_MAX would accept different values and print different limits on
        // the two hosts. The debugger counts share the int32 range everywhere.
        constexpr std::uint64_t kMaxDebuggerCount = 2147483647ULL;
        const auto break_line = reader.number("--break-line");
        if (break_line.set) {
            if (break_line.value > kMaxDebuggerCount) {
                return number_out_of_range("--break-line", reader.text("--break-line").value,
                                           kMaxDebuggerCount);
            }
            debugger_.break_line = static_cast<long>(break_line.value);
        }
        const auto run = reader.number("--run");
        if (run.set) {
            if (run.value > kMaxDebuggerCount) {
                return number_out_of_range("--run", reader.text("--run").value,
                                           kMaxDebuggerCount);
            }
            debugger_.instructions = static_cast<long>(run.value);
        }
        const auto frames = reader.number("--frames");
        if (frames.set) {
            if (frames.value > kMaxDebuggerCount) {
                return number_out_of_range("--frames", reader.text("--frames").value,
                                           kMaxDebuggerCount);
            }
            debugger_.frames = static_cast<long>(frames.value);
        }
        debugger_.headless = reader.flag("--headless");
        debugger_.no_stop_at_main = reader.flag("--no-stop-at-main");
        debugger_.print_status = reader.flag("--print-status");
        debugger_.dap = reader.flag("--dap");
        const auto http = reader.number("--http");
        debugger_.http = http.set;
        if (http.set) {
            if (http.value > 65535) {
                return number_out_of_range("--http", reader.text("--http").value,
                                           65535);
            }
            debugger_.http_port = http.value;
        }
        debugger_.no_viewer = reader.flag("--no-viewer");
        debugger_.http_allow_writes = reader.flag("--http-allow-writes");
        return {};
    }
    krcm::app::Stop run_debugger() {
#if defined(KR32_WITH_DEBUGGER)
        if (!image_path_.empty() && !debugger_.load.empty()) {
            std::fprintf(stderr, "kr32: dbg takes an image or --load, not both\n");
            return {krcm::app::StopKind::HostError, 0};
        }
        krdbg::embed::DebugOptions options;
        options.target = "kr32";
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
        options.http = debugger_.http;
        options.http_port = static_cast<int>(debugger_.http_port);
        options.no_viewer = debugger_.no_viewer;
        options.http_allow_writes = debugger_.http_allow_writes;
        const std::vector<std::string> words = krdbg::embed::command_arguments(options, "--kr32");
        std::vector<std::string_view> arguments;
        arguments.reserve(words.size());
        for (const std::string& word : words) {
            arguments.push_back(word);
        }
        const int status = krdbg::embed::run(arguments);
        return status == 0 ? krcm::app::Stop{krcm::app::StopKind::Clean, 0}
                           : krcm::app::Stop{krcm::app::StopKind::HostError, 0};
#else
        std::fprintf(stderr, "kr32: this build has no debugger (KR_WITH_DEBUGGER=OFF)\n");
        return {krcm::app::StopKind::HostError, 0};
#endif
    }
    DebuggerOptions debugger_;
    std::string command_;
    std::string image_path_;
    kr32::RunOptions options_;
    krcm::app::Stats stats_;
};

}  // namespace

namespace krcm::app {

std::unique_ptr<App> make_app() { return std::make_unique<Kr32App>(); }

}  // namespace krcm::app
