#pragma once

// The kr232 VM's typed run options (surface 2). The application layer fills this
// from the parsed command line; the machine engine never sees a string key.
//
// The options are grouped by subsystem, and each group is passed to the code that
// owns it (loader, execution, debug instruments, presentation, observation) so a
// subsystem can be tested without a command line.

#include <cstdint>
#include <string>
#include <vector>

#include "krcm/app/app.h"

#include "display.h"

namespace kr232 {

struct LoadOptions {
    std::string image_path;
    std::uint32_t base = 0;      // 0 = read the entry from the reset word at 0x0100
    bool flat = false;           // force a raw image, ignoring a container header
    std::string user_path;       // --user: the user program beside a kernel image
};

struct ExecutionOptions {
    std::uint64_t max_steps = 0;  // 0 = run until the machine stops
    bool trace = false;
};

struct DebugOptions {
    std::uint32_t break_address = 0;
    bool want_break = false;
    unsigned break_limit = 1;
    std::uint32_t watch_address = 0;
    bool want_watch = false;
    std::uint32_t watch_page = 0;
    bool want_watch_page = false;
    bool watch_fp = false;
    std::string symbols_path;
};

struct InputOptions {
    bool console = false;
    std::string display_input;    // text queued on the display before the run
    std::string console_input;    // bytes queued on the console device (G-008)
    std::string keyboard_input;   // ASCII text turned into keyboard events (G-008)
    bool stdin_fallback = false;
};

struct PresentationOptions {
    DisplayOptions display;
    bool display_given = false;
};

// The sandboxed host filesystem (kr232-devices.md §11), the same knobs as kr32.
struct HostFsOptions {
    std::string root = ".";
    bool read_only = false;
    std::uint64_t quota = 1024U * 1024U;  // 0 = unlimited
};

struct ObservationOptions {
    bool frame_hash = false;      // --dump frame-hash
    std::string transcript;       // --dump display (one occurrence is enough)
    bool want_transcript = false;
    bool want_disassembly = false;
    bool stats = false;           // the driver formats it; the VM fills Stats
};

struct RunOptions {
    LoadOptions load;
    HostFsOptions fs;
    ExecutionOptions execution;
    DebugOptions debug;
    InputOptions input;
    PresentationOptions presentation;
    ObservationOptions observation;
};

// Runs one `vm` command with the typed options; fills the driver's Stats.
[[nodiscard]] krcm::app::Stop run_image(const RunOptions& options,
                                        const krcm::app::RunContext& context,
                                        krcm::app::Stats& stats);

}  // namespace kr232

