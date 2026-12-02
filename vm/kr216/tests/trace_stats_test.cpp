#define _CRT_SECURE_NO_WARNINGS
// The kr216 trace formats (gaps.md G-003) and the family Stats fill (G-004). The
// trace class is driven directly so the line shapes are asserted without a window
// or a guest image.
#include "trace.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "vm_run.h"

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "kr216 trace: FAILED %s\n", what);
        ++failures;
    }
}

// Each case writes a unique file in the test's working directory: std::tmpfile()
// returned null on the host this suite runs on, and a null FILE was a crash.
class Capture {
public:
    explicit Capture(const char* name) {
        std::snprintf(path_, sizeof path_, "%s", name);
        file_ = std::fopen(path_, "w+");
        if (file_ == nullptr) {
            std::fprintf(stderr, "kr216 trace: cannot open capture file %s\n", path_);
        }
    }
    ~Capture() {
        if (file_ != nullptr) {
            std::fclose(file_);
        }
        std::remove(path_);
    }
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    [[nodiscard]] bool valid() const { return file_ != nullptr; }
    [[nodiscard]] std::FILE* file() const { return file_; }

    [[nodiscard]] std::string text() {
        if (file_ == nullptr) {
            return {};
        }
        std::fflush(file_);
        std::rewind(file_);
        std::string result;
        char buffer[512];
        std::size_t got = 0;
        while ((got = std::fread(buffer, 1, sizeof buffer, file_)) != 0) {
            result.append(buffer, got);
        }
        return result;
    }

private:
    std::FILE* file_ = nullptr;
    char path_[64] = {};
};

} // namespace

int main() {
    using kr216::vm::Trace;
    using kr216::vm::TraceOptions;

    // --trace: one line per instruction in the family shape.
    {
        Capture capture("kr216-trace-instruction.tmp");
        if (!capture.valid()) {
            return 1;
        }
        TraceOptions options;
        options.instructions = true;
        Trace trace(options, capture.file());
        kr216::Machine machine;
        machine.write_memory_word(0x0200, 0x1234);
        machine.state().r[14] = 0x0200;
        trace.before_step(machine);
        check(capture.text().find("0x0200: 0x1234") != std::string::npos,
              "instruction trace is `0xPC: 0xWORD`");
    }

    // --trace-tail: the family tail header and address lines.
    {
        Capture capture("kr216-trace-tail.tmp");
        if (!capture.valid()) {
            return 1;
        }
        TraceOptions options;
        options.tail = true;
        Trace trace(options, capture.file());
        kr216::Machine machine;
        machine.state().r[14] = 0x0200;
        trace.before_step(machine);
        machine.state().r[14] = 0x0202;
        trace.before_step(machine);
        trace.finish();
        const std::string text = capture.text();
        check(text.find("tail: last 2 instruction addresses, oldest first") !=
                  std::string::npos,
              "tail header matches the family");
        check(text.find("  pc=0x0200") != std::string::npos, "tail lists the first PC");
        check(text.find("  pc=0x0202") != std::string::npos, "tail lists the last PC");
    }

    // --trace-fault: a trap raised by the step is reported in the family fields.
    {
        Capture capture("kr216-trace-fault.tmp");
        if (!capture.valid()) {
            return 1;
        }
        TraceOptions options;
        options.fault = true;
        Trace trace(options, capture.file());
        kr216::Machine machine;
        machine.write_memory(0x0200, 0xFF);  // illegal instruction
        machine.state().r[14] = 0x0200;
        const std::uint16_t sp_before = machine.state().r[15];
        trace.before_step(machine);
        (void)machine.step();
        trace.after_step(machine, {}, sp_before, machine.state().r[13], false);
        check(capture.text().find("fault pc=0x0200 vector=") != std::string::npos,
              "fault trace starts with the family fields");
    }

    // --trace-sp: an SP change into the null page is the family sp-lost line.
    {
        Capture capture("kr216-trace-sp.tmp");
        if (!capture.valid()) {
            return 1;
        }
        TraceOptions options;
        options.sp = true;
        Trace trace(options, capture.file());
        kr216::Machine machine;
        machine.state().r[14] = 0x0200;
        trace.before_step(machine);
        machine.state().r[15] = 0x0002;
        trace.after_step(machine, {}, 0xFEF0, 0, false);
        check(capture.text().find("sp-lost at pc=0x0200: 0xFEF0 -> 0x0002") !=
                  std::string::npos,
              "sp trace matches the family shape");
    }

    // --trace-leave: a RET whose popped address is outside the image is reported.
    {
        Capture capture("kr216-trace-leave.tmp");
        if (!capture.valid()) {
            return 1;
        }
        TraceOptions options;
        options.leave = true;
        Trace trace(options, capture.file());
        kr216::Machine machine;
        machine.write_memory(0x0200, 0x70);  // RET
        machine.state().r[14] = 0x0200;
        machine.state().r[15] = 0x0300;
        machine.write_memory_word(0x0300, 0xFFFF);  // outside the image ranges
        trace.before_step(machine);
        const std::vector<std::pair<std::uint16_t, std::uint16_t>> ranges{
            {static_cast<std::uint16_t>(0x0100), static_cast<std::uint16_t>(0x0400)}};
        trace.after_step(machine, ranges, 0x0300, 0, false);
        const std::string text = capture.text();
        check(text.find("leave at pc=0x0200") != std::string::npos,
              "leave trace names the return's PC");
        check(text.find("  [sp+ 0] = 0xFFFF") != std::string::npos,
              "leave trace dumps the stack words");
    }

    // G-004: the family Stats columns are filled from the machine counters.
    {
        kr216::Machine machine;
        machine.state().retired = 7;
        machine.state().cycles = 11;
        const krcm::app::Stats running = kr216::stats_for(machine);
        check(running.instructions == 7 && running.steps == 7,
              "instructions and steps are the retired count");
        check(running.cycles == 11, "cycles is the machine's cycle counter");
        check(running.traps == 0, "a running machine has no trap");

        kr216::Machine faulted;
        faulted.write_memory(0x0200, 0xFF);
        faulted.state().r[14] = 0x0200;
        // An SP with no room for the trap frame makes the stop Faulted, which is
        // the family trap column.
        faulted.state().r[15] = 0x00F0;
        (void)faulted.step();
        const krcm::app::Stats stopped = kr216::stats_for(faulted);
        check(stopped.traps == 1, "a faulted stop reports one trap");
    }

    if (failures != 0) {
        std::fprintf(stderr, "kr216 trace: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("kr216 trace: ok\n");
    return 0;
}
