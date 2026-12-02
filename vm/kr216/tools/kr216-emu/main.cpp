// kr216: load a K216 image, run it, and report why it stopped.
//
// The console's output goes to stdout and the diagnostics to stderr, so a guest program's
// bytes survive redirection. The exit status follows the guest's `exit` call, which is what a
// test harness checks. The command line is the family's `krvm surface 1` grammar (ADR 0074,
// docs/vm-cli.md in the compiler checkout), parsed by `krcm::vmcli`; `cli.h` declares the kr216
// row and the exit-status mapping.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "kr216/image.h"
#include "kr216/machine.h"

#include "krcm/vmcli/help.h"
#include "krcm/vmcli/parse.h"
#include "krcm/vmcli/schema.h"
#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#include "cli.h"

#if defined(KR216_HAS_PRESENTER)
#include "display_session.h"
#endif

namespace {

using kr216::cli::StopKind;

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
}

void print_schema() {
    prepare_document_stdout();
    const std::string schema = krcm::vmcli::schema_json();
    std::fwrite(schema.data(), 1, schema.size(), stdout);
}

// The emulator's --display mode. The surface default is Window: a run with no --display and no
// --screenshot presents in the platform window (Win32 on Windows, SDL2 on Linux), and an
// automated caller that must not open one passes --display=null explicitly (docs/vm-cli.md,
// "Display presentation"). The family parser validates the word against the shared display
// enum, so every value it hands here is one of the four.
enum class DisplayMode : std::uint8_t { Auto = 0, Window = 1, Headless = 2 };

DisplayMode display_mode_for(std::string_view value) {
    if (value == "auto") {
        return DisplayMode::Auto;
    }
    if (value == "headless" || value == "null") {
        return DisplayMode::Headless;
    }
    // "window" and the surface default; the parser rejects every other word.
    return DisplayMode::Window;
}

// A function range from a `krc --dump-symbols` listing:
//   function main 0x0208-0x0234 frame=12 type=i32
// The name is whatever sits between "function " and the range, so an operator
// spelled with spaces still parses.
struct FunctionSymbol {
    std::string name;
    std::uint16_t start = 0;
    std::uint16_t end = 0;
};

bool load_symbols(const char* path, std::vector<FunctionSymbol>& symbols) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        std::fprintf(stderr, "kr216: cannot open symbols %s\n", path);
        return false;
    }
    std::string line;
    while (std::getline(stream, line)) {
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
        symbols.push_back({line.substr(9, range - 9),
                           static_cast<std::uint16_t>(start),
                           static_cast<std::uint16_t>(end)});
    }
    std::sort(symbols.begin(), symbols.end(),
              [](const FunctionSymbol& left, const FunctionSymbol& right) {
                  return left.start < right.start;
              });
    return true;
}

std::string label_for(const std::vector<FunctionSymbol>& symbols, std::uint16_t address) {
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
    char offset[16] = {};
    std::snprintf(offset, sizeof offset, "+0x%04x", address - found->start);
    return found->name + offset;
}

const char* trap_name(kr216::TrapCode code) {
    switch (code) {
    case kr216::TrapCode::Breakpoint: return "breakpoint";
    case kr216::TrapCode::IllegalInstruction: return "illegal instruction";
    case kr216::TrapCode::IllegalOperand: return "illegal operand";
    case kr216::TrapCode::AddressError: return "address error";
    }
    return "trap";
}

// The report's stack: the FP chain first ([FP] is the caller's FP and [FP+2] the
// return address, kr216-isa.md section 10.7), then, when the chain yields fewer
// than two frames, a bounded scan of the words above the interrupted SP. A scanned
// word that lands inside a known function is a candidate, not a frame: a local can
// hold a code address too, which is why the two are printed separately.
void print_stack(const kr216::Machine& machine,
                 const std::vector<FunctionSymbol>& symbols,
                 std::uint16_t fault_pc, std::uint16_t interrupted_sp) {
    std::fprintf(stderr, "  stack:\n");
    std::vector<std::uint16_t> shown;
    const auto print = [&](unsigned depth, std::uint16_t pc) {
        const std::string label = label_for(symbols, pc);
        std::fprintf(stderr, "    #%u 0x%04X%s%s\n", depth, pc,
                     label.empty() ? "" : "  ", label.c_str());
        shown.push_back(pc);
    };
    print(0, fault_pc);
    std::uint16_t frame = machine.state().r[13];
    unsigned depth = 1;
    while (depth <= 16 && frame != 0) {
        if ((frame & 1u) != 0u || frame < 0x0100 ||
            static_cast<std::uint32_t>(frame) + 3 > 0xFFF0) {
            std::fprintf(stderr, "    (unwindable at 0x%04X)\n", frame);
            break;
        }
        const std::uint16_t next = machine.read_memory_word(frame);
        const std::uint16_t return_pc =
            machine.read_memory_word(static_cast<std::uint16_t>(frame + 2));
        if (return_pc == 0) {
            std::fprintf(stderr,
                         "    (frame 0x%04X: [fp]=0x%04X [fp+2]=0x%04X)\n",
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
    if (shown.size() < 2 && interrupted_sp != 0) {
        const std::uint32_t limit = std::min<std::uint32_t>(
            static_cast<std::uint32_t>(interrupted_sp) + 256, 0xFEF0);
        std::fprintf(stderr, "    scan from sp=0x%04X:\n", interrupted_sp);
        bool found = false;
        for (std::uint32_t at = interrupted_sp; at + 2 <= limit; at += 2) {
            const std::uint16_t word =
                machine.read_memory_word(static_cast<std::uint16_t>(at));
            if (word == 0) {
                continue;
            }
            const std::string label = label_for(symbols, word);
            if (label.empty() ||
                std::find(shown.begin(), shown.end(), word) != shown.end()) {
                continue;
            }
            std::fprintf(stderr, "      sp+0x%02X 0x%04X  %s  (candidate)\n",
                         static_cast<unsigned>(at - interrupted_sp), word,
                         label.c_str());
            found = true;
        }
        if (!found) {
            std::fprintf(stderr, "      (no candidate return addresses)\n");
        }
    }
}

// Runs one parsed command line. The machine is the same one the hand-written
// option loop drove; the parser has validated the grammar, the alias resolution
// and every value's syntax, so this function only applies the options and maps
// the stop to the selected exit policy.
int run_image(const krcm::vmcli::VmSpec& spec, const krcm::vmcli::ExitPolicy& policy,
              const krcm::vmcli::ParseResult& parsed) {
    const krcm::vmcli::LegacyExitCodes& legacy = spec.legacy_exit;
    const auto status = [&policy, &legacy](StopKind kind, int guest_status = 0) {
        return kr216::cli::exit_status(policy, legacy, kind, guest_status);
    };
    const auto host_error = [&status](std::string_view message) {
        write_line(message, stderr);
        return status(StopKind::HostError);
    };

    // 0 is the family's "no limit" spelling and the surface-1 default, so a plain run executes
    // until the guest exits or stops for another reason. An automated caller that needs a bound
    // passes --max-steps explicitly.
    std::size_t budget = 0;
    std::string input;
    bool console = false;
    bool stdin_fallback = false;
    bool display_dump = false;
    // The surface default is the platform window. --screenshot without --display keeps the
    // headless backend, because a screenshot needs a presented image and no window needs to
    // open; --display=null/headless selects the null backend explicitly.
    bool display_given = false;
    DisplayMode display_mode = DisplayMode::Window;
    bool screenshot_given = false;
    std::string screenshot_path;
    bool display_input_given = false;
    std::string display_input;
    // The refill lambda below outlives the block that arms it, so the cursor into
    // display_input must too: a block-local captured by reference dangled, and the
    // release build then read garbage and delivered no input.
    std::size_t display_position = 0;
    std::string symbols_path;

    // The four debugging instruments described in debug-instruments.md. They are
    // per-invocation state, not machine state, so they live beside the other
    // options; the machine exposes step(), state() and read_memory_word() for them.
    bool watch = false;
    std::uint16_t watch_address = 0;
    bool breakpoint = false;
    std::uint16_t break_address = 0;
    unsigned break_limit = 1;
    unsigned break_hits = 0;
    bool page = false;
    std::uint16_t page_base = 0;
    bool frame_pointer = false;
    bool dump = false;

    // `--quiet` and `--exit-policy` were read from the parse result before this
    // function ran; the informational names never appear here.
    for (const krcm::vmcli::ParsedOption& option : parsed.options) {
        if (option.name == "--max-steps") {
            budget = static_cast<std::size_t>(kr216::cli::option_number(option));
        } else if (option.name == "--console-input") {
            input = option.value;
        } else if (option.name == "--console-inputfile") {
            std::ifstream input_file(option.value, std::ios::binary);
            if (!input_file) {
                return host_error("kr216: cannot open " + option.value);
            }
            input.assign(std::istreambuf_iterator<char>(input_file),
                         std::istreambuf_iterator<char>());
            // The deprecated --inputfile spelling also fell back to stdin once the
            // script was exhausted; the alias keeps that, while the canonical
            // spelling queues its bytes only (docs/vm-cli.md, "Input devices").
            stdin_fallback = option.spelling == "--inputfile";
        } else if (option.name == "--console") {
            console = true;
        } else if (option.name == "--display-input") {
            display_input = option.value;
            display_input_given = true;
        } else if (option.name == "--display-inputfile") {
            std::ifstream display_file(option.value, std::ios::binary);
            if (!display_file) {
                return host_error("kr216: cannot open " + option.value);
            }
            display_input.assign(std::istreambuf_iterator<char>(display_file),
                                 std::istreambuf_iterator<char>());
            display_input_given = true;
        } else if (option.name == "--display") {
            display_given = true;
            display_mode = display_mode_for(option.value);
        } else if (option.name == "--screenshot") {
            screenshot_given = true;
            screenshot_path = option.value;
        } else if (option.name == "--symbols") {
            symbols_path = option.value;
        } else if (option.name == "--kr216.display-dump") {
            display_dump = true;
        } else if (option.name == "--kr216.dump-disassembly") {
            dump = true;
        } else if (option.name == "--watch" || option.name == "--break" ||
                   option.name == "--watch-page") {
            const std::uint64_t value = kr216::cli::option_number(option);
            if (!kr216::cli::address_fits(value)) {
                return host_error(kr216::cli::address_out_of_range(spec, option));
            }
            if (option.name == "--watch") {
                watch_address = static_cast<std::uint16_t>(value);
                watch = true;
            } else if (option.name == "--break") {
                break_address = static_cast<std::uint16_t>(value);
                breakpoint = true;
            } else {
                page_base = static_cast<std::uint16_t>(value & 0xF000u);
                page = true;
            }
        } else if (option.name == "--break-max") {
            break_limit = static_cast<unsigned>(kr216::cli::option_number(option));
        } else if (option.name == "--watch-fp") {
            frame_pointer = true;
        }
    }

    // The resolved presentation request: an explicit --display wins, --screenshot without
    // --display keeps the headless backend, and the surface default is the platform window.
    const DisplayMode requested_display =
        display_given ? display_mode
                      : (screenshot_given ? DisplayMode::Headless : DisplayMode::Window);

    std::vector<FunctionSymbol> symbols;
    if (!symbols_path.empty() && !load_symbols(symbols_path.c_str(), symbols)) {
        return status(StopKind::HostError);
    }

    const std::string image_path(parsed.image);
    std::ifstream stream(image_path, std::ios::binary);
    if (!stream) {
        return host_error("kr216: cannot open " + image_path);
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                          std::istreambuf_iterator<char>());
    if (!stream.eof() && stream.fail()) {
        return host_error("kr216: cannot read " + image_path);
    }

    kr216::Image image;
    std::string error;
    if (!kr216::Image::parse(bytes.data(), bytes.size(), image, error)) {
        return host_error("kr216: " + error);
    }

    kr216::Machine machine;
    if (!kr216::load(image, bytes.data(), machine, error)) {
        return host_error("kr216: " + error);
    }

#if !defined(KR216_HAS_PRESENTER)
    // This build carries no presenter. An explicit headless request needs no session, so it
    // runs as it always has; the default window, --display=auto/window and --screenshot need
    // the presenter and are the named host error instead of a silent headless run. The check
    // comes after the load so an unreadable image or symbol listing keeps its own host error.
    if (screenshot_given || requested_display != DisplayMode::Headless) {
        return host_error(
            "kr216: display support is not built (configure with -DKR216_DISPLAY=ON)");
    }
#endif
    machine.set_console_input(input);
    if (console || stdin_fallback) {
        // A line is read only when the guest has consumed everything queued, so
        // execution blocks exactly where an interactive console would wait.
        machine.set_console_input_refill([&machine] {
            std::string line;
            if (std::getline(std::cin, line)) {
                machine.push_console_input(line + "\n");
            }
        });
    }
    if (console) {
        machine.set_console_output_sink([](char byte) {
            std::fputc(byte, stdout);
            std::fflush(stdout);
        });
    }
    if (display_input_given) {
        // The display line editor is the guest's stdin. Feed it one line at a time once a poll
        // has armed it, and close the source when the script is exhausted so the guest observes
        // DISPLAY_END_OF_INPUT and a getchar loop terminates. A last line without a newline is
        // delivered as the final line at the close.
        machine.set_display_input_refill([&machine, &display_input, &display_position] {
            if (machine.display().line_ready()) {
                return;
            }
            if (display_position < display_input.size()) {
                if (!machine.display().editor_active()) {
                    return;  // the poll that arms the editor has not run yet
                }
                std::size_t end = display_input.find('\n', display_position);
                if (end == std::string::npos) {
                    end = display_input.size();
                } else {
                    ++end;
                }
                machine.display().push_text(display_input.substr(display_position, end - display_position));
                display_position = end;
                return;
            }
            machine.display().close_input();
        });
    }

    if (dump) {
        for (const kr216::ImageSection& section : image.sections) {
            if (!section.allocated() || !section.executable()) continue;
            std::uint16_t address = section.address;
            const std::uint32_t end = section.address + section.size;
            while (address < end) {
                std::uint8_t code[6] = {};
                for (int offset = 0; offset < 6; ++offset) {
                    const std::uint16_t at = static_cast<std::uint16_t>(address + offset);
                    code[offset] = at >= section.address && at < end ? machine.read_memory(at) : 0;
                }
                kr216::Instruction instruction;
                if (kr216::decode(code, sizeof code, instruction) != kr216::DecodeStatus::Ok) {
                    std::printf("%04X  ?\n", address);
                    break;
                }
                std::printf("%04X  ", address);
                for (int offset = 0; offset < instruction.length; ++offset) {
                    std::printf("%02X ", code[offset]);
                }
                std::printf(" %s\n", kr216::disassemble(instruction).c_str());
                address = static_cast<std::uint16_t>(address + instruction.length);
            }
        }
    }

    // The presenter is created before the machine runs, so a run with no display option opens
    // its platform window with the machine ready, and --screenshot can present the final screen
    // even when no --display was given (headless). The backend is resolved here: auto selects
    // the compiled one, window refuses a build with no platform window, null is always
    // available.
#if defined(KR216_HAS_PRESENTER)
    std::unique_ptr<kr216::DisplaySession> display_session;
    {
        krcm::presenter::Backend backend = krcm::presenter::Backend::Null;
        if (requested_display == DisplayMode::Auto) {
            backend = krcm::presenter::Backend::Auto;
        } else if (requested_display == DisplayMode::Window) {
            backend = krcm::presenter::compiled_backend();
            if (backend == krcm::presenter::Backend::Null) {
                return host_error(
                    "kr216: cannot present the display window: this build has no window "
                    "backend (only the null backend is compiled)");
            }
        }
        try {
            display_session = std::make_unique<kr216::DisplaySession>(
                machine.display(), backend, std::string("kr216: ") + image_path);
        } catch (const std::invalid_argument& error) {
            return host_error(std::string("kr216: ") + error.what());
        }
        if (!display_session->valid()) {
            return host_error(
                std::string("kr216: cannot open the ") +
                std::string(krcm::presenter::backend_name(display_session->backend())) +
                " display window");
        }
    }
#endif

    // With an instrument asked for, the single run() call becomes a step loop:
    // each instrument has to sample before and after one instruction, which run()
    // does not offer.
    // Zero is the family's no-limit spelling and the surface default. The core's
    // run() takes a hard count, so an unlimited run gets the largest representable
    // budget; no practical run reaches it, and the step loops stop on halt, trap,
    // window close or host error the same way the counted ones do.
    const bool unlimited = budget == 0;
    const std::size_t run_budget =
        unlimited ? std::numeric_limits<std::size_t>::max() : budget;
#if defined(KR216_HAS_PRESENTER)
    // A windowed run pumps between chunks of machine work rather than once at exit: the screen
    // follows the guest and typed input is delivered on the next pump. The chunk is instruction
    // count, not wall time, so the executed instruction stream is exactly the un-chunked one.
    constexpr std::size_t kDisplayPumpInterval = 4096;
    bool display_closed = false;
    const auto pump_display = [&]() -> bool {
        if (display_session != nullptr && !display_session->pump()) {
            display_closed = true;
            return false;
        }
        return true;
    };
#endif
    kr216::StopReason reason = kr216::StopReason::Running;
    bool stopped_at_break = false;
    if (!watch && !breakpoint && !page && !frame_pointer) {
#if defined(KR216_HAS_PRESENTER)
        if (display_session != nullptr) {
            std::size_t remaining = run_budget;
            while (remaining > 0) {
                const std::size_t chunk = std::min(kDisplayPumpInterval, remaining);
                reason = machine.run(chunk);
                remaining -= chunk;
                if (!pump_display() || reason != kr216::StopReason::Running) {
                    break;
                }
            }
        } else
#endif
        {
            reason = machine.run(run_budget);
        }
    } else {
        std::vector<std::uint8_t> page_before;
        std::size_t done = 0;
        while (done < run_budget) {
            const std::uint16_t pc = machine.state().r[14];
            if (breakpoint && pc == break_address) {
                std::printf("break at 0x%04X: ", static_cast<unsigned>(pc));
                for (unsigned index = 2; index < 10; ++index) {
                    std::printf("r%u=0x%04X ", index,
                                static_cast<unsigned>(machine.state().r[index]));
                }
                std::printf("fp=0x%04X sp=0x%04X\n",
                            static_cast<unsigned>(machine.state().r[13]),
                            static_cast<unsigned>(machine.state().r[15]));
                if (++break_hits >= break_limit) {
                    // A breakpoint ends the run where it stopped, so the budget
                    // message must not claim the program ran out of instructions.
                    stopped_at_break = true;
                    break;
                }
            }
            const std::uint16_t fp_before = machine.state().r[13];
            const std::uint16_t watched_before =
                watch ? machine.read_memory_word(watch_address) : 0;
            if (page && page_before.empty()) {
                page_before.resize(4096, 0);
                for (std::uint32_t byte = 0; byte < 4096; ++byte) {
                    page_before[byte] =
                        machine.read_memory(static_cast<std::uint16_t>(page_base + byte));
                }
            }
            reason = machine.step();
            ++done;
#if defined(KR216_HAS_PRESENTER)
            if ((done % kDisplayPumpInterval) == 0 && !pump_display()) {
                break;
            }
#endif
            if (watch) {
                const std::uint16_t watched_after = machine.read_memory_word(watch_address);
                if (watched_after != watched_before) {
                    std::printf("watch 0x%04X at pc=0x%04X: 0x%04X -> 0x%04X\n",
                                static_cast<unsigned>(watch_address),
                                static_cast<unsigned>(pc),
                                static_cast<unsigned>(watched_before),
                                static_cast<unsigned>(watched_after));
                }
            }
            if (page) {
                for (std::uint32_t byte = 0; byte < 4096; ++byte) {
                    const std::uint8_t value =
                        machine.read_memory(static_cast<std::uint16_t>(page_base + byte));
                    if (value != page_before[byte]) {
                        std::printf("page 0x%04X at pc=0x%04X: 0x%02X -> 0x%02X\n",
                                    static_cast<unsigned>(page_base + byte),
                                    static_cast<unsigned>(pc),
                                    static_cast<unsigned>(page_before[byte]),
                                    static_cast<unsigned>(value));
                        page_before[byte] = value;
                    }
                }
            }
            if (frame_pointer && machine.state().r[13] != fp_before) {
                std::printf("fp 0x%04X -> 0x%04X at pc=0x%04X\n",
                            static_cast<unsigned>(fp_before),
                            static_cast<unsigned>(machine.state().r[13]),
                            static_cast<unsigned>(pc));
            }
            if (reason != kr216::StopReason::Running) {
                break;
            }
        }
    }
#if defined(KR216_HAS_PRESENTER)
    if (display_session != nullptr) {
        // The final pump paints the screen the guest left behind and asks the window to
        // redraw, so the hash and the screenshot describe the final image rather than the last
        // intermediate one shown while the machine was running.
        if (!display_closed) {
            (void)display_session->pump();
        }
        if (screenshot_given && !display_session->screenshot_ppm(screenshot_path)) {
            return host_error("kr216: cannot write screenshot " + screenshot_path);
        }
        const std::uint64_t presentations = display_session->presentations();
        std::fprintf(stderr,
                     "kr216: display: %s backend %ux%u, %llu present%s, "
                     "presentation hash %llu\n",
                     std::string(krcm::presenter::backend_name(display_session->backend()))
                         .c_str(),
                     static_cast<unsigned>(display_session->presentation_width()),
                     static_cast<unsigned>(display_session->presentation_height()),
                     static_cast<unsigned long long>(presentations),
                     presentations == 1 ? "" : "s",
                     static_cast<unsigned long long>(display_session->presentation_hash()));
    }
#endif
    if (display_dump) {
        // Two named sections so a test can tell the debug serial console from stdio's display.
        // The screen is rendered as text rows: every cell code is one character, blanks are
        // spaces, and trailing blanks are trimmed.
        std::printf("console:\n");
        std::fwrite(machine.console_output().data(), 1, machine.console_output().size(), stdout);
        std::printf("\ndisplay:\n");
        const krcm::display::TextDisplay& display = machine.display();
        std::uint16_t last_row = 0;
        bool any = false;
        for (std::uint16_t row = 0; row < display.rows(); ++row) {
            for (std::uint16_t col = 0; col < display.cols(); ++col) {
                if (display.cell(row, col).code != 0) {
                    last_row = row;
                    any = true;
                }
            }
        }
        if (any) {
            for (std::uint16_t row = 0; row <= last_row; ++row) {
                std::string line;
                for (std::uint16_t col = 0; col < display.cols(); ++col) {
                    const std::uint16_t code = display.cell(row, col).code;
                    line.push_back(code >= 0x20 && code < 0x7F
                                       ? static_cast<char>(code)
                                       : ' ');
                }
                while (!line.empty() && line.back() == ' ') {
                    line.pop_back();
                }
                std::printf("%s\n", line.c_str());
            }
        }
    } else if (!console) {
        std::fwrite(machine.console_output().data(), 1, machine.console_output().size(), stdout);
    }

#if defined(KR216_HAS_PRESENTER)
    // A window close stops the machine where it is; it is neither budget exhaustion nor a trap,
    // so report it as the deliberate stop it was instead of the status switch below.
    if (display_closed) {
        std::fprintf(stderr, "kr216: display closed after %llu instructions\n",
                     static_cast<unsigned long long>(machine.state().retired));
        return status(StopKind::Clean, 0);
    }
#endif

    switch (reason) {
    case kr216::StopReason::Exited:
        return status(StopKind::Clean, machine.exit_code());
    case kr216::StopReason::Halted:
        if (stopped_at_break) {
            return status(StopKind::Clean, 0);
        }
        std::fprintf(stderr, "kr216: halted after %llu instructions\n",
                     static_cast<unsigned long long>(machine.state().retired));
        return status(StopKind::Clean, 0);
    case kr216::StopReason::Running:
        if (!unlimited) {
            std::fprintf(stderr, "kr216: instruction budget exhausted (%zu)\n", budget);
        }
        return status(StopKind::Budget);
    case kr216::StopReason::Faulted: {
        const kr216::Trap& trap = machine.trap();
        const std::uint16_t pc = trap.valid ? trap.pc : machine.state().r[14];
        const std::string pc_label = label_for(symbols, pc);
        // The trap frame keeps the interrupted SP at EFP+6; when no frame could be
        // pushed (EFP is zero) the machine is still on the faulting stack. The record
        // keeps the SP from before the first frame, so a zero-vector cascade cannot
        // report the SP of its last frame instead.
        const std::uint16_t efp = machine.state().r[12];
        const std::uint16_t interrupted_sp =
            trap.valid ? trap.sp
                       : (efp != 0 ? static_cast<std::uint16_t>(efp + 6)
                                   : machine.state().r[15]);
        if (trap.valid && trap.code == kr216::TrapCode::AddressError) {
            if (trap.fetch) {
                std::fprintf(stderr,
                             "trap %u (%s) at 0x%04X while fetching an instruction\n",
                             static_cast<unsigned>(trap.code), trap_name(trap.code),
                             trap.address);
            } else {
                std::fprintf(stderr, "trap %u (%s) at 0x%04X while %s %u byte%s\n",
                             static_cast<unsigned>(trap.code), trap_name(trap.code),
                             trap.address, trap.write ? "writing" : "reading",
                             static_cast<unsigned>(trap.width),
                             trap.width == 1 ? "" : "s");
            }
            std::fprintf(stderr, "  pc 0x%04X%s%s\n", pc,
                         pc_label.empty() ? "" : "  ", pc_label.c_str());
        } else if (trap.valid) {
            std::fprintf(stderr, "trap %u (%s) at 0x%04X%s%s\n",
                         static_cast<unsigned>(trap.code), trap_name(trap.code), pc,
                         pc_label.empty() ? "" : "  ", pc_label.c_str());
        } else {
            std::fprintf(stderr, "kr216: faulted at 0x%04X%s%s\n", pc,
                         pc_label.empty() ? "" : "  ", pc_label.c_str());
        }
        std::fprintf(stderr,
                     "  fp=0x%04X sp=0x%04X r2=0x%04X r3=0x%04X r4=0x%04X r5=0x%04X\n",
                     machine.state().r[13], interrupted_sp, machine.state().r[2],
                     machine.state().r[3], machine.state().r[4], machine.state().r[5]);
        std::fprintf(stderr, "  r6=0x%04X r7=0x%04X r8=0x%04X r9=0x%04X\n",
                     machine.state().r[6], machine.state().r[7], machine.state().r[8],
                     machine.state().r[9]);
        print_stack(machine, symbols, pc, interrupted_sp);
        return status(StopKind::Trap);
    }
    }
    return status(StopKind::Trap);
}

}  // namespace

// Surface 1's grammar is `<vm> vm <image> [options] [-- guest args]`; the bare
// invocation this emulator has always had stays, so the `vm` word is optional and
// dropped when it is the first argument. Everything after it is parsed by the
// shared family parser, and the option loop above executes the result.
int main(int argc, char** argv) {
    const krcm::vmcli::VmSpec& spec = kr216::cli::kVm;
    int first = 1;
    if (argc > 1 && std::string_view(argv[1]) == "vm") {
        first = 2;
    }
    std::vector<std::string_view> args;
    if (argc > first) {
        args.reserve(static_cast<std::size_t>(argc - first));
    }
    for (int index = first; index < argc; ++index) {
        args.emplace_back(argv[index]);
    }
    const std::vector<std::string_view> expanded = kr216::cli::expand_bare_display(args);
    const krcm::vmcli::ParseResult parsed = krcm::vmcli::parse(spec, expanded);
    const krcm::vmcli::ExitPolicy& policy = kr216::cli::requested_policy(parsed);
    if (!kr216::cli::requested_quiet(parsed)) {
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
        return kr216::cli::exit_status(policy, spec.legacy_exit, StopKind::Usage, 0);
    }
    return run_image(spec, policy, parsed);
}
