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
};
class Kr32App final : public krcm::app::App {
public:
    krcm::app::Result configure(krcm::app::Reader& reader) override {
        command_ = std::string(reader.command());
        image_path_ = std::string(reader.image());
        read_debugger_options(reader);
        if (command_ == "dbg") {
            return {};
        }
        if (command_ == "vm" || command_ == "os") {
            return configure_run(reader, command_ == "os");
        }
        (void)reader.texts("--dump");
        return {};
    }

    krcm::app::Stop run(const krcm::app::RunContext& context) override {
        stats_ = {};
        if (command_ == "vm" || command_ == "os") {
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
    krcm::app::Result configure_run(krcm::app::Reader& reader, bool os) {
        options_.load.os = os;
        options_.load.program = image_path_;
        options_.load.flat = reader.flag("--flat");
        const auto base = reader.number("--base");
        if (base.set) {
            options_.load.base = static_cast<std::uint32_t>(base.value);
        }
        options_.load.ram_size = static_cast<std::uint32_t>(reader.number("--ram").value);

        const auto bios = reader.text("--bios");
        options_.load.bios = std::string(bios.value);
        // The os command's default is the images built into the executable.
        options_.load.embedded = os && !bios.set && image_path_.empty();

        const auto max_steps = reader.number("--max-steps");
        // The family default is 0 = run until the machine stops (cli-contract
        // §4.9 and the help/schema text). kr32 alone used to apply an implicit
        // one-million-step budget, which made `kr32 os` stop with LIMIT although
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
            options_.debug.want_break = true;
            options_.debug.break_address = static_cast<std::uint32_t>(break_address.value);
        }
        const auto break_max = reader.number("--break-max");
        if (break_max.set) {
            options_.debug.break_limit = static_cast<unsigned>(break_max.value);
        }
        const auto watch = reader.number("--watch");
        if (watch.set) {
            options_.debug.want_watch = true;
            options_.debug.watch_address = static_cast<std::uint32_t>(watch.value);
        }
        const auto watch_page = reader.number("--watch-page");
        if (watch_page.set) {
            options_.debug.want_watch_page = true;
            options_.debug.watch_page = static_cast<std::uint32_t>(watch_page.value) & ~0xFFFu;
        }
        options_.debug.watch_fp = reader.flag("--watch-fp");

        const auto fs_root = reader.text("--fs-root");
        options_.fs.root = std::string(fs_root.value);
        options_.fs.quota = static_cast<std::uint32_t>(reader.number("--fs-quota").value);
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
            } else {
                options_.presentation.display.backend = kr32::DisplayBackend::Window;
            }
        }
        const auto source = reader.text("--display-source");
        if (source.set && source.value == "framebuffer") {
            options_.presentation.display.source = kr32::DisplaySource::Framebuffer;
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
    }
    krcm::app::Stop run_debugger() {
#if defined(KR32_WITH_DEBUGGER)
        if (!image_path_.empty() && !debugger_.load.empty()) {
            std::fprintf(stderr, "kr32: dbg takes an image or --load, not both\n");
            return {krcm::app::StopKind::HostError, 0};
        }
        krdbg::embed::DebugOptions options;
        options.target = "kr32";
        options.toolchain = debugger_.toolchain.empty()
                                ? krdbg::embed::default_toolchain_prefix()
                                : debugger_.toolchain;
        options.source_root = debugger_.source_root.empty()
                                  ? krdbg::embed::project_root()
                                  : debugger_.source_root;
        options.source_root_set = debugger_.source_root_set;
        options.embedded_os = image_path_ == "os";
        options.image = image_path_ == "os" ? std::string{} : image_path_;
        options.load = debugger_.load;
        options.break_line = debugger_.break_line;
        options.instructions = debugger_.instructions;
        options.frames = debugger_.frames;
        options.headless = debugger_.headless;
        options.no_stop_at_main = debugger_.no_stop_at_main;
        options.print_status = debugger_.print_status;
        options.dap = debugger_.dap;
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
