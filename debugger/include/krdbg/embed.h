#pragma once

// The embedded debugger entry: the same host, surfaces and render loop the
// krdbg_demo binary uses, callable in-process. A VM's `dbg` command builds its
// typed request, turns it into the demo grammar and hands it here; the demo's
// main is a thin wrapper around the same function.
//
// The arguments are the command-line words after the program name, in the
// krdbg_demo grammar ("--kr32 <image>", "--headless", "--frames N", ...).
// Returns the process status the caller should exit with: 0 for a normal
// session, 2 for a usage error, 1 for a load failure.

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace krdbg::embed {

// One machine's debug session request, filled from its surface-2 options.
struct DebugOptions {
    std::string image;         // container image; empty when not given
    bool embedded_os = false;  // kr32's `dbg os`
    std::string load;          // --load source or image
    std::string toolchain;     // --toolchain prefix (with --load of a source)
    std::string source_root;   // --source-root
    bool source_root_set = false;
    long break_line = 0;
    long instructions = 0;     // --run
    long frames = 0;
    bool headless = false;
    bool no_stop_at_main = false;
    bool print_status = false;
};

// The krdbg_demo argument words for one request. `image_flag` is the machine's
// selector ("--kr32", "--kr216", "--kr232"); `embedded_os` selects its "-os" form.
[[nodiscard]] std::vector<std::string> command_arguments(const DebugOptions& options,
                                                         std::string_view image_flag);

int run(std::span<const std::string_view> arguments);

}  // namespace krdbg::embed
