#include "commands.h"

#include <krcm/app/app.h>
#include <krcm/app/reader.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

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

class Kr216App final : public krcm::app::App {
public:
    krcm::app::Result configure(krcm::app::Reader& reader) override {
        command_ = std::string(reader.command());
        image_path_ = std::string(reader.image());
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
            if (display.value == "null" || display.value == "headless") {
                options_.presentation.display = kr216::DisplayMode::Headless;
            } else if (display.value == "window") {
                options_.presentation.display = kr216::DisplayMode::Window;
            } else {
                options_.presentation.display = kr216::DisplayMode::Auto;
            }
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

    std::string command_;
    std::string image_path_;
    kr216::RunOptions options_;
    krcm::app::Stats stats_;
};

}  // namespace

namespace krcm::app {

std::unique_ptr<App> make_app() { return std::make_unique<Kr216App>(); }

}  // namespace krcm::app
