#include "process.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef NSIG
#define NSIG 65
#endif
#endif

namespace krdbg::host {
namespace {

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()),
                                         nullptr, 0);
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), size);
    return result;
}
#endif

void append_timeout_diagnostic(ProcessResult& result,
                               std::chrono::milliseconds timeout) {
    if (!result.output.empty() && result.output.back() != '\n') {
        result.output += '\n';
    }
    result.output += "[run_process: timed out after " +
                     std::to_string(timeout.count()) +
                     " ms; child process terminated]\n";
}

} // namespace

std::wstring quote_windows_argument(const std::wstring& argument) {
    // An empty argument still needs quotes, or it disappears from the child's
    // argv. Arguments without whitespace or quotes need no wrapper: in
    // particular a bare trailing backslash is safe when nothing follows it.
    if (!argument.empty() &&
        argument.find_first_of(L" \t\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring result;
    result.reserve(argument.size() + 2);
    result.push_back(L'"');
    std::size_t backslashes = 0;
    for (const wchar_t ch : argument) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            // 2n backslashes plus the one that escapes the quote.
            result.append(2 * backslashes + 1, L'\\');
            result.push_back(L'"');
            backslashes = 0;
            continue;
        }
        if (backslashes != 0) {
            result.append(backslashes, L'\\');
            backslashes = 0;
        }
        result.push_back(ch);
    }
    // Trailing backslashes precede the closing quote, so every one is doubled.
    result.append(2 * backslashes, L'\\');
    result.push_back(L'"');
    return result;
}

ProcessResult run_process(const std::filesystem::path& executable,
                          const std::vector<std::string>& arguments,
                          const std::filesystem::path& working_directory,
                          std::chrono::milliseconds timeout) {
    ProcessResult result;
#if defined(_WIN32)
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &attributes, 0)) {
        result.output = "CreatePipe failed";
        return result;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring command_line = quote_windows_argument(executable.wstring());
    for (const std::string& argument : arguments) {
        command_line += L" ";
        command_line += quote_windows_argument(widen(argument));
    }
    const std::wstring directory = working_directory.empty()
                                       ? std::wstring{}
                                       : working_directory.wstring();
    // Put the child in a job object so a timeout can terminate the whole build
    // tree, not only the direct child. Create it suspended until it is assigned
    // so a fast child cannot spawn a descendant outside the job first.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    DWORD creation_flags = CREATE_NO_WINDOW;
    if (job != nullptr) {
        creation_flags |= CREATE_SUSPENDED;
    }
    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(
        executable.wstring().c_str(), command_line.data(), nullptr, nullptr,
        TRUE, creation_flags, nullptr,
        directory.empty() ? nullptr : directory.c_str(), &startup, &process);
    const DWORD create_error = started ? 0 : GetLastError();
    CloseHandle(write_pipe);
    if (!started) {
        CloseHandle(read_pipe);
        if (job != nullptr) {
            CloseHandle(job);
        }
        result.output = "CreateProcess failed: " +
                        std::to_string(static_cast<unsigned long>(create_error));
        return result;
    }
    if (job != nullptr) {
        if (!AssignProcessToJobObject(job, process.hProcess)) {
            // A host job may forbid nesting on old Windows; fall back to the
            // direct-child kill path rather than failing the invocation.
            CloseHandle(job);
            job = nullptr;
        }
        ResumeThread(process.hThread);
    }

    // Read what is available without blocking, so a build tool that writes a
    // lot of output cannot fill the pipe, and so the wait below never depends
    // on pipe EOF. Completion is the child's exit; a descendant that inherited
    // the write end can keep it open after the child has exited.
    const auto deadline =
        timeout.count() > 0
            ? std::chrono::steady_clock::now() + timeout
            : std::chrono::steady_clock::time_point::max();
    std::array<char, 4096> buffer{};
    const DWORD buffer_capacity = static_cast<DWORD>(buffer.size());
    bool timed_out = false;
    bool exited = false;
    const auto drain_available = [&](bool check_deadline) {
        for (;;) {
            if (check_deadline &&
                std::chrono::steady_clock::now() >= deadline) {
                timed_out = true;
                return;
            }
            DWORD available = 0;
            if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available,
                               nullptr) ||
                available == 0) {
                return;
            }
            const DWORD chunk =
                available < buffer_capacity ? available : buffer_capacity;
            DWORD read = 0;
            if (!ReadFile(read_pipe, buffer.data(), chunk, &read, nullptr) ||
                read == 0) {
                return;
            }
            result.output.append(buffer.data(), read);
        }
    };
    for (;;) {
        drain_available(true);
        if (timed_out) {
            break;
        }
        const DWORD wait = WaitForSingleObject(process.hProcess, 0);
        if (wait == WAIT_OBJECT_0) {
            exited = true;
            drain_available(false);
            break;
        }
        if (wait == WAIT_FAILED) {
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            break;
        }
        Sleep(5);
    }

    const auto terminate_tree = [&](UINT code) {
        if (job != nullptr) {
            TerminateJobObject(job, code);
        } else {
            TerminateProcess(process.hProcess, code);
        }
    };
    if (timed_out) {
        terminate_tree(124);
        WaitForSingleObject(process.hProcess, 5000);
        result.timed_out = true;
        result.exit_code = 124;
        append_timeout_diagnostic(result, timeout);
    } else if (exited) {
        DWORD exit_code = 1;
        GetExitCodeProcess(process.hProcess, &exit_code);
        result.exit_code = static_cast<int>(exit_code);
    } else {
        // The wait itself failed; do not leave the child running.
        terminate_tree(1);
        WaitForSingleObject(process.hProcess, 5000);
        result.exit_code = 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    if (job != nullptr) {
        CloseHandle(job);
    }
    return result;
#else
    int pipes[2] = {-1, -1};
    if (pipe(pipes) != 0) {
        result.output = std::string("pipe failed: ") + std::strerror(errno);
        return result;
    }
    // Build argv before fork so the child performs no allocation between fork
    // and exec.
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(executable.c_str()));
    for (const std::string& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);

    const pid_t child = fork();
    if (child < 0) {
        close(pipes[0]);
        close(pipes[1]);
        result.output = std::string("fork failed: ") + std::strerror(errno);
        return result;
    }
    if (child == 0) {
        close(pipes[0]);
        dup2(pipes[1], STDOUT_FILENO);
        dup2(pipes[1], STDERR_FILENO);
        close(pipes[1]);
        // Lead our own process group so a timeout can terminate descendants
        // that inherited the output pipe as well as the direct child.
        (void)setpgid(0, 0);
        // exec preserves ignored signal dispositions and the signal mask. A
        // build tool must start with the defaults, not whatever the debugger
        // happened to ignore or block.
        for (int signal = 1; signal < NSIG; ++signal) {
            if (signal == SIGKILL || signal == SIGSTOP) {
                continue;
            }
            struct sigaction action {};
            action.sa_handler = SIG_DFL;
            sigemptyset(&action.sa_mask);
            action.sa_flags = 0;
            sigaction(signal, &action, nullptr);
        }
        sigset_t empty_mask;
        sigemptyset(&empty_mask);
        sigprocmask(SIG_SETMASK, &empty_mask, nullptr);
        if (!working_directory.empty()) {
            if (chdir(working_directory.c_str()) != 0) {
                _exit(127);
            }
        }
        execv(executable.c_str(), argv.data());
        _exit(127);
    }
    close(pipes[1]);
    // Both sides set the process group so the group exists before either can
    // race ahead to spawn descendants. Failure means the child is already
    // reaped or the group is set; it is not fatal.
    (void)setpgid(child, child);
    // Readiness is tested with poll() instead of making the descriptor
    // non-blocking: poll is reliable even where fcntl(F_SETFL) would fail, and
    // a read is only issued when data/EOF is already available. A grandchild
    // holding the write end therefore cannot block the drain or defer exit.
    const auto readable = [&]() {
        struct pollfd descriptor {};
        descriptor.fd = pipes[0];
        descriptor.events = POLLIN;
        for (;;) {
            const int ready = poll(&descriptor, 1, 0);
            if (ready > 0) {
                return (descriptor.revents &
                        (POLLIN | POLLHUP | POLLERR)) != 0;
            }
            if (ready < 0 && errno == EINTR) {
                continue;
            }
            return false;
        }
    };
    const auto deadline =
        timeout.count() > 0
            ? std::chrono::steady_clock::now() + timeout
            : std::chrono::steady_clock::time_point::max();
    std::array<char, 4096> buffer{};
    bool timed_out = false;
    bool exited = false;
    int status = 0;
    const auto drain_available = [&](bool check_deadline) {
        for (;;) {
            if (check_deadline &&
                std::chrono::steady_clock::now() >= deadline) {
                timed_out = true;
                return;
            }
            if (!readable()) {
                return;
            }
            const ssize_t read =
                ::read(pipes[0], buffer.data(), buffer.size());
            if (read > 0) {
                result.output.append(buffer.data(),
                                     static_cast<std::size_t>(read));
                continue;
            }
            if (read < 0 && errno == EINTR) {
                continue;
            }
            return;
        }
    };
    for (;;) {
        drain_available(true);
        if (timed_out) {
            break;
        }
        const pid_t done = waitpid(child, &status, WNOHANG);
        if (done == child) {
            exited = true;
            drain_available(false);
            break;
        }
        if (done < 0 && errno != EINTR) {
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto terminate_tree = [child]() {
        // The child leads its own group; kill the group first, then the direct
        // child as a fallback in case the group setup was refused.
        (void)kill(-child, SIGKILL);
        (void)kill(child, SIGKILL);
    };
    if (timed_out) {
        terminate_tree();
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        result.timed_out = true;
        result.exit_code = 124;
        append_timeout_diagnostic(result, timeout);
    } else if (exited) {
        result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    } else {
        terminate_tree();
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        result.exit_code = 1;
    }
    close(pipes[0]);
    return result;
#endif
}

} // namespace krdbg::host
