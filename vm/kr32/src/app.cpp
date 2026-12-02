#include "commands.h"

#include <krcm/app/app.h>
#include <krcm/app/reader.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#include "vm_run.h"

namespace {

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

class Kr32App final : public krcm::app::App {
public:
    krcm::app::Result configure(krcm::app::Reader& reader) override {
        command_ = std::string(reader.command());
        image_path_ = std::string(reader.image());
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
        const auto serial_file = reader.text("--serial-inputfile");
        if (serial_file.set) {
            std::string error;
            if (!read_input_file(std::string(serial_file.value), options_.input.serial_input,
                                 error)) {
                return {false, error};
            }
        }

        options_.observation.stats = reader.flag("--stats");
        for (const auto dump : reader.texts("--dump")) {
            if (dump == "disassembly") {
                options_.observation.disassembly = true;
            }
        }
        return {};
    }

    std::string command_;
    std::string image_path_;
    kr32::RunOptions options_;
    krcm::app::Stats stats_;
};

}  // namespace

namespace krcm::app {

std::unique_ptr<App> make_app() { return std::make_unique<Kr32App>(); }

}  // namespace krcm::app
