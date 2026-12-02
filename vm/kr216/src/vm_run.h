#pragma once

// The kr216 VM's typed run options (surface 2). The application layer fills this
// from the parsed command line; the machine engine never sees a string key.

#include <cstdint>
#include <string>

#include "krcm/app/app.h"

namespace kr216 {

// The emulator's presentation request, resolved by the application layer.
enum class DisplayMode : std::uint8_t { Auto = 0, Window = 1, Headless = 2 };

struct LoadOptions {
    std::string image_path;
};

struct ExecutionOptions {
    std::uint64_t max_steps = 0;  // 0 = run until the machine stops
};

struct DebugOptions {
    std::uint16_t break_address = 0;
    bool want_break = false;
    unsigned break_limit = 1;
    std::uint16_t watch_address = 0;
    bool want_watch = false;
    std::uint16_t watch_page = 0;
    bool want_watch_page = false;
    bool watch_fp = false;
    std::string symbols_path;
};

struct InputOptions {
    bool console = false;
    std::string console_input;
    bool display_input_given = false;
    std::string display_input;
};

struct PresentationOptions {
    DisplayMode display = DisplayMode::Window;
    bool display_given = false;
    std::string screenshot;
};

struct ObservationOptions {
    bool transcript = false;   // --dump display
    bool disassembly = false;  // --dump disassembly
    bool stats = false;        // the driver formats it; the VM fills Stats
};

struct RunOptions {
    LoadOptions load;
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

}  // namespace kr216
