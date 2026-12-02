#include "commands.h"

#include <krcm/app/app.h>
#include <krcm/app/reader.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "display.h"
#include "input_encoding.h"
#include "vm_run.h"

namespace {

// Reads a file for --display-inputfile; the message is the one the driver prints.
bool read_input_file(const std::string& path, std::string& text, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot read '" + path + "'";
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

class Kr232App final : public krcm::app::App {
public:
    krcm::app::Result configure(krcm::app::Reader& reader) override {
        command_ = std::string(reader.command());
        image_path_ = std::string(reader.image());
        if (command_ == "vm") {
            return configure_vm(reader);
        }
        // dis and size read the image only; their declared options are observation
        // switches and are accepted (the parser already validated them).
        (void)reader.texts("--dump");
        return {};
    }

    krcm::app::Stop run(const krcm::app::RunContext& context) override {
        stats_ = {};
        if (command_ == "vm") {
            return kr232::run_image(options_, context, stats_);
        }
        if (command_ == "dis") {
            return kr232::run_dis(image_path_);
        }
        return kr232::run_size(image_path_);
    }

    krcm::app::Stats stats() const noexcept override { return stats_; }

private:
    krcm::app::Result configure_vm(krcm::app::Reader& reader) {
        options_.load.image_path = image_path_;
        options_.load.base = static_cast<std::uint32_t>(reader.number("--base").value);
        options_.load.flat = reader.flag("--flat");
        const auto user = reader.text("--user");
        options_.load.user_path = std::string(user.value);

        options_.execution.max_steps = reader.number("--max-steps").value;
        options_.execution.trace = reader.flag("--trace");

        const auto symbols = reader.text("--symbols");
        options_.debug.symbols_path = std::string(symbols.value);
        const auto break_address = reader.number("--break");
        options_.debug.want_break = break_address.set;
        options_.debug.break_address = static_cast<std::uint32_t>(break_address.value);
        const auto break_max = reader.number("--break-max");
        options_.debug.break_limit =
            break_max.set ? static_cast<unsigned>(break_max.value) : 1u;
        const auto watch = reader.number("--watch");
        options_.debug.want_watch = watch.set;
        options_.debug.watch_address = static_cast<std::uint32_t>(watch.value);
        const auto watch_page = reader.number("--watch-page");
        options_.debug.want_watch_page = watch_page.set;
        options_.debug.watch_page =
            static_cast<std::uint32_t>(watch_page.value) & ~0xFFFu;
        options_.debug.watch_fp = reader.flag("--watch-fp");

        options_.input.console = reader.flag("--console");
        const auto display_input = reader.text("--display-input");
        if (display_input.set) {
            options_.input.display_input = std::string(display_input.value);
        }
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
        const auto keyboard_input = reader.text("--keyboard-input");
        if (keyboard_input.set) {
            options_.input.keyboard_input = std::string(keyboard_input.value);
        }
        const auto keyboard_file = reader.text("--keyboard-inputfile");
        if (keyboard_file.set) {
            std::string error;
            if (!read_input_file(std::string(keyboard_file.value), options_.input.keyboard_input,
                                 error)) {
                return {false, error};
            }
        }
        const auto input_file = reader.text("--display-inputfile");
        if (input_file.set) {
            std::string error;
            if (!read_input_file(std::string(input_file.value), options_.input.display_input,
                                 error)) {
                return {false, error};
            }
        }

        const auto display = reader.text("--display");
        options_.presentation.display_given = display.set;
        if (display.set) {
            if (display.value == "null") {
                options_.presentation.display.backend = kr232::DisplayBackend::Headless;
            } else if (display.value == "auto") {
                options_.presentation.display.backend = kr232::DisplayBackend::Auto;
            } else {
                options_.presentation.display.backend = kr232::DisplayBackend::Window;
            }
        }
        const auto source = reader.text("--display-source");
        if (source.set) {
            if (source.value == "framebuffer") {
                options_.presentation.display.source = kr232::DisplaySource::Framebuffer;
            } else if (source.value == "text") {
                options_.presentation.display.source = kr232::DisplaySource::Text;
            } else {
                options_.presentation.display.source = kr232::DisplaySource::Auto;
            }
        }
        const auto screenshot = reader.text("--screenshot");
        options_.presentation.display.screenshot = std::string(screenshot.value);

        options_.observation.stats = reader.flag("--stats");
        for (const auto dump : reader.texts("--dump")) {
            if (dump == "display") {
                options_.observation.want_transcript = true;
            } else if (dump == "frame-hash") {
                options_.observation.frame_hash = true;
            }
        }
        return {};
    }

    std::string command_;
    std::string image_path_;
    kr232::RunOptions options_;
    krcm::app::Stats stats_;
};

}  // namespace

namespace krcm::app {

std::unique_ptr<App> make_app() { return std::make_unique<Kr232App>(); }

}  // namespace krcm::app
