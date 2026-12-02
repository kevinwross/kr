#pragma once

// The kr32 VM's typed run options (surface 2). The application layer fills this
// from the parsed command line; the machine engine never sees a string key.

#include <cstdint>
#include <string>

#include "krcm/app/app.h"

namespace kr32 {

struct LoadOptions {
    std::string program;
    std::string bios;
    bool os = false;        // the os command: boot KR32OS
    bool embedded = false;  // boot the images built into the executable
    bool flat = false;      // force the raw-image path even for a container magic
    std::uint32_t base = 0x0001'0000;
    std::uint32_t ram_size = 0;  // 0 = the machine default
};

struct ExecutionOptions {
    std::uint64_t max_steps = 1'000'000;  // 0 = run until the machine stops
    bool trace = false;
};

struct DebugOptions {
    std::string symbols_path;
    std::uint32_t break_address = 0;
    bool want_break = false;
    unsigned break_limit = 1;
    std::uint32_t watch_address = 0;
    bool want_watch = false;
    std::uint32_t watch_page = 0;
    bool want_watch_page = false;
    bool watch_fp = false;
    bool trace_tail = false;
    bool trace_leave = false;
    bool trace_sp = false;
    bool trace_fault = false;
};

struct FsOptions {
    std::string root;
    std::uint32_t quota = 0;
    bool read_only = false;
};

struct InputOptions {
    bool console = false;
    std::string console_input;
    std::string serial_input;
};

struct ObservationOptions {
    bool stats = false;
    bool disassembly = false;  // --dump disassembly: print the loaded image's listing
};

struct RunOptions {
    LoadOptions load;
    ExecutionOptions execution;
    DebugOptions debug;
    FsOptions fs;
    InputOptions input;
    ObservationOptions observation;
};

// Runs one `vm` or `os` command with the typed options; fills the driver's Stats.
[[nodiscard]] krcm::app::Stop run_image(const RunOptions& options,
                                        const krcm::app::RunContext& context,
                                        krcm::app::Stats& stats);

}  // namespace kr32
