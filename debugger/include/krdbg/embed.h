#pragma once

// The embedded debugger entry: the same host, surfaces and render loop the
// krdbg_demo binary uses, callable in-process. A VM's `dbg` command builds the
// argument list from its typed options and hands it here; the demo's main is a
// thin wrapper around the same function.
//
// The arguments are the command-line words After the program name, in the
// krdbg_demo grammar (`--kr32 <image>`, `--headless`, `--frames N`, ...).
// Returns the process status the caller should exit with: 0 for a normal
// session, 2 for a usage error, 1 for a load failure.

#include <span>
#include <string_view>

namespace krdbg::embed {

int run(std::span<const std::string_view> arguments);

}  // namespace krdbg::embed
