#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace krdbg::host {

struct ProcessResult {
    int exit_code = -1;
    std::string output;
    bool timed_out = false;
};

// Runs one executable without a shell, capturing stdout and stderr together.
// `working_directory` is empty to inherit the host's current directory.
// Completion is the child's exit, not pipe EOF: a descendant that inherited the
// pipe write end cannot keep the call waiting. `timeout` is opt-in: the default
// (zero) waits without a deadline, so build tools are never killed by a
// routine compile/link that runs long. A positive timeout bounds the wait; on
// expiry the child and its process group/descendants are terminated and a
// diagnostic is appended to `output` (`timed_out` is set, `exit_code` is 124).
ProcessResult run_process(const std::filesystem::path& executable,
                          const std::vector<std::string>& arguments,
                          const std::filesystem::path& working_directory = {},
                          std::chrono::milliseconds timeout =
                              std::chrono::milliseconds::zero());

// Quotes one argument for a Windows command line using the Microsoft C runtime
// / CommandLineToArgvW rules: backslashes before a quote, and trailing
// backslashes before the closing quote, are doubled; embedded quotes are
// escaped. Exposed so the quoting table can be tested on every host; only the
// Win32 run_process path consumes it.
std::wstring quote_windows_argument(const std::wstring& argument);

} // namespace krdbg::host
