#pragma once

// The kr216 VM's typed run options (surface 2). The application layer fills this
// from the parsed command line; the machine engine never sees a string key.

#include <cstdint>
#include <string>

#include "krcm/app/app.h"
#include "kr216/machine.h"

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
    bool trace = false;
    bool trace_tail = false;
    bool trace_leave = false;
    bool trace_sp = false;
    bool trace_fault = false;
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

struct FsOptions {
    std::string root = ".";
    std::uint64_t quota = 1024U * 1024U;
    bool read_only = false;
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
    // Text-display font scale in percent (--display-font-scale); the presenter
    // default, 130%, matches the krdbg DISPLAY terminal.
    int font_scale = 130;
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
    FsOptions fs;
    InputOptions input;
    PresentationOptions presentation;
    ObservationOptions observation;
};

// The family Stats shape for one stopped machine: instructions and steps are the
// retired count, cycles the free-running counter, and traps is one when the run
// ended on a trap. Exposed so the family columns are testable without an image.
[[nodiscard]] krcm::app::Stats stats_for(const Machine& machine) noexcept;

// Runs one `vm` command with the typed options; fills the driver's Stats.
[[nodiscard]] krcm::app::Stop run_image(const RunOptions& options,
                                        const krcm::app::RunContext& context,
                                        krcm::app::Stats& stats);

}  // namespace kr216
