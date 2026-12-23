#include "test_framework.h"

#include "process.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <signal.h>
#endif

namespace {

using krdbg::host::ProcessResult;
using krdbg::host::quote_windows_argument;
using krdbg::host::run_process;

// The helper is built beside this test executable (both are debugger targets
// with the same runtime output directory), including in a multi-config build.
std::filesystem::path helper_path() {
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH * 4] = {};
    const DWORD length = GetModuleFileNameW(
        nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || static_cast<std::size_t>(length) >= std::size(buffer)) {
        return {};
    }
    return std::filesystem::path(std::wstring(buffer, length))
        .parent_path() /
           "krdbg_process_helper.exe";
#else
    std::error_code error;
    const std::filesystem::path executable =
        std::filesystem::read_symlink("/proc/self/exe", error);
    if (error) {
        return {};
    }
    return executable.parent_path() / "krdbg_process_helper";
#endif
}

void check_quote(const std::wstring& argument, const std::wstring& expected) {
    CHECK(quote_windows_argument(argument) == expected);
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    std::ostringstream content;
    content << input.rdbuf();
    return content.str();
}

} // namespace

KRDBG_TEST(process_windows_quoting_table) {
    check_quote(L"plain", L"plain");
    check_quote(L"", L"\"\"");
    // No whitespace or quote: the wrapper is omitted, so a bare trailing
    // backslash is already safe.
    check_quote(L"C:\\tools\\", L"C:\\tools\\");
    // Whitespace plus a trailing backslash: the backslash must be doubled so it
    // does not escape the closing quote.
    check_quote(L"C:\\Program Files\\krc\\",
                L"\"C:\\Program Files\\krc\\\\\"");
    check_quote(L"two words", L"\"two words\"");
    check_quote(L"a b\\", L"\"a b\\\\\"");
    check_quote(L"quote\"inside", L"\"quote\\\"inside\"");
    check_quote(std::wstring(L"a") + std::wstring(2, L'\\') + L"\"b",
                std::wstring(L"\"a") + std::wstring(5, L'\\') + L"\"b\"");
    check_quote(std::wstring(L"a b") + std::wstring(2, L'\\'),
                std::wstring(L"\"a b") + std::wstring(4, L'\\') + L"\"");
}

KRDBG_TEST(process_child_receives_quoted_argv) {
    const std::filesystem::path helper = helper_path();
    CHECK(!helper.empty());
    if (helper.empty()) {
        return;
    }
    // The quoted, empty, embedded-quote and trailing-backslash arguments all
    // have to arrive unchanged after the Windows command line is parsed by the
    // child's runtime.
    const std::vector<std::string> arguments = {
        "--echo-argv", "plain", "", "two words",
        "C:\\Program Files\\krc\\", "C:\\tools\\", "quote\"inside",
        "a b\\\\", "a b\\", "end"};
    const ProcessResult result =
        run_process(helper, arguments, {}, std::chrono::seconds(30));
    CHECK_EQ(result.exit_code, 0);
    CHECK(!result.timed_out);
    std::string expected;
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        expected += arguments[index];
        expected += '\n';
    }
    CHECK_EQ(result.output, expected);
}

KRDBG_TEST(process_grandchild_holding_pipe_does_not_defer_completion) {
    const std::filesystem::path helper = helper_path();
    CHECK(!helper.empty());
    if (helper.empty()) {
        return;
    }
    // The helper's grandchild sleeps ten seconds with the inherited write end
    // still open. Completion is the child's exit, not pipe EOF: the call must
    // return on the parent's `parent-done` exit, well before the grandchild.
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result =
        run_process(helper, {"--spawn-holder"}, {}, std::chrono::seconds(8));
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    CHECK(!result.timed_out);
    CHECK_EQ(result.exit_code, 0);
    CHECK(result.output.find("parent-done") != std::string::npos);
    CHECK(elapsed < 5000);
}

KRDBG_TEST(process_large_output_is_drained_while_waiting) {
    const std::filesystem::path helper = helper_path();
    CHECK(!helper.empty());
    if (helper.empty()) {
        return;
    }
    // More than the pipe buffer: a wait-before-read implementation would
    // deadlock here.
    const ProcessResult result = run_process(
        helper, {"--write-bytes", "200000"}, {}, std::chrono::seconds(30));
    CHECK(!result.timed_out);
    CHECK_EQ(result.exit_code, 0);
    CHECK_EQ(result.output.size(), static_cast<std::size_t>(200000));
    CHECK(result.output.find_first_not_of('x') == std::string::npos);
}

KRDBG_TEST(process_timeout_terminates_child_with_diagnostic) {
    const std::filesystem::path helper = helper_path();
    CHECK(!helper.empty());
    if (helper.empty()) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result =
        run_process(helper, {"--sleep", "5000"}, {},
                    std::chrono::milliseconds(200));
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    CHECK(result.timed_out);
    CHECK_EQ(result.exit_code, 124);
    CHECK(result.output.find("timed out") != std::string::npos);
    CHECK(elapsed < 3000);
}

KRDBG_TEST(process_timeout_terminates_descendants) {
    const std::filesystem::path helper = helper_path();
    CHECK(!helper.empty());
    if (helper.empty()) {
        return;
    }
    const auto stamp = static_cast<long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    // Keep the scratch marker under the CTest working directory inside the
    // workspace: the system temp directory can be unwritable under host write
    // confinement, and the helper inherits this same working directory.
    const std::filesystem::path marker =
        std::filesystem::current_path() /
        ("krdbg-process-tree-" + std::to_string(stamp) + ".log");
    std::error_code error;
    std::filesystem::remove(marker, error);
    // The helper spawns a grandchild that inherits stdout and appends a tick
    // every 50 ms. A timeout must terminate the whole tree; otherwise the tick
    // file keeps growing after run_process has returned.
    const ProcessResult result = run_process(
        helper, {"--spawn-loop", "10000", marker.string()}, {},
        std::chrono::milliseconds(2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::string first = read_file(marker);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const std::string second = read_file(marker);
    std::filesystem::remove(marker, error);
    CHECK(result.timed_out);
    CHECK_EQ(result.exit_code, 124);
    CHECK(!first.empty());
    CHECK_EQ(first, second);
}

#if !defined(_WIN32)
KRDBG_TEST(process_posix_child_resets_ignored_signal_disposition) {
    const std::filesystem::path helper = helper_path();
    CHECK(!helper.empty());
    if (helper.empty()) {
        return;
    }
    struct sigaction previous {};
    CHECK(sigaction(SIGUSR1, nullptr, &previous) == 0);
    struct sigaction ignored {};
    ignored.sa_handler = SIG_IGN;
    sigemptyset(&ignored.sa_mask);
    CHECK(sigaction(SIGUSR1, &ignored, nullptr) == 0);
    const ProcessResult result = run_process(
        helper, {"--signal-state", std::to_string(SIGUSR1)}, {},
        std::chrono::seconds(30));
    CHECK(sigaction(SIGUSR1, &previous, nullptr) == 0);
    // exec would keep SIG_IGN unless the forked child resets dispositions.
    CHECK(!result.timed_out);
    CHECK_EQ(result.exit_code, 0);
}
#endif
