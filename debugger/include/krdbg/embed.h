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
    std::string target;        // build target for --load sources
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
    // `dbg --dap`: speak the Debug Adapter Protocol on stdio instead of opening
    // the surface (PLAN.md M6.6.1, docs/dap.md). The VM host must declare the
    // option itself before this can be set from a `<vm> dbg` command line.
    bool dap = false;
    // `<vm> dbg` debugs one machine: its target is fixed and a project/source
    // for another model is refused. krdbg_demo leaves this false and offers the
    // target selector. The internal `--lock-target` CLI word carries it.
    bool target_locked = false;
    // `--http <port>`: serve the loopback HTTP debug API instead of opening
    // the debugger UI. Port 0 lets the OS choose. Mutually exclusive with dap.
    bool http = false;
    int http_port = 0;
    bool no_viewer = false;
    bool http_allow_writes = false;
};

// The krdbg_demo argument words for one request. `image_flag` is the machine's
// selector ("--kr32", "--kr216", "--kr232").
[[nodiscard]] std::vector<std::string> command_arguments(const DebugOptions& options,
                                                         std::string_view image_flag);

// The toolchain collection beside the executable (canonical bin/ or an
// installed prefix), or empty when none is found. Used when --toolchain is not
// given, so loading a source from the debugger window works out of the box.
[[nodiscard]] std::string default_toolchain_prefix();

// The checkout root: the nearest ancestor of the executable that holds the
// tree's CMakePresets.json or migration.md; the executable directory otherwise.
// This is where the load dialog and source roots start.
[[nodiscard]] std::string project_root();

int run(std::span<const std::string_view> arguments);

}  // namespace krdbg::embed
