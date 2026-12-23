// Helper process for tests/test_process.cpp. Modes:
//   --echo-argv               print each argument after the mode on its own line
//   --spawn-holder            spawn a sleeping grandchild that inherits stdout,
//                             print parent-done and exit without waiting for it
//   --sleep <ms>              sleep for the requested time
//   --write-bytes <count>     write `count` 'x' bytes to stdout
//   --touch-loop <ms> <file>  append ticks to `<file>` until `<ms>` elapsed
//   --spawn-loop <ms> <file>  run `--touch-loop` in a grandchild, then sleep
//   --signal-state <signum>   POSIX: exit 0 when the signal is SIG_DFL
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#define NOMINMAX
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace {

void touch_loop(int milliseconds, const char* path) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(milliseconds);
    for (;;) {
        {
            std::ofstream file(path, std::ios::binary | std::ios::app);
            if (file) {
                file << "tick\n";
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(),
                        static_cast<int>(text.size()), result.data(), size);
    return result;
}
#endif

} // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc < 2) {
        return 2;
    }
    const std::string_view mode(argv[1]);
    if (mode == "--echo-argv") {
        for (int index = 2; index < argc; ++index) {
            const char* text = argv[index];
            std::fwrite(text, 1, std::strlen(text), stdout);
            std::fputc('\n', stdout);
        }
        return 0;
    }
    if (mode == "--sleep") {
        const int milliseconds = argc > 2 ? std::atoi(argv[2]) : 1000;
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
        return 0;
    }
    if (mode == "--write-bytes") {
        long long remaining = argc > 2 ? std::atoll(argv[2]) : 0;
        const std::string block(4096, 'x');
        while (remaining > 0) {
            const std::size_t chunk = static_cast<std::size_t>(
                remaining < static_cast<long long>(block.size())
                    ? remaining
                    : static_cast<long long>(block.size()));
            if (std::fwrite(block.data(), 1, chunk, stdout) != chunk) {
                return 3;
            }
            remaining -= static_cast<long long>(chunk);
        }
        return 0;
    }
    if (mode == "--touch-loop") {
        const int milliseconds = argc > 2 ? std::atoi(argv[2]) : 1000;
        const char* path = argc > 3 ? argv[3] : "";
        touch_loop(milliseconds, path);
        return 0;
    }
    if (mode == "--spawn-loop") {
        const int milliseconds = argc > 2 ? std::atoi(argv[2]) : 1000;
        const char* path = argc > 3 ? argv[3] : "";
#if defined(_WIN32)
        wchar_t executable[MAX_PATH * 4] = {};
        const DWORD length =
            GetModuleFileNameW(nullptr, executable,
                               static_cast<DWORD>(std::size(executable)));
        if (length == 0 ||
            static_cast<std::size_t>(length) >= std::size(executable)) {
            return 3;
        }
        std::wstring command = L"\"" + std::wstring(executable, length) +
                               L"\" --touch-loop " +
                               std::to_wstring(milliseconds) + L" \"" +
                               widen(path) + L"\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                            &process)) {
            return 3;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
#else
        const pid_t child = fork();
        if (child < 0) {
            return 3;
        }
        if (child == 0) {
            touch_loop(milliseconds, path);
            _exit(0);
        }
#endif
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
        return 0;
    }
    if (mode == "--spawn-holder") {
#if defined(_WIN32)
        wchar_t executable[MAX_PATH * 4] = {};
        const DWORD length =
            GetModuleFileNameW(nullptr, executable,
                               static_cast<DWORD>(std::size(executable)));
        if (length == 0 ||
            static_cast<std::size_t>(length) >= std::size(executable)) {
            return 3;
        }
        std::wstring command = L"\"" + std::wstring(executable, length) +
                               L"\" --sleep 10000";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                            &process)) {
            return 3;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
#else
        const pid_t child = fork();
        if (child < 0) {
            return 3;
        }
        if (child == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10000));
            _exit(0);
        }
#endif
        std::fputs("parent-done\n", stdout);
        std::fflush(stdout);
        return 0;
    }
#if !defined(_WIN32)
    if (mode == "--signal-state") {
        if (argc < 3) {
            return 2;
        }
        const int number = std::atoi(argv[2]);
        struct sigaction current {};
        if (sigaction(number, nullptr, &current) != 0) {
            return 2;
        }
        return current.sa_handler == SIG_DFL ? 0 : 1;
    }
#endif
    return 2;
}
