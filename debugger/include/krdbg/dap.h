#pragma once

// The Debug Adapter Protocol front end. It speaks the ordinary DAP wire format
// (stdio, Content-Length framed JSON) over one krdbg DebugSession, so a DAP
// client debugs the same neutral session the GUI does (PLAN.md M6.6.1,
// docs/working-debugger-plan.md P3.1 and §6.6).
//
// The protocol layer never names a VM: it only calls DebugSession (and the
// IDebugTarget through it). Loading a program is the one job it cannot do
// itself, because the demo's load path is where the adapter registry, the
// source roots and the project build live; the host injects it as a
// LaunchHandler. That keeps the GUI's single-source loading intact: a launch
// request and `--load` go through the same code path.

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace krdbg {

class DebugSession;

namespace dap {

// What a launch/attach request names to debug. The fields mirror the DAP
// arguments this adapter understands; an argument it does not understand is
// ignored rather than refused (the debugger has no plugin-defined schema).
struct LaunchRequest {
    std::string program;      // "program": a container image path
    std::string source;       // "source": a source file the debugger builds
    std::string project;      // "project": a project folder or .krproj file
    std::string target;       // "target": kr32, kr216 or kr232
    std::string source_root;  // "sourceRoot"
    std::string cwd;          // "cwd" (accepted, not applied: the process cwd
                              // is fixed before the protocol starts)
    std::vector<std::string> args;  // "args": guest arguments (accepted, no VM
                                    // consumes them today; see docs/dap.md)
    bool stop_at_entry = false;  // "stopAtEntry"/"stopOnEntry"
};

struct LaunchResult {
    bool loaded = false;       // true when this request loaded a program
    std::string program_path;  // the path actually loaded, if any
    std::string program_name;  // display name, usually the file name
};

// Loads the program a launch/attach request names. Returns false with an error
// for an unloadable program; the server turns that into a failed response.
using LaunchHandler =
    std::function<bool(const LaunchRequest&, LaunchResult&, std::string&)>;

struct ServerConfig {
    // Required only when the command line did not already load the program.
    LaunchHandler launch;
    // Applies the debugger's initial stop (the demo's run-to-main) after the
    // client has had its chance to set breakpoints, i.e. on
    // configurationDone. May be empty: the session then stops where it is.
    std::function<void()> initial_stop;
    // Searched after the path the client sent when answering a `source`
    // request, so a recorded relative source path resolves from the checkout.
    std::vector<std::string> source_roots;
    // True when a program was loaded before the first request (command-line
    // image, --load or --project), so launch/attach may omit one.
    bool preloaded = false;
    // Adapter id shown in the initialize response; "krdbg" unless a machine
    // wants to identify itself.
    std::string adapter_name = "krdbg";
};

// One DAP conversation over a byte stream. The stream is synchronous: the
// server reads a request, executes it and writes the response plus any events
// before reading the next request. `continue` therefore runs to a breakpoint,
// a halt or the run budget; `pause` cannot interrupt it (docs/dap.md records the
// gap). Unit tests drive a Server over string streams; the binary uses
// serve_stdio().
class Server {
public:
    Server(DebugSession& session, ServerConfig config, std::istream& in,
           std::ostream& out);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Serves until disconnect, terminate or the client closes the stream.
    // Returns 0 for a completed conversation, 2 for a protocol (framing or
    // JSON) failure.
    int serve();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The stdio entry point: switches the process's standard streams to binary mode
// (Windows' text mode would rewrite the '\n' bytes and invalidate the
// Content-Length count), then serves until the client disconnects.
int serve_stdio(DebugSession& session, ServerConfig config);

} // namespace dap
} // namespace krdbg
