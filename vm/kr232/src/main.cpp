#include <kr232/frame.h>
#include <kr232/loader.h>
#include <kr232/decoder.h>
#include <kr232/machine.h>
#include <kr232/version.h>

#include <krcm/vmcli/help.h>
#include <krcm/vmcli/parse.h>
#include <krcm/vmcli/schema.h>
#include <krcm/vmcli/spec.h>
#include <krcm/vmcli/version.h>

#include "cli.h"
#include "display.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace {

// The generated documents are compared byte for byte by another program: the
// family's schema golden is LF, so the Windows CRT must not translate the
// document's newlines through text mode. Only the document writers switch; the
// machine's own report lines keep their existing line endings.
void prepare_document_stdout() {
#if defined(_WIN32)
    (void)_setmode(_fileno(stdout), _O_BINARY);
#endif
}

void write_line(std::string_view text, std::FILE* out) {
    if (!text.empty()) {
        std::fwrite(text.data(), 1, text.size(), out);
    }
    std::fputc('\n', out);
}

void print_help(const krcm::vmcli::VmSpec& vm) {
    prepare_document_stdout();
    const std::string help = krcm::vmcli::help_text(vm);
    std::fwrite(help.data(), 1, help.size(), stdout);
}

// The surface token leads the tuple so a harness can check the contract before
// reading anything else (docs/vm-cli.md, "Invocation").
void print_version() {
    prepare_document_stdout();
    write_line(krcm::vmcli::versionText(), stdout);
    write_line(kr232::version(), stdout);
}

void print_schema() {
    prepare_document_stdout();
    const std::string schema = krcm::vmcli::schema_json();
    std::fwrite(schema.data(), 1, schema.size(), stdout);
}

// `--exit-policy` is last-wins like every non-repeatable option. The policy also
// decides the status of a usage error, so it is read from the options the parser
// had accepted before the fault.
const krcm::vmcli::ExitPolicy& requested_policy(const krcm::vmcli::ParseResult& parsed) {
    const krcm::vmcli::ExitPolicy* policy = &krcm::vmcli::kLegacyExitPolicy;
    for (const krcm::vmcli::ParsedOption& option : parsed.options) {
        if (option.name == "--exit-policy") {
            policy = option.value == "family" ? &krcm::vmcli::kFamilyExitPolicy
                                              : &krcm::vmcli::kLegacyExitPolicy;
        }
    }
    return *policy;
}

bool requested_quiet(const krcm::vmcli::ParseResult& parsed) {
    for (const krcm::vmcli::ParsedOption& option : parsed.options) {
        if (option.name == "--quiet") {
            return true;
        }
    }
    return false;
}

// The parser has already validated the value against the option's maximum, so the
// only thing left is the width the machine field needs.
std::uint64_t option_number(const krcm::vmcli::ParsedOption& option,
                            const krcm::vmcli::ValueSpec& value) {
    return krcm::vmcli::parse_unsigned(option.value, value.max).value;
}

bool read_file(std::string_view path, std::vector<std::uint8_t>& bytes) {
    std::ifstream input(std::string(path), std::ios::binary);
    if (!input) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return input.good() || input.eof();
}

// A function range from a `krc --dump-symbols` listing:
//   function Game::newQuadrant 0x1cdf4-0x1dc02 frame=692 type=void
// The name is whatever sits between "function " and the range, so an operator
// spelled with spaces still parses.
struct FunctionSymbol {
    std::string name;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
};

// `ok` is false when the file could not be read. The legacy exit policy keeps
// running without labels (its users and tests already read that warning); the
// family policy treats an unreadable symbol file as the host error it is.
std::vector<FunctionSymbol> load_symbols(const std::string& path, bool& ok) {
    std::vector<FunctionSymbol> symbols;
    std::vector<std::uint8_t> bytes;
    ok = false;
    if (!read_file(path, bytes)) {
        std::fprintf(stderr, "kr232: cannot read symbols '%.*s'\n",
                     static_cast<int>(path.size()), path.data());
        return symbols;
    }
    ok = true;
    const std::string text(bytes.begin(), bytes.end());
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t line_end = text.find('\n', at);
        const std::string line =
            text.substr(at, line_end == std::string::npos ? std::string::npos : line_end - at);
        at = line_end == std::string::npos ? text.size() : line_end + 1;
        if (line.rfind("function ", 0) != 0) {
            continue;
        }
        const std::size_t range = line.rfind(" 0x");
        if (range == std::string::npos) {
            continue;
        }
        const char* numbers = line.c_str() + range + 1;
        char* parsed = nullptr;
        const unsigned long start = std::strtoul(numbers, &parsed, 0);
        if (parsed == numbers || *parsed != '-') {
            continue;
        }
        const char* end_text = parsed + 1;
        const unsigned long end = std::strtoul(end_text, &parsed, 0);
        if (parsed == end_text) {
            continue;
        }
        symbols.push_back({line.substr(9, range - 9), static_cast<std::uint32_t>(start),
                           static_cast<std::uint32_t>(end)});
    }
    std::sort(symbols.begin(), symbols.end(),
              [](const FunctionSymbol& left, const FunctionSymbol& right) {
                  return left.start < right.start;
              });
    return symbols;
}

std::string label_for(const std::vector<FunctionSymbol>& symbols, std::uint32_t address) {
    const FunctionSymbol* found = nullptr;
    for (const auto& symbol : symbols) {
        if (symbol.start > address) {
            break;
        }
        found = &symbol;
    }
    if (found == nullptr || address >= found->end) {
        return {};
    }
    if (address == found->start) {
        return found->name;
    }
    char offset[24] = {};
    std::snprintf(offset, sizeof offset, "+0x%04x", address - found->start);
    return found->name + offset;
}

const char* vector_name(unsigned vector) {
    switch (vector) {
        case 1: return "breakpoint";
        case 2: return "illegal instruction";
        case 3: return "illegal operand";
        case 4: return "address error";
        case 5: return "external interrupt";
        case 6: return "timer interrupt";
        case 7: return "console interrupt";
        case 8: return "protection";
        case 9: return "system call";
        default: return "reserved";
    }
}

// Runs one parsed command line. The machine is the same one the hand-written
// option loop drove; only where the option values come from changed.
int run_image(const krcm::vmcli::VmSpec& spec, const krcm::vmcli::ExitPolicy& policy,
              const krcm::vmcli::ParseResult& parsed) {
    // The surface-1 defaults for kr232 (docs/vm-cli.md): base 0 (read the entry
    // from 0x0100), no budget (0 runs until the machine stops), one --break hit,
    // legacy exits.
    std::uint32_t base = 0;
    std::string user_path;
    std::string symbols_path;
    std::uint64_t max_steps = 0;
    bool want_frame_hash = false;
    bool want_trace = false;
    bool want_stats = false;
    bool want_watch = false;
    std::uint32_t watch_address = 0;
    bool want_break = false;
    std::uint32_t break_address = 0;
    unsigned break_limit = 1;
    unsigned break_hits = 0;
    bool want_fp = false;
    bool want_page = false;
    std::uint32_t page_base = 0;
    std::vector<std::uint32_t> page_before;
    std::deque<std::pair<std::uint32_t, std::string>> trace;
    bool want_transcript = false;
    bool console_mode = false;
    // Text queued on the display before the run, so a program that reads standard
    // input can be tested without a terminal. It is the display's input queue; the
    // console page is the separate debug serial stream.
    std::string input_text;
    bool stdin_fallback = false;
    // ADR 0074 host display. Presentation is on by default (`window`); the backend
    // is resolved after the option loop, where `--screenshot` without `--display`
    // is the one no-option form that stays headless.
    kr232::DisplayOptions display_options;
    bool display_given = false;

    for (const krcm::vmcli::ParsedOption& option : parsed.options) {
        if (option.name == "--kr232.frame-hash") {
            want_frame_hash = true;
        } else if (option.name == "--kr232.transcript") {
            want_transcript = true;
        } else if (option.name == "--kr232.user") {
            user_path = option.value;
        } else if (option.name == "--display") {
            // The family parser validated the value against kDisplayValue; keep
            // this mapping in step with that list rather than falling through.
            display_given = true;
            if (option.value == "auto") {
                display_options.backend = kr232::DisplayBackend::Auto;
            } else if (option.value == "window") {
                display_options.backend = kr232::DisplayBackend::Window;
            } else {
                display_options.backend = kr232::DisplayBackend::Headless;
            }
        } else if (option.name == "--display-source") {
            if (option.value == "framebuffer") {
                display_options.source = kr232::DisplaySource::Framebuffer;
            } else if (option.value == "text") {
                display_options.source = kr232::DisplaySource::Text;
            } else {
                display_options.source = kr232::DisplaySource::Auto;
            }
        } else if (option.name == "--screenshot") {
            display_options.screenshot = option.value;
        } else if (option.name == "--display-input") {
            input_text = option.value;
        } else if (option.name == "--display-inputfile") {
            std::vector<std::uint8_t> bytes;
            if (!read_file(option.value, bytes)) {
                std::fprintf(stderr, "kr232: cannot read '%.*s'\n",
                             static_cast<int>(option.value.size()), option.value.data());
                return kr232::cli::exit_status(policy, spec.legacy_exit,
                                               kr232::cli::StopKind::HostError, 0);
            }
            input_text.assign(bytes.begin(), bytes.end());
            // The deprecated --inputfile also fell back to stdin once the script
            // was exhausted; the canonical spelling stops at the script's end
            // unless --console is also given (docs/vm-cli.md, "Input devices").
            if (option.spelling == "--inputfile") {
                stdin_fallback = true;
            }
        } else if (option.name == "--console") {
            console_mode = true;
        } else if (option.name == "--symbols") {
            symbols_path = option.value;
        } else if (option.name == "--trace") {
            want_trace = true;
        } else if (option.name == "--stats") {
            want_stats = true;
        } else if (option.name == "--base") {
            base = static_cast<std::uint32_t>(
                option_number(option, krcm::vmcli::kAddressValue));
        } else if (option.name == "--max-steps") {
            max_steps = option_number(option, krcm::vmcli::kCountValue);
        } else if (option.name == "--break") {
            break_address = static_cast<std::uint32_t>(
                option_number(option, krcm::vmcli::kAddressValue));
            want_break = true;
        } else if (option.name == "--break-max") {
            break_limit = static_cast<unsigned>(
                option_number(option, krcm::vmcli::kBoundedCountValue));
        } else if (option.name == "--watch") {
            watch_address = static_cast<std::uint32_t>(
                option_number(option, krcm::vmcli::kAddressValue));
            want_watch = true;
        } else if (option.name == "--watch-page") {
            page_base = static_cast<std::uint32_t>(
                            option_number(option, krcm::vmcli::kAddressValue)) &
                        ~0xFFFu;
            want_page = true;
        } else if (option.name == "--watch-fp") {
            want_fp = true;
        }
    }

    // Presentation is on by default: no `--display` and no `--screenshot` opens
    // the platform window. `--screenshot` alone is the no-option form that stays
    // headless, so it selects the null backend and writes the image without
    // opening a window (docs/vm-cli.md, "Display presentation").
    if (!display_given) {
        display_options.backend = display_options.screenshot.empty()
                                      ? kr232::DisplayBackend::Window
                                      : kr232::DisplayBackend::Headless;
    }

    bool symbols_ok = true;
    std::vector<FunctionSymbol> symbols;
    if (!symbols_path.empty()) {
        symbols = load_symbols(symbols_path, symbols_ok);
    }
    // Legacy keeps running without labels, which is what its users and tests read;
    // the family policy makes the unreadable symbol file the host error it is.
    if (!symbols_ok && policy.kind == krcm::vmcli::ExitPolicyKind::Family) {
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::HostError, 0);
    }

    std::vector<std::uint8_t> image;
    if (!read_file(parsed.image, image)) {
        std::fprintf(stderr, "kr232: cannot read '%.*s'\n",
                     static_cast<int>(parsed.image.size()), parsed.image.data());
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::HostError, 0);
    }

    kr232::Machine machine;
    const kr232::LoadOutcome loaded = kr232::load_image(machine, image, base);
    if (!loaded.ok) {
        std::fprintf(stderr, "kr232: %s\n", loaded.error.c_str());
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::HostError, 0);
    }

    // A user image is preloaded where user-mode code must live; its entry reaches
    // the kernel in R2, which is where the kernel reads the address it enters.
    if (!user_path.empty()) {
        std::vector<std::uint8_t> user_image;
        if (!read_file(user_path, user_image)) {
            std::fprintf(stderr, "kr232: cannot read '%s'\n", user_path.c_str());
            return kr232::cli::exit_status(policy, spec.legacy_exit,
                                           kr232::cli::StopKind::HostError, 0);
        }
        // Loading a user image points PC at its entry, which is not where the
        // machine should start: the kernel runs first and enters the program
        // itself. Keep the kernel's PC across the load.
        const std::uint32_t kernel_pc = machine.pc();
        const kr232::LoadOutcome user_loaded =
            kr232::load_image(machine, user_image, 0x08000000u);
        machine.set_pc(kernel_pc);
        if (user_loaded.ok && user_loaded.entry < 0x08000000u) {
            // The image carries its own base, so one linked at the default base
            // lands below user RAM and its first fetch traps. Say which mistake
            // it is instead of letting the program fault with a bare vector 8.
            std::fprintf(stderr,
                         "kr232: the user image is based at 0x%08X, below user RAM; "
                         "link it with --base=0x08000000\n",
                         static_cast<unsigned>(user_loaded.entry));
            return kr232::cli::exit_status(policy, spec.legacy_exit,
                                           kr232::cli::StopKind::HostError, 0);
        }
        if (!user_loaded.ok) {
            std::fprintf(stderr, "kr232: user image: %s\n", user_loaded.error.c_str());
            return kr232::cli::exit_status(policy, spec.legacy_exit,
                                           kr232::cli::StopKind::HostError, 0);
        }
        machine.set_reg(2, user_loaded.entry);
    }

    // ADR 0074: the VM's own front end. Every run creates a presenter, because
    // presentation is on by default; headless automation opts out with
    // `--display=null`. A missing backend or a window the platform refuses is a
    // host error naming the reason, never a silent headless run.
    std::unique_ptr<kr232::DisplayHost> display;
    try {
        display = std::make_unique<kr232::DisplayHost>(
            display_options, machine, "kr232: " + std::string(parsed.image));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "kr232: display: %s\n", error.what());
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::HostError, 0);
    }

    // Standard input and output are the display. Scripted input is queued before the
    // run; an interactive source refills a line only when the guest asks for one.
    machine.display().push_text(input_text);
    if (console_mode || stdin_fallback) {
        machine.devices().set_terminal_input_refill([&machine] {
            std::string line;
            if (std::getline(std::cin, line)) {
                machine.display().push_text(line + "\n");
            } else {
                machine.devices().close_terminal_input();
            }
        });
        machine.devices().set_terminal_output_sink([](std::uint8_t byte) {
            std::fputc(byte, stdout);
            std::fflush(stdout);
        });
    } else if (!display->interactive()) {
        // No interactive source: --display-input (if any) is the whole script, so a
        // read past it reports end of input instead of waiting for a key that
        // cannot come.
        machine.devices().close_terminal_input();
    }
    // With a window open the display input stays open: the presenter's events feed
    // it between steps, and a read that finds nothing is "not ready", not end of
    // input. A headless display run keeps the scripted-only behaviour above, so a
    // screenshot never waits on a key that cannot arrive.

    // The first pump opens the window's content and drains anything already queued.
    (void)display->tick(machine, 0);

    // A zero budget is the family's "run until the machine stops" spelling.
    const bool unlimited = max_steps == 0;
    std::uint64_t steps = 0;
    // The stop report follows the console: in console mode stdout is the guest's
    // own stream, so the host's status line goes to stderr.
    std::FILE* const report_stream = console_mode ? stderr : stdout;
    const auto print_stats = [&](std::FILE* out) {
        if (want_stats) {
            std::fprintf(out, "stats: %llu instructions\n",
                         static_cast<unsigned long long>(steps));
        }
    };

    // The display grid is what a program wrote to standard output; printing it is how
    // a transcript check reads the screen without a renderer. The console page is the
    // debug serial stream, printed separately when a program wrote to it. A trapping
    // run prints it too: the screen at the fault is the state that led there.
    const auto print_transcript = [&]() {
        const auto& devices = machine.devices();
        std::string console;
        for (const std::uint8_t byte : devices.console_output()) {
            if (byte >= 0x20 || byte == '\n' || byte == '\t') {
                console.push_back(static_cast<char>(byte));
            }
        }
        if (!console.empty()) {
            std::printf("console:\n%s\n", console.c_str());
        }
        const krcm::display::TextDisplay& display = machine.display();
        std::printf("transcript:\n");
        for (std::uint16_t y = 0; y < display.rows(); ++y) {
            std::string row;
            row.reserve(display.cols());
            for (std::uint16_t x = 0; x < display.cols(); ++x) {
                const std::uint16_t code = display.cell(y, x).code;
                row.push_back(code >= 0x20 && code <= 0x7E ? static_cast<char>(code) : ' ');
            }
            while (!row.empty() && row.back() == ' ') {
                row.pop_back();
            }
            std::printf("%s\n", row.c_str());
        }
    };

    // The display's final present and its screenshot run on every stop path, so a
    // trap report's screen is the state that led there and a budget stop still has
    // an image. A screenshot that cannot be written is a host error rather than a
    // silent omission. The summary line names the presented image, which every run
    // now has: the window by default, or the null backend for headless automation.
    const auto finish_display = [&]() -> bool {
        std::string error;
        if (!display->finish(machine, error)) {
            std::fprintf(stderr, "kr232: %s\n", error.c_str());
            return false;
        }
        const std::string line = display->summary();
        if (!line.empty()) {
            write_line(line, report_stream);
        }
        return true;
    };

    // The interrupt frame's saved FP starts the walk: ENTER stores the caller's FP at
    // [FP] and CALL left the return address at [FP+4] (kr232-isa.md §10.7). Guest
    // memory is untrusted, so the walk is bounded, needs 4-byte alignment and a
    // strictly rising FP, and says so rather than looping on a corrupt chain.
    const auto print_stack = [&](std::uint32_t fault_pc, std::uint32_t interrupted_sp) {
        std::fprintf(stderr, "  stack:\n");
        std::vector<std::uint32_t> shown;
        const auto print = [&](unsigned depth, std::uint32_t pc) {
            const std::string label = label_for(symbols, pc);
            std::fprintf(stderr, "    #%u 0x%08x%s%s\n", depth, pc,
                         label.empty() ? "" : "  ", label.c_str());
            shown.push_back(pc);
        };
        print(0, fault_pc);
        // The interrupted FP is still in R13; R12 points at the trap frame, not at
        // the guest's call chain.
        std::uint32_t frame = machine.reg(kr232::Machine::kFp);
        unsigned depth = 1;
        while (depth <= 16 && frame != 0) {
            if ((frame & 3u) != 0u ||
                static_cast<std::uint64_t>(frame) + 8 > machine.memory().ram_bytes()) {
                std::fprintf(stderr, "    (unwindable at 0x%08x)\n", frame);
                break;
            }
            std::uint32_t return_pc = 0;
            std::uint32_t next = 0;
            if (machine.memory().read32(frame + 4, return_pc) != kr232::Access::Ok ||
                machine.memory().read32(frame, next) != kr232::Access::Ok) {
                std::fprintf(stderr, "    (unwindable at 0x%08x)\n", frame);
                break;
            }
            if (return_pc == 0) {
                // The frame is readable even when the chain is not: the saved FP
                // and the return slot are still clues, so print them raw.
                std::fprintf(stderr,
                             "    (frame 0x%08x: [fp]=0x%08x [fp+4]=0x%08x)\n",
                             frame, next, return_pc);
                break;
            }
            print(depth, return_pc);
            ++depth;
            if (next <= frame) {
                break;
            }
            frame = next;
        }
        // A broken or absent frame chain still leaves return addresses in the
        // words above the interrupted SP. Scan them and label each word that lands
        // inside a known function: a heuristic, so each is marked a candidate.
        if (shown.size() < 2) {
            if (interrupted_sp != 0) {
                const std::uint64_t limit = std::min<std::uint64_t>(
                    static_cast<std::uint64_t>(interrupted_sp) + 256,
                    machine.memory().ram_bytes());
                std::fprintf(stderr, "    scan from sp=0x%08x:\n", interrupted_sp);
                bool found = false;
                for (std::uint32_t at = interrupted_sp;
                     static_cast<std::uint64_t>(at) + 4 <= limit; at += 4) {
                    std::uint32_t word = 0;
                    if (machine.memory().read32(at, word) != kr232::Access::Ok ||
                        word == 0) {
                        continue;
                    }
                    const std::string label = label_for(symbols, word);
                    if (label.empty() ||
                        std::find(shown.begin(), shown.end(), word) != shown.end()) {
                        continue;
                    }
                    std::fprintf(stderr, "      sp+0x%02x 0x%08x  %s  (candidate)\n",
                                 at - interrupted_sp, word, label.c_str());
                    found = true;
                }
                if (!found) {
                    std::fprintf(stderr, "      (no candidate return addresses)\n");
                }
            }
        }
    };

    bool display_closed = false;
    while (unlimited || steps < max_steps) {
        const std::uint32_t step_pc = machine.pc();
        if (want_trace) {
            // The instruction about to run, so a trap names its cause. Decoded here
            // because the machine has already moved on after the step.
            std::uint8_t bytes[8] = {};
            for (std::size_t i = 0; i < sizeof bytes; ++i) {
                std::uint8_t byte = 0;
                if (machine.memory().read8(step_pc + static_cast<std::uint32_t>(i), byte) ==
                    kr232::Access::Ok) {
                    bytes[i] = byte;
                }
            }
            const kr232::Decoded decoded = kr232::decode(std::span<const std::uint8_t>(bytes));
            trace.emplace_back(step_pc, decoded.ok ? decoded.text : std::string("(data)"));
            if (trace.size() > 40) {
                trace.pop_front();
            }
        }
        if (want_break && machine.pc() == break_address) {
            // The state at a named instruction: the argument registers, the frame and
            // stack pointers, and the words just below the stack pointer, which is
            // where a callee's incoming slots live.
            std::printf("break at 0x%08x: r2=0x%08x r3=0x%08x r4=0x%08x r5=0x%08x r6=0x%08x r7=0x%08x r8=0x%08x fp=0x%08x sp=0x%08x\n",
                        step_pc, machine.reg(2), machine.reg(3), machine.reg(4), machine.reg(5),
                        machine.reg(6), machine.reg(7), machine.reg(8), machine.reg(13),
                        machine.reg(15));
            for (int word = -2; word <= 4; ++word) {
                std::uint32_t value = 0;
                const std::int64_t at = static_cast<std::int64_t>(machine.reg(8)) +
                                        static_cast<std::int64_t>(4 * word);
                if (at >= 0) {
                    (void)machine.memory().read32(static_cast<std::uint32_t>(at), value);
                }
                std::printf("  [r8%+3d] = 0x%08x\n", 4 * word, value);
            }
            for (int word = 1; word <= 4; ++word) {
                std::uint32_t value = 0;
                (void)machine.memory().read32(machine.reg(13) - static_cast<std::uint32_t>(4 * word), value);
                std::printf("  [fp-%2d] = 0x%08x\n", 4 * word, value);
            }
            if (++break_hits >= break_limit) {
                print_stats(stdout);
                if (!finish_display()) {
                    return kr232::cli::exit_status(policy, spec.legacy_exit,
                                                   kr232::cli::StopKind::HostError, 0);
                }
                return kr232::cli::exit_status(policy, spec.legacy_exit,
                                               kr232::cli::StopKind::Clean, 0);
            }
        }
        if (want_page) {
            if (page_before.empty()) {
                page_before.assign(1024, 0);
                for (std::uint32_t word = 0; word < 1024; ++word) {
                    (void)machine.memory().read32(page_base + 4 * word, page_before[word]);
                }
            }
        }
        const std::uint32_t fp_before = machine.reg(13);
        std::uint32_t watched_before = 0;
        if (want_watch) {
            (void)machine.memory().read32(watch_address, watched_before);
        }
        const kr232::StepResult result = machine.step();
        ++steps;
        if (want_watch) {
            std::uint32_t watched_after = 0;
            (void)machine.memory().read32(watch_address, watched_after);
            if (watched_after != watched_before) {
                std::printf("watch 0x%08x at pc=0x%08x: 0x%08x -> 0x%08x\n", watch_address,
                            step_pc, watched_before, watched_after);
            }
        }
        if (want_fp && machine.reg(13) != fp_before) {
            std::printf("fp 0x%08x -> 0x%08x at pc=0x%08x\n", fp_before, machine.reg(13), step_pc);
        }
        if (want_page) {
            for (std::uint32_t word = 0; word < 1024; ++word) {
                std::uint32_t value = 0;
                (void)machine.memory().read32(page_base + 4 * word, value);
                if (value != page_before[word]) {
                    std::printf("page 0x%08x at pc=0x%08x: 0x%08x -> 0x%08x\n",
                                page_base + 4 * word, step_pc, page_before[word], value);
                    page_before[word] = value;
                }
            }
        }
        if (result.stop == kr232::Stop::Halted) {
            std::fprintf(report_stream, "halted status %u after %llu steps\n", static_cast<unsigned>(result.status),
                        static_cast<unsigned long long>(steps));
            print_stats(report_stream);
            break;
        }
        if (result.stop == kr232::Stop::Trapped) {
            const kr232::Machine::Fault& fault = machine.fault();
            std::fprintf(stderr, "trap %u (%s)", result.vector, vector_name(result.vector));
            if (fault.valid && fault.fetch) {
                std::fprintf(stderr, " at 0x%08x while fetching an instruction\n", fault.address);
            } else if (fault.valid) {
                std::fprintf(stderr, " at 0x%08x while %s %u byte%s\n", fault.address,
                             fault.write ? "writing" : "reading", fault.width,
                             fault.width == 1 ? "" : "s");
            } else {
                std::fprintf(stderr, "\n");
            }
            // After the vector the machine's PC is the handler (zero when unhandled),
            // which names nothing; the fault's own PC is the instruction to report.
            const std::uint32_t fault_pc = fault.valid ? fault.pc : machine.pc();
            const std::string fault_label = label_for(symbols, fault_pc);
            std::fprintf(stderr, "  pc 0x%08x%s%s\n", fault_pc,
                         fault_label.empty() ? "" : "  ", fault_label.c_str());
            // R15 now points at the trap frame; the interrupted SP is in its
            // fourth word (ISA §11.3), and that is the stack the fault used.
            std::uint32_t interrupted_sp = machine.reg(kr232::Machine::kSp);
            (void)machine.memory().read32(
                machine.reg(kr232::Machine::kEfp) + 12, interrupted_sp);
            std::fprintf(stderr, "  fp=0x%08x sp=0x%08x r6=0x%08x r7=0x%08x r8=0x%08x\n",
                         machine.reg(13), interrupted_sp, machine.reg(6), machine.reg(7),
                         machine.reg(8));
            print_stack(fault_pc, interrupted_sp);
            // The last few instructions before the fault, so a trap names its cause
            // instead of only its effect. Kept in a ring so a long run costs nothing.
            if (want_trace) {
                std::fprintf(stderr, "trace:\n");
                for (const auto& entry : trace) {
                    std::fprintf(stderr, "  0x%08x %s\n", entry.first, entry.second.c_str());
                }
            }
            if (want_transcript) {
                print_transcript();
            }
            print_stats(stderr);
            if (!finish_display()) {
                return kr232::cli::exit_status(policy, spec.legacy_exit,
                                               kr232::cli::StopKind::HostError, 0);
            }
            return kr232::cli::exit_status(policy, spec.legacy_exit,
                                           kr232::cli::StopKind::Trap, 0);
        }
        // The window's own loop must be pumped between machine steps; input is
        // drained there. A closed window stops the run like a user request, with
        // the state at that step, and the run reports it below.
        if (!display->tick(machine, steps)) {
            display_closed = true;
            break;
        }
    }
    const bool budget_exhausted = !unlimited && steps >= max_steps && !machine.halted();
    if (display_closed) {
        std::fprintf(report_stream, "display closed after %llu steps\n",
                     static_cast<unsigned long long>(steps));
        print_stats(report_stream);
    }
    if (budget_exhausted) {
        std::fprintf(report_stream, "stopped after %llu steps\n",
                     static_cast<unsigned long long>(steps));
        print_stats(report_stream);
    }
    if (want_frame_hash) {
        std::printf("frame %s\n",
                    kr232::frame_hash_text(kr232::frame_hash(machine.devices())).c_str());
    }
    // The display grid is what a program wrote to standard output; printing it is how
    // a transcript check reads the screen without a renderer. The console page is the
    // debug serial stream, printed separately when a program wrote to it.
    if (want_transcript) {
        print_transcript();
    }
    if (!finish_display()) {
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::HostError, 0);
    }
    if (budget_exhausted) {
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::Budget, 0);
    }
    // The program's SYS exit status is the process status, in full: a test that
    // exits 300 must be distinguishable from one that exits 44 (kr232-plan §6).
    return kr232::cli::exit_status(policy, spec.legacy_exit, kr232::cli::StopKind::Clean,
                                   machine.halted() ? static_cast<int>(machine.exit_status())
                                                    : 0);
}

int run_vm(const krcm::vmcli::VmSpec& spec, std::span<const std::string_view> args) {
    // The family parser owns the grammar, including the attached `--name=value`
    // form the display options are documented with; this front end supplies the
    // VmSpec and executes the parsed options.
    const krcm::vmcli::ParseResult parsed = krcm::vmcli::parse(spec, args);
    const krcm::vmcli::ExitPolicy& policy = requested_policy(parsed);
    if (!requested_quiet(parsed)) {
        for (const std::string& warning : parsed.warnings) {
            write_line(warning, stderr);
        }
    }
    if (parsed.informational()) {
        switch (parsed.code) {
            case krcm::vmcli::ParseCode::Help: print_help(spec); return 0;
            case krcm::vmcli::ParseCode::Version: print_version(); return 0;
            case krcm::vmcli::ParseCode::DumpSchema: print_schema(); return 0;
            default: break;
        }
    }
    if (!parsed.ok()) {
        write_line(krcm::vmcli::format_error(spec, parsed.error), stderr);
        return kr232::cli::exit_status(policy, spec.legacy_exit,
                                       kr232::cli::StopKind::Usage, 0);
    }
    return run_image(spec, policy, parsed);
}

}  // namespace

// The command names are fixed by kr232-impl.md §1: krcompiler's
// RunKr232Image.cmake launches `kr232 vm <image> --max-steps <n>`. The executable-
// level `--help` and `--version` forms predate the `vm` word and stay; surface 1
// adds `--dump-schema` beside them, and parses everything after `vm` with the
// shared `krcm::vmcli` parser.
int main(int argc, char** argv) {
    const krcm::vmcli::VmSpec& spec = kr232::cli::kVm;
    if (argc < 2) {
        std::fputs("kr232: a command is required; try 'kr232 --help'\n", stderr);
        return spec.legacy_exit.usage;
    }
    const std::string_view command(argv[1]);
    if (command == "vm") {
        std::vector<std::string_view> args;
        args.reserve(static_cast<std::size_t>(argc - 2));
        for (int index = 2; index < argc; ++index) {
            args.emplace_back(argv[index]);
        }
        return run_vm(spec, args);
    }
    if (command == "--help" || command == "-h") {
        print_help(spec);
        return 0;
    }
    if (command == "--version") {
        print_version();
        return 0;
    }
    if (command == "--dump-schema") {
        print_schema();
        return 0;
    }
    std::fprintf(stderr, "kr232: unknown command '%.*s'; try 'kr232 --help'\n",
                 static_cast<int>(command.size()), command.data());
    return spec.legacy_exit.usage;
}
