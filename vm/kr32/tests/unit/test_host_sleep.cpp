// SYS 64, the family millisecond sleep (ADR 0081).
//
// The host must release the CPU for the requested time, not spin: the timing
// case measures both wall clock and process CPU time, so a busy-wait fails even
// though its wall time is long enough. The guest cases are built with the same
// runtime the compiler rows use and run through the debugger Session and the
// adapter, whose handlers install their own syscall tables; a guest that sleeps
// under either must not fall through to the vector table.

#include "doctest.h"

#include "krc_test_support.h"

#include "kr32/container/container.h"
#include "kr32/core/machine.h"
#include "kr32/debug/debug.h"
#include "kr32/vm/host.h"

#include "kr32_adapter.h"
#include "krdbg/target.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

// Process CPU time in milliseconds. The timing case needs it to tell a host
// sleep (little CPU used) from a host spin (CPU time close to wall time).
double process_cpu_milliseconds() {
#if defined(_WIN32)
    FILETIME created {};
    FILETIME exited {};
    FILETIME kernel {};
    FILETIME user {};
    if (::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user) == 0) {
        return 0.0;
    }
    ULARGE_INTEGER kernel_ticks {};
    ULARGE_INTEGER user_ticks {};
    kernel_ticks.LowPart = kernel.dwLowDateTime;
    kernel_ticks.HighPart = kernel.dwHighDateTime;
    user_ticks.LowPart = user.dwLowDateTime;
    user_ticks.HighPart = user.dwHighDateTime;
    // FILETIME counts 100 ns units: 10,000 ticks per millisecond.
    return static_cast<double>(kernel_ticks.QuadPart + user_ticks.QuadPart) / 10000.0;
#else
    return static_cast<double>(std::clock()) * 1000.0 /
           static_cast<double>(CLOCKS_PER_SEC);
#endif
}

double wall_milliseconds(std::chrono::steady_clock::time_point start,
                         std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// The guest the Session and adapter cases run: sleep(0), sleep(20), then
// "sleep ok". KR32's cycle counter is the timer page, which a plain guest image
// does not map, so this target's no-spin evidence is the host timing case.
constexpr const char* kSleepGuest =
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "\n"
    "int main(void) {\n"
    "    sleep(0);\n"
    "    sleep(20);\n"
    "    puts(\"sleep ok\");\n"
    "    return 0;\n"
    "}\n";

constexpr const char* kSleepGuestName = "kr32-sleep-guest.c";

// The DISPLAY grid as text, one line per row, with non-printable cells as spaces.
std::string display_text(krdbg::IDebugTarget& target) {
    krdbg::ITextDisplay* display = target.text_display();
    if (display == nullptr) {
        return {};
    }
    krdbg::TextDisplayView view;
    if (!display->frame(view)) {
        return {};
    }
    std::string text;
    for (int row = 0; row < view.rows; ++row) {
        for (int col = 0; col < view.cols; ++col) {
            const std::uint16_t code =
                view.cells[static_cast<std::size_t>(row) *
                               static_cast<std::size_t>(view.cols) +
                           static_cast<std::size_t>(col)]
                    .code;
            text.push_back(code >= 32 && code < 127
                               ? static_cast<char>(code)
                               : ' ');
        }
        text.push_back('\n');
    }
    return text;
}

} // namespace

TEST_CASE("host sleep releases the CPU for the requested milliseconds") {
    kr32::core::Machine machine(kr32::core::Machine::Options{1U * 1024U * 1024U, 0, false});
    kr32::vm::Host host;
    host.install(machine);
    machine.set_reg(0, 80); // milliseconds, not seconds

    const double cpu_before = process_cpu_milliseconds();
    const auto wall_before = std::chrono::steady_clock::now();
    const bool handled = host.handle(machine, kr32::vm::syscall::Sleep);
    const auto wall_after = std::chrono::steady_clock::now();
    const double cpu_after = process_cpu_milliseconds();

    const double wall_ms = wall_milliseconds(wall_before, wall_after);
    const double cpu_ms = cpu_after - cpu_before;
    std::printf("kr32 sleep: requested 80 ms, wall %.2f ms, process CPU %.2f ms\n",
                wall_ms, cpu_ms);

    CHECK(handled);
    CHECK(machine.reg(0) == 0);
    // An 80 ms request must actually delay, and a seconds-granularity shortcut or
    // a busy-wait is caught by the upper bound and the CPU share respectively.
    CHECK(wall_ms >= 50.0);
    CHECK(wall_ms < 2000.0);
    CHECK(cpu_ms >= 0.0);
    CHECK(cpu_ms < wall_ms / 2.0);
}

TEST_CASE("sleep(0) returns immediately with zero in R0") {
    kr32::core::Machine machine(kr32::core::Machine::Options{1U * 1024U * 1024U, 0, false});
    kr32::vm::Host host;
    host.install(machine);
    machine.set_reg(0, 0);

    const auto wall_before = std::chrono::steady_clock::now();
    const bool handled = host.handle(machine, kr32::vm::syscall::Sleep);
    const auto wall_after = std::chrono::steady_clock::now();

    const double wall_ms = wall_milliseconds(wall_before, wall_after);
    std::printf("kr32 sleep(0): wall %.2f ms\n", wall_ms);

    CHECK(handled);
    CHECK(machine.reg(0) == 0);
    CHECK(wall_ms < 100.0);
}

TEST_CASE("the debugger Session serves a loaded guest's SYS 64") {
    kr32::test::BuiltImage built = kr32::test::build_krc_image(kSleepGuest, kSleepGuestName);
    REQUIRE_MESSAGE(built.ok, built.error);

    kr32::debug::Session session;
    std::string error;
    REQUIRE_MESSAGE(session.load(built.image, error), error);
    const kr32::core::StepResult result = session.run(1'000'000);

    CHECK_MESSAGE(result.kind == kr32::core::StepResult::Kind::Halted,
                  "the guest did not halt; session output: " << session.console());
    CHECK(session.machine().halted());
    CHECK(session.machine().exit_code() == 0);
    CHECK(session.console().empty());
    std::string screen;
    const krcm::display::TextDisplay& display = session.display();
    for (std::uint16_t row = 0; row < display.rows(); ++row) {
        for (std::uint16_t col = 0; col < display.cols(); ++col) {
            const std::uint16_t code = display.cell(row, col).code;
            screen.push_back(code >= 0x20 && code <= 0x7E
                                 ? static_cast<char>(code)
                                 : ' ');
        }
        screen.push_back('\n');
    }
    CHECK_MESSAGE(screen.find("sleep ok") != std::string::npos,
                  "session display:\n" << screen);
}

TEST_CASE("the kr32 dbg adapter serves a loaded guest's SYS 64") {
    kr32::test::BuiltImage built = kr32::test::build_krc_image(kSleepGuest, kSleepGuestName);
    REQUIRE_MESSAGE(built.ok, built.error);

    std::vector<std::uint8_t> bytes;
    kr32::container::Error container_error;
    REQUIRE_MESSAGE(kr32::container::write(built.image, bytes, container_error),
                    container_error.message);
    const std::string path = "kr32-sleep-guest.kr32";
    {
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
    }

    krdbg::kr32adapter::LoadedProgram program;
    krdbg::kr32adapter::Options options;
    std::string error;
    const bool loaded =
        krdbg::kr32adapter::load_standalone(path, options, program, error);
    std::filesystem::remove(path);
    REQUIRE_MESSAGE(loaded, error);
    REQUIRE(program.target != nullptr);

    // The surface drives step_instruction(); a positive sleep must return a
    // recoverable "sleep" Budget rather than blocking the whole run in one call.
    bool saw_sleep = false;
    for (int step = 0; step < 1000000 && !program.target->halted(); ++step) {
        const krdbg::StopResult stop = program.target->step_instruction();
        CHECK(stop.kind != krdbg::StopKind::Fault);
        if (stop.kind == krdbg::StopKind::Budget && stop.message == "sleep") {
            saw_sleep = true;
        }
    }
    std::string output;
    krdbg::IComPort* port = program.target->com_port();
    std::uint8_t byte = 0;
    while (port != nullptr && port->read_output(byte)) {
        output.push_back(static_cast<char>(byte));
    }

    CHECK(saw_sleep);
    CHECK(program.target->halted());
    // Family stdio is DISPLAY, not the debug serial COM page.
    const std::string screen = display_text(*program.target);
    CHECK_MESSAGE(screen.find("sleep ok") != std::string::npos,
                  "adapter display:\n" << screen);
    CHECK_EQ(output, std::string());
}
