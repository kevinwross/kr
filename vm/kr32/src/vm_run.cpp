
#include "kr32/container/container.h"
#include "kr32/core/devices.h"
#include "kr32/core/machine.h"
#include "kr32/debug/fault_report.h"
#include "kr32/debug/debug.h"
#include "kr32/dis/disassembler.h"
#include "krcm/app/app.h"

#include "input_encoding.h"

#include "vm_run.h"
#include "kr32/version.h"
#include "kr32/vm/host.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace kr32 {
namespace {

bool read_file(const std::string& path, std::vector<std::uint8_t>& bytes, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open " + path;
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return true;
}

bool load_program(const std::string& path,
                  std::vector<std::uint8_t>& bytes,
                  std::string& error) {
    return read_file(path, bytes, error);
}

// G3: the file's own header decides. A kr32 container begins with "K32\0" --
// name that says otherwise is a name, not evidence. Reading the first bytes also
// means a raw image with any extension loads, and a container with any extension
// loads, which is what the header rule is for.
bool is_container(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    char magic[4] = {0, 0, 0, 0};
    stream.read(magic, sizeof(magic));
    return stream.gcount() == static_cast<std::streamsize>(sizeof(magic)) &&
           magic[0] == 'K' && magic[1] == '3' && magic[2] == '2' && magic[3] == '\0';
}


std::string fault_name(core::FaultKind kind);
void print_machine(const core::Machine& machine, std::FILE* out);

bool read_container_file(const std::string& path,
                         container::Image& image,
                         std::string& error) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(path, bytes, error)) {
        return false;
    }
    container::Error container_error;
    if (!container::read(bytes, image, container_error)) {
        error = path + ": " + container_error.message;
        return false;
    }
    return true;
}

bool load_executable(core::Machine& machine,
                     const container::Image& image,
                     std::string& error) {
    if (image.type != container::ImageType::Executable) {
        error = "input is a relocatable object, not an executable";
        return false;
    }
    container::LoadedImage loaded;
    if (!container::load_into(machine, image, loaded, error)) {
        return false;
    }
    machine.reset(image.entry);
    if (!loaded.tls_template.empty()) {
        const std::uint32_t tcb =
            machine.ram_base() + machine.ram_size() - 1024U;
        for (std::size_t index = 0; index < loaded.tls_template.size(); ++index) {
            if (!machine.write8(tcb + 32U + static_cast<std::uint32_t>(index),
                                loaded.tls_template[index])) {
                error = "cannot write the TLS template into the TCB";
                return false;
            }
        }
        machine.set_reg(11, tcb);
    }
    return true;
}

// The debugging instruments described in debug-instruments.md: --watch,
// --break, --watch-page, --watch-fp and the trace family. `run_image` builds one
// per run and threads it through `run_machine`, so two runs in one process do
// not share mutable state.
struct DebugInstruments {
    bool watch = false;
    std::uint32_t watch_address = 0;
    bool breakpoint = false;
    std::uint32_t break_address = 0;
    unsigned break_limit = 1;
    unsigned break_hits = 0;
    bool page = false;
    std::uint32_t page_base = 0;
    // A ring of the most recent program counters, printed when the run stops. A
    // wild jump is only visible in the few instructions before it, and by the time
    // the fault handler panics the machine has already left them.
    bool trace_tail = false;
    std::vector<std::uint32_t> recent_pc;
    // Print the transition when the machine leaves the loaded image: that is what
    // a corrupt return address looks like from outside, and it names the value
    // that was popped and the frame it came from.
    bool trace_leave = false;
    // Print the first step that leaves the stack in memory that is not RAM. A bad
    // stack pointer is the fault this defect actually has, and the trap frame shows
    // it only after the frame has already been built with it.
    bool trace_sp = false;
    // Print every delivered fault with the instruction that caused it and the
    // address it touched. The guest can only report what its own handler prints,
    // and a handler that reads the wrong slot has already misled this hunt twice.
    bool trace_fault = false;
    std::vector<std::uint32_t> page_before;
    bool frame_pointer = false;
    // --symbols, or the container's own debug info when it is not given. The
    // labels are only as fresh as the image they came from.
    std::string symbols_path;
    std::vector<debug::FaultSymbol> symbols;
    // Address ranges a valid return target can point into: the loaded image's
    // allocated executable sections, or the flat image's whole range.
    // --trace-leave reports a RET whose popped target is in none of them.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> return_ranges;
};

// RET's opcode is the high byte of the instruction word (isa-v1.md §12,
// golden encoding 0x7600_0000).
constexpr std::uint32_t kRetOpcode = 0x76U;

bool in_return_range(const DebugInstruments& instruments, std::uint32_t target) {
    for (const auto& range : instruments.return_ranges) {
        if (target >= range.first && target < range.second) {
            return true;
        }
    }
    return false;
}

// The fault report: the access, the instruction, the registers and the call
// chain. `pre_sp` is the SP before the faulting step; the trap frame has already
// switched stacks, so the machine's current SP is not the one the fault used.
void print_fault_report(core::Machine& machine,
                        const core::Fault& fault,
                        std::uint32_t fault_pc,
                        std::uint32_t pre_sp,
                        std::FILE* out,
                        const std::vector<debug::FaultSymbol>& symbols) {
    std::fprintf(out, "FAULT %s vector=%u PC=0x%08X address=0x%08X code=0x%X",
                 fault_name(fault.kind).c_str(), fault.vector, fault_pc, fault.address,
                 fault.code);
    if (fault.width != 0) {
        const char* access = fault.fetch ? "fetching" : (fault.write ? "writing" : "reading");
        std::fprintf(out, " (%s %u byte%s)", access, fault.width,
                     fault.width == 1 ? "" : "s");
    }
    std::fprintf(out, "\n");
    std::fprintf(out, "  pc 0x%08X  %s\n", fault_pc,
                 debug::fault_label(symbols, fault_pc).c_str());
    std::fprintf(out, "  fp=0x%08X sp=0x%08X r0=0x%08X r1=0x%08X r2=0x%08X r3=0x%08X\n",
                 machine.reg(7), pre_sp, machine.reg(0), machine.reg(1), machine.reg(2),
                 machine.reg(3));
    std::string note;
    std::vector<debug::FaultFrame> frames = debug::unwind_fault(
        machine, symbols, fault_pc, machine.reg(7), note);
    std::fprintf(out, "  stack:\n");
    for (std::size_t index = 0; index < frames.size(); ++index) {
        std::fprintf(out, "    #%zu 0x%08X  %s\n", index, frames[index].pc,
                     frames[index].label.c_str());
    }
    if (!note.empty()) {
        std::fprintf(out, "    (%s)\n", note.c_str());
    }
    if (frames.size() < 2) {
        const std::size_t before = frames.size();
        debug::scan_stack(machine, symbols, pre_sp, frames);
        if (frames.size() == before) {
            std::fprintf(out, "    (no candidate return addresses)\n");
        } else {
            std::fprintf(out, "    scan from sp=0x%08X:\n", pre_sp);
            for (std::size_t index = before; index < frames.size(); ++index) {
                std::fprintf(out, "      ~ 0x%08X  %s  (candidate)\n", frames[index].pc,
                             frames[index].label.c_str());
            }
        }
    }
}

krcm::app::Stop run_machine(core::Machine& machine,
                           std::uint64_t max_steps,
                           bool trace,
                           bool stats,
                           const vm::HostOptions& host_options,
                           bool setup_arguments,
                           core::DeviceBus* devices,
                           bool console,
                           const kr32::DisplayOptions& display_options,
                           bool display_given,
                           bool want_transcript,
                           bool want_frame_hash,
                           const std::string& window_title,
                           DebugInstruments& instruments,
                           krcm::app::Stats& stats_out) {
    if (setup_arguments) {
        std::string argument_error;
        if (!machine.setup_arguments(host_options.args, "program", argument_error)) {
            std::printf("ARGV %s\n", argument_error.c_str());
            stats_out.steps = 0;
            return {krcm::app::StopKind::HostError, 0};
        }
    }
    vm::Host host(host_options);
    host.install(machine);

    // ADR 0074/family shape: presentation is on by default; headless automation
    // asks for --display null, and --screenshot without --display implies it.
    std::unique_ptr<DisplayHost> display;
    if (devices != nullptr) {
        kr32::DisplayOptions resolved = display_options;
        if (!display_given) {
            resolved.backend = resolved.screenshot.empty() ? DisplayBackend::Window
                                                           : DisplayBackend::Headless;
        }
        try {
            display = std::make_unique<DisplayHost>(resolved, *devices, window_title,
                                                    &host.display());
        } catch (const std::exception& error) {
            std::fprintf(stderr, "kr32: display: %s\n", error.what());
            stats_out.steps = 0;
            return {krcm::app::StopKind::HostError, 0};
        }
        // With a window open the common display keeps its input source open after
        // the scripted text runs out: the window's keys can still arrive. A
        // headless run closes it, so a poll reports DISPLAY_END_OF_INPUT instead of
        // waiting for input that cannot come.
        host.set_display_interactive(display->interactive());
    }

    const auto print_transcript = [&devices, &host]() {
        if (devices == nullptr) {
            return;
        }
        const core::TerminalDevice& terminal = devices->terminal();
        std::printf("transcript:\n");
        for (int y = 0; y < terminal.rows(); ++y) {
            std::string row;
            row.reserve(static_cast<std::size_t>(terminal.columns()));
            for (int x = 0; x < terminal.columns(); ++x) {
                const char code = terminal.cell(x, y);
                row.push_back(code >= 0x20 && code <= 0x7E ? code : ' ');
            }
            while (!row.empty() && row.back() == ' ') {
                row.pop_back();
            }
            std::printf("%s\n", row.c_str());
        }
        // The common display device (SYS 60) is separate host state from the MMIO
        // terminal: this section is where a display_* program's screen is read.
        const krcm::display::TextDisplay& text = host.display();
        std::printf("display:\n");
        for (std::uint16_t y = 0; y < text.rows(); ++y) {
            std::string row;
            row.reserve(text.cols());
            for (std::uint16_t x = 0; x < text.cols(); ++x) {
                const std::uint16_t code = text.cell(y, x).code;
                row.push_back(code >= 0x20 && code <= 0x7E
                                  ? static_cast<char>(code)
                                  : ' ');
            }
            while (!row.empty() && row.back() == ' ') {
                row.pop_back();
            }
            std::printf("%s\n", row.c_str());
        }
    };
    const auto finish_observation = [&]() -> bool {
        if (want_frame_hash && devices != nullptr) {
            std::printf("frame %s\n", frame_hash_text(frame_hash(*devices)).c_str());
        }
        if (want_transcript) {
            print_transcript();
        }
        if (display != nullptr) {
            std::string error;
            if (!display->finish(*devices, error)) {
                std::fprintf(stderr, "kr32: %s\n", error.c_str());
                return false;
            }
            const std::string line = display->summary();
            if (!line.empty()) {
                std::printf("%s\n", line.c_str());
            }
        }
        return true;
    };

    // A zero budget is the "run until the machine stops" request. The step
    // counter is only a loop bound, so it does not need to be capped here.
    const bool unlimited = max_steps == 0;
    bool halted = false;
    std::uint64_t steps_taken = 0;
    // Guest serial output can end mid-line (KR32OS prints "Scrolling" without a
    // trailing newline before the budget stops it). The stop report starts a line
    // of its own instead of gluing onto the guest's last character.
    bool last_serial_newline = true;
    const auto report_stream = [&]() -> std::FILE* {
        if (!console && !last_serial_newline) {
            std::fputc('\n', stdout);
            std::fflush(stdout);
            last_serial_newline = true;
        }
        return console ? stderr : stdout;
    };
    for (std::uint64_t step = 0; unlimited || step < max_steps; ++step, ++steps_taken) {
        if (trace) {
            std::uint32_t word = 0;
            if (machine.read32(machine.pc(), word)) {
                std::printf("0x%08X: 0x%08X\n", machine.pc(), word);
            }
        }
        if (instruments.breakpoint && machine.pc() == instruments.break_address) {
            std::printf("break at 0x%08X: r0=0x%08X r2=0x%08X r3=0x%08X r4=0x%08X "
                        "r5=0x%08X r6=0x%08X r7=0x%08X sp=0x%08X\n",
                        machine.pc(), machine.reg(0), machine.reg(2), machine.reg(3),
                        machine.reg(4), machine.reg(5), machine.reg(6), machine.reg(7),
                        machine.sp());
            // [sp] is the word a return will pop, so it belongs in the dump.
            for (int word = 0; word <= 8; ++word) {
                std::uint32_t value = 0;
                (void)machine.read32(machine.sp() + static_cast<std::uint32_t>(4 * word),
                                     value);
                std::printf("  [sp+%2d] = 0x%08X\n", 4 * word, value);
            }
            if (++instruments.break_hits >= instruments.break_limit) {
                if (!finish_observation()) {
                    stats_out.steps = steps_taken;
                    return {krcm::app::StopKind::HostError, 0};
                }
                stats_out.steps = steps_taken;
                return {krcm::app::StopKind::Clean, 0};
            }
        }
        const std::uint32_t debug_pc = machine.pc();
        if (instruments.trace_tail) {
            const std::size_t limit = 4096;
            if (instruments.recent_pc.size() == limit) {
                instruments.recent_pc.erase(instruments.recent_pc.begin());
            }
            instruments.recent_pc.push_back(debug_pc);
        }
        // kr32's frame pointer is R7 (docs/abi.md:105: "R7 | Frame pointer
        // (callee-saved)"), not R13. Watching R13 here printed a counter climbing
        // one per call and looked like a drifting frame, which is the kind of
        // confident false answer an instrument must not give.
        const std::uint32_t debug_fp_before = machine.reg(7);
        std::uint32_t debug_watched_before = 0;
        if (instruments.watch) {
            (void)machine.read32(instruments.watch_address, debug_watched_before);
        }
        if (instruments.page && instruments.page_before.empty()) {
            instruments.page_before.assign(1024, 0);
            for (std::uint32_t word = 0; word < 1024; ++word) {
                (void)machine.read32(instruments.page_base + 4 * word,
                                     instruments.page_before[word]);
            }
        }
        const std::uint32_t debug_sp_before = machine.sp();
        const core::StepResult result = machine.step();
        if (display != nullptr && !display->tick(*devices, steps_taken + 1)) {
            std::printf("display closed after %llu steps\n",
                        static_cast<unsigned long long>(steps_taken + 1));
            if (!finish_observation()) {
                stats_out.steps = steps_taken + 1;
                return {krcm::app::StopKind::HostError, 0};
            }
            stats_out.steps = steps_taken + 1;
            return {krcm::app::StopKind::Clean, 0};
        }
        // An interrupt uses the same delivery path and reports itself as a
        // SoftwareInterrupt with the interrupted PC as its address; printing those
        // as faults made a healthy boot look like a fault storm.
        if (instruments.trace_fault && result.kind == core::StepResult::Kind::FaultDelivered &&
            result.fault.kind != core::FaultKind::SoftwareInterrupt) {
            std::printf("fault pc=0x%08X vector=%u address=0x%08X code=0x%08X\n",
                        debug_pc, result.fault.vector, result.fault.address,
                        result.fault.code);
        }
        if (instruments.trace_sp && machine.sp() != debug_sp_before &&
            machine.sp() >= 0x01000000U) {
            std::printf("sp-lost at pc=0x%08X: 0x%08X -> 0x%08X\n", debug_pc,
                        debug_sp_before, machine.sp());
        }
        // A RET whose popped word is outside the loaded image is the defect this
        // instrument exists for: the fault is raised inside the return's own step,
        // with the target as the victim PC, so comparing the machine's pc after the
        // step only ever sees the handler.
        std::uint32_t instruction_word = 0;
        bool bad_return = false;
        if (instruments.trace_leave) {
            (void)machine.read32(debug_pc, instruction_word);
            if ((instruction_word >> 24) == kRetOpcode) {
                std::uint32_t popped = 0;
                (void)machine.read32(debug_sp_before, popped);
                bad_return = !in_return_range(instruments, popped);
            }
        }
        if (instruments.trace_leave && bad_return) {
            std::printf("leave at pc=0x%08X -> pc=0x%08X sp=0x%08X\n", debug_pc,
                        machine.pc(), debug_sp_before);
            for (int word = 0; word <= 6; ++word) {
                std::uint32_t value = 0;
                (void)machine.read32(debug_sp_before + static_cast<std::uint32_t>(4 * word), value);
                std::printf("  [sp+%2d] = 0x%08X\n", 4 * word, value);
            }
        }
        if (instruments.watch) {
            std::uint32_t debug_watched_after = 0;
            (void)machine.read32(instruments.watch_address, debug_watched_after);
            if (debug_watched_after != debug_watched_before) {
                std::printf("watch 0x%08X at pc=0x%08X: 0x%08X -> 0x%08X\n",
                            instruments.watch_address, debug_pc, debug_watched_before,
                            debug_watched_after);
            }
        }
        if (instruments.page) {
            for (std::uint32_t word = 0; word < 1024; ++word) {
                std::uint32_t value = 0;
                (void)machine.read32(instruments.page_base + 4 * word, value);
                if (value != instruments.page_before[word]) {
                    std::printf("page 0x%08X at pc=0x%08X: 0x%08X -> 0x%08X\n",
                                instruments.page_base + 4 * word, debug_pc,
                                instruments.page_before[word], value);
                    instruments.page_before[word] = value;
                }
            }
        }
        if (instruments.frame_pointer && machine.reg(7) != debug_fp_before) {
            std::printf("fp 0x%08X -> 0x%08X at pc=0x%08X\n", debug_fp_before,
                        machine.reg(7), debug_pc);
        }
        if (devices != nullptr) {
            const std::string serial_output = devices->serial().take_output();
            if (!serial_output.empty()) {
                std::fwrite(serial_output.data(), 1, serial_output.size(), stdout);
                std::fflush(stdout);
                last_serial_newline = serial_output.back() == '\n';
            }
        }
        if (result.kind == core::StepResult::Kind::Retired ||
            result.kind == core::StepResult::Kind::FaultDelivered) {
            continue;
        }
        if (result.kind == core::StepResult::Kind::Halted) {
            halted = true;
            // An undeliverable fault halts the machine; the step's fault is the
            // double fault, so report the preserved origin instead.
            if (result.fault.kind != core::FaultKind::None) {
                print_fault_report(machine, machine.fault_origin(), debug_pc,
                                   debug_sp_before, report_stream(),
                                   instruments.symbols);
            }
            break;
        }
        std::FILE* const fault_out = report_stream();
        print_fault_report(machine, result.fault, debug_pc, debug_sp_before, fault_out,
                           instruments.symbols);
        print_machine(machine, fault_out);
        if (!finish_observation()) {
            stats_out.steps = steps_taken;
            stats_out.traps = 1;
            return {krcm::app::StopKind::HostError, 0};
        }
        stats_out.steps = steps_taken;
        stats_out.traps = 1;
        return {krcm::app::StopKind::Trap, 0};
    }

    if (!halted && !unlimited) {
        std::FILE* const out = report_stream();
        std::fprintf(out, "LIMIT after %llu steps\n",
                     static_cast<unsigned long long>(max_steps));
        print_machine(machine, out);
        if (!finish_observation()) {
            stats_out.steps = steps_taken;
            return {krcm::app::StopKind::HostError, 0};
        }
        stats_out.steps = steps_taken;
        return {krcm::app::StopKind::Budget, 0};
    }

    std::FILE* const out = report_stream();
    print_machine(machine, out);
    // The guest's own status is the whole 32-bit word (cli-contract.md §5);
    // kr232 and kr216 pass the whole word too.
    const int exit_code = machine.exit_code_set()
                              ? static_cast<int>(machine.exit_code())
                              : static_cast<int>(machine.reg(0));
    if (instruments.trace_tail) {
        std::fprintf(out, "tail: last %zu instruction addresses, oldest first\n",
                     instruments.recent_pc.size());
        for (const std::uint32_t address : instruments.recent_pc) {
            std::fprintf(out, "  pc=0x%08X\n", address);
        }
    }
    std::fprintf(out, "HALTED exit=%d\n", exit_code);
    if (!finish_observation()) {
        stats_out.steps = steps_taken;
        return {krcm::app::StopKind::HostError, 0};
    }
    if (stats) {
        std::printf("ticks=%llu\n", static_cast<unsigned long long>(machine.ticks()));
    }
    stats_out.steps = steps_taken;
    stats_out.cycles = machine.ticks();
    return {krcm::app::StopKind::Clean, exit_code};
}

std::string fault_name(core::FaultKind kind) {
    switch (kind) {
    case core::FaultKind::InvalidOpcode: return "invalid-opcode";
    case core::FaultKind::DivideByZero: return "divide-by-zero";
    case core::FaultKind::Breakpoint: return "breakpoint";
    case core::FaultKind::PageFault: return "page-fault";
    case core::FaultKind::Alignment: return "alignment";
    case core::FaultKind::GeneralProtection: return "general-protection";
    case core::FaultKind::DoubleFault: return "double-fault";
    case core::FaultKind::SoftwareInterrupt: return "software-interrupt";
    case core::FaultKind::Limit: return "step-limit";
    case core::FaultKind::None: return "none";
    }
    return "unknown";
}

void print_machine(const core::Machine& machine, std::FILE* out) {
    std::fprintf(
        out,
        "R0=0x%08X R1=0x%08X R2=0x%08X R3=0x%08X R4=0x%08X R5=0x%08X R6=0x%08X R7=0x%08X\n"
        "R8=0x%08X R9=0x%08X R10=0x%08X R11=0x%08X R12=0x%08X R13=0x%08X R14=0x%08X R15=0x%08X\n",
        machine.reg(0), machine.reg(1), machine.reg(2), machine.reg(3),
        machine.reg(4), machine.reg(5), machine.reg(6), machine.reg(7),
        machine.reg(8), machine.reg(9), machine.reg(10), machine.reg(11),
        machine.reg(12), machine.reg(13), machine.reg(14), machine.reg(15));
    std::fprintf(out, "PC=0x%08X SP=0x%08X FLAGS=0x%08X ticks=%llu\n",
                 machine.pc(), machine.sp(), machine.flags(),
                 static_cast<unsigned long long>(machine.ticks()));
}

} // namespace

namespace {

// --trace-leave tests the popped target against the loaded image's executable
// sections, so a corrupt return into data or a gap is reported while a valid
// return into .text is not, at any link base.
void set_container_return_ranges(const container::Image& image,
                                 DebugInstruments& instruments) {
    instruments.return_ranges.clear();
    std::uint64_t alloc_begin = ~std::uint64_t{0};
    std::uint64_t alloc_end = 0;
    for (const container::Section& section : image.sections) {
        if ((section.flags & container::Alloc) == 0 || section.name == ".tls" ||
            section.size == 0) {
            continue;
        }
        const std::uint64_t begin = section.address;
        const std::uint64_t end = begin + section.size;
        alloc_begin = std::min(alloc_begin, begin);
        alloc_end = std::max(alloc_end, end);
        if ((section.flags & container::Execute) != 0) {
            instruments.return_ranges.emplace_back(begin, end);
        }
    }
    if (instruments.return_ranges.empty()) {
        // No executable section to judge by: fall back to the allocated span.
        if (alloc_begin == ~std::uint64_t{0}) {
            alloc_begin = image.entry;
            alloc_end = image.entry;
        }
        instruments.return_ranges.emplace_back(alloc_begin, alloc_end);
    }
}

} // namespace

krcm::app::Stop run_image(const RunOptions& options, const krcm::app::RunContext& context,
                          krcm::app::Stats& stats) {
    // Per-run instruments: a test may call the engine more than once in process,
    // so the state is local to this run rather than a mutable file-scope global.
    DebugInstruments instruments;
    instruments.symbols_path = options.debug.symbols_path;
    instruments.break_address = options.debug.break_address;
    instruments.breakpoint = options.debug.want_break;
    instruments.break_limit = options.debug.break_limit;
    instruments.watch_address = options.debug.watch_address;
    instruments.watch = options.debug.want_watch;
    instruments.page_base = options.debug.watch_page;
    instruments.page = options.debug.want_watch_page;
    instruments.frame_pointer = options.debug.watch_fp;
    instruments.trace_tail = options.debug.trace_tail;
    instruments.trace_leave = options.debug.trace_leave;
    instruments.trace_sp = options.debug.trace_sp;
    instruments.trace_fault = options.debug.trace_fault;

    const bool trace = options.execution.trace;
    const bool stats_flag = options.observation.stats;
    const std::uint64_t max_steps = options.execution.max_steps;
    const std::uint32_t ram_size =
        options.load.ram_size == 0 ? core::kDefaultRamSize : options.load.ram_size;

    if (!instruments.symbols_path.empty()) {
        instruments.symbols = debug::load_fault_symbols(instruments.symbols_path);
        if (instruments.symbols.empty()) {
            std::fprintf(stderr, "kr32 vm: no function symbols in %s\n",
                         instruments.symbols_path.c_str());
            return {krcm::app::StopKind::HostError, 0};
        }
    }

    vm::HostOptions host_options;
    for (const std::string_view argument : context.guest_args) {
        host_options.args.emplace_back(argument);
    }
    host_options.fs_root = options.fs.root;
    host_options.read_only = options.fs.read_only;
    host_options.quota = options.fs.quota;
    host_options.console = options.input.console;
    host_options.echo_console = true;
    host_options.mirror_stdio = true;
    host_options.input = options.input.console_input;
    host_options.display_input = options.input.display_input;
    host_options.display_input_given = options.input.display_input_given;

    if (options.load.program.empty()) {
        std::fprintf(stderr, "kr32 vm: no program\n");
        return {krcm::app::StopKind::HostError, 0};
    }
    if (options.observation.disassembly) {
        std::vector<std::uint8_t> bytes;
        std::string listing_error;
        if (!read_file(options.load.program, bytes, listing_error)) {
            std::fprintf(stderr, "kr32 vm: %s\n", listing_error.c_str());
            return {krcm::app::StopKind::HostError, 0};
        }
        disassembler::Options listing_options;
        listing_options.base = options.load.base;
        std::printf("%s", disassembler::disassemble(bytes, listing_options).c_str());
        return {krcm::app::StopKind::Clean, 0};
    }

    core::Machine machine(core::Machine::Options{ram_size});
    std::string error;
    if (!options.load.flat && is_container(options.load.program)) {
        container::Image executable;
        if (!read_container_file(options.load.program, executable, error)) {
            std::fprintf(stderr, "kr32 vm: %s\n", error.c_str());
            return {krcm::app::StopKind::HostError, 0};
        }
        if (!load_executable(machine, executable, error)) {
            std::fprintf(stderr, "kr32 vm: %s\n", error.c_str());
            return {krcm::app::StopKind::HostError, 0};
        }
        set_container_return_ranges(executable, instruments);
        if (instruments.symbols.empty()) {
            debug::Info info;
            std::string info_error;
            if (debug::parse_info(executable, info, info_error)) {
                for (const auto& function : info.functions) {
                    instruments.symbols.push_back(
                        {function.name, function.start, function.end, function.frame});
                }
                debug::sort_fault_symbols(instruments.symbols);
            }
        }
    } else {
        std::vector<std::uint8_t> flat;
        if (!load_program(options.load.program, flat, error)) {
            std::fprintf(stderr, "kr32 vm: %s\n", error.c_str());
            return {krcm::app::StopKind::HostError, 0};
        }
        if (!machine.load_image(options.load.base, flat)) {
            std::fprintf(stderr, "kr32 vm: image does not fit at 0x%08X\n", options.load.base);
            return {krcm::app::StopKind::HostError, 0};
        }
        instruments.return_ranges.emplace_back(options.load.base,
                                              static_cast<std::uint64_t>(options.load.base) +
                                                  flat.size());
        machine.reset(options.load.base);
    }

    core::DeviceBus devices;
    devices.attach_machine(machine);
    machine.attach_devices(&devices);
    devices.serial().push_input(options.input.serial_input);
    for (const std::uint32_t event : encode_keyboard_text(options.input.keyboard_input)) {
        (void)devices.keyboard().push_event(event);
    }
    for (const std::uint32_t event : encode_keyboard_text(options.input.display_input)) {
        (void)devices.keyboard().push_event(event);
    }
    return run_machine(machine, max_steps, trace, stats_flag, host_options, true,
                       &devices, options.input.console,
                       options.presentation.display, options.presentation.display_given,
                       options.observation.transcript, options.observation.frame_hash,
                       "kr32: " + options.load.program, instruments, stats);
}
}  // namespace kr32
