#pragma once

// Loopback HTTP debug front end for one DebugSession.
//
// The server is deliberately small: it owns one listening socket on
// 127.0.0.1, serves one request per connection and executes commands on the
// server thread in arrival order. It shares the normal debugger loader with
// the DAP front end through the same ServerConfig callback.

#include <cstdint>
#include <functional>
#include <string>

#include "krdbg/dap.h"

namespace krdbg {

class DebugSession;

namespace http {

struct ServerConfig {
    // Reuse the DAP launch/config glue: same loader, source roots and initial
    // stop. `initial_stop` is invoked after a successful load.
    dap::ServerConfig frontend;
    std::uint16_t port = 0;  // 0 asks the OS for a free port
    std::string token;       // required bearer token; never empty
    bool allow_writes = false;
    bool viewer = false;     // output-only viewer is added separately
    // Called on the server thread between requests and between run slices.
    // The viewer uses this to poll its window and render snapshots; it must
    // not send guest input or mutate the session.
    std::function<void()> idle_tick;
};

// Serves until the process is terminated. Prints one machine-readable ready
// line on stdout after binding. Returns a process-style status on startup
// failure.
int serve(DebugSession& session, ServerConfig config);

}  // namespace http
}  // namespace krdbg
