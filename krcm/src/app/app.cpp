#include "krcm/app/app.h"

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include "krcm/surface2/help.h"
#include "krcm/surface2/parse.h"

namespace krcm::app {
namespace {

std::string_view basename(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// "kr232.exe" names kr232; the suffix is a host detail, not part of the name.
std::string_view strip_executable_suffix(std::string_view name) {
    constexpr std::string_view kSuffix = ".exe";
    if (name.size() > kSuffix.size() &&
        name.substr(name.size() - kSuffix.size()) == kSuffix) {
        return name.substr(0, name.size() - kSuffix.size());
    }
    return name;
}

void print_error(const RunContext& context, surface2::VmId vm, std::string_view message) {
    std::fprintf(context.err, "%s: %s\n", std::string(surface2::vm_name(vm)).c_str(),
                 std::string(message).c_str());
}

bool wants(std::span<const std::string_view> argv, std::string_view flag) {
    for (const auto& argument : argv) {
        if (argument == flag) {
            return true;
        }
    }
    return false;
}

bool stdin_is_a_terminal() {
#if defined(_WIN32)
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

}  // namespace

std::optional<surface2::VmId> vm_for_executable(std::string_view name) noexcept {
    const std::string_view program = strip_executable_suffix(basename(name));
    if (program == "kr32") {
        return surface2::VmId::Kr32;
    }
    if (program == "kr216") {
        return surface2::VmId::Kr216;
    }
    if (program == "kr232") {
        return surface2::VmId::Kr232;
    }
    return std::nullopt;
}

int status_for(Stop stop) noexcept {
    switch (stop.kind) {
    case StopKind::Clean:
        return stop.guest_status;
    case StopKind::Budget:
        return 124;
    case StopKind::Trap:
        return 126;
    case StopKind::HostError:
    case StopKind::Usage:
        return 125;
    }
    return 125;
}

int run(std::span<const std::string_view> argv, App& app, RunContext& context) {
    if (argv.empty()) {
        std::fputs("krcm: no executable name\n", context.err);
        return 125;
    }
    const auto vm = vm_for_executable(argv[0]);
    if (!vm) {
        std::fprintf(context.err, "%s: unknown machine executable; expected kr32, kr216 or kr232\n",
                     std::string(basename(argv[0])).c_str());
        return 125;
    }

    // help/version/schema are handled before the VM is configured (§2), so they
    // work even when the machine would fail to initialise.
    const auto arguments = argv.subspan(1);
    if (!arguments.empty() && arguments[0] == "help") {
        const std::string_view command = arguments.size() > 1 ? arguments[1] : std::string_view{};
        const std::string text = surface2::help_text(*vm, command);
        std::fwrite(text.data(), 1, text.size(), context.out);
        return 0;
    }
    if (wants(arguments, "-h") || wants(arguments, "--help")) {
        const std::string text = surface2::help_text(*vm);
        std::fwrite(text.data(), 1, text.size(), context.out);
        return 0;
    }
    if (wants(arguments, "--version")) {
        const std::string text = surface2::version_text(*vm);
        std::fwrite(text.data(), 1, text.size(), context.out);
        return 0;
    }
    if (wants(arguments, "--dump-schema")) {
        const std::string text = surface2::schema_json();
        std::fwrite(text.data(), 1, text.size(), context.out);
        return 0;
    }

    std::vector<std::string_view> args(arguments.begin(), arguments.end());
    auto parsed = surface2::parse(*vm, args);
    if (!parsed.ok) {
        std::fprintf(context.err, "%s\n", parsed.error.c_str());
        return 125;
    }

    Reader reader(parsed.parsed);
    reader.set_vm(*vm);
    const Result configured = app.configure(reader);
    if (!configured.ok) {
        print_error(context, *vm, configured.message);
        return 125;
    }
    // A declared option the VM never read is a driver bug rather than a user
    // error: the phase's coverage test asserts it is empty, and the driver does
    // not turn it into a status here.

    context.stdin_is_terminal = stdin_is_a_terminal();
    context.guest_args = std::span<const std::string_view>(parsed.parsed.guest_args.data(),
                                                          parsed.parsed.guest_args.size());
    const Stop stop = app.run(context);
    if (parsed.parsed.has("--stats")) {
        const Stats stats = app.stats();
        std::fprintf(context.out,
                     "stats: instructions=%llu cycles=%llu traps=%llu steps=%llu\n",
                     static_cast<unsigned long long>(stats.instructions),
                     static_cast<unsigned long long>(stats.cycles),
                     static_cast<unsigned long long>(stats.traps),
                     static_cast<unsigned long long>(stats.steps));
    }
    return status_for(stop);
}

int run(int argc, char** argv, App& app) {
    std::vector<std::string_view> arguments;
    arguments.reserve(static_cast<std::size_t>(argc));
    for (int index = 0; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    RunContext context;
    return run(arguments, app, context);
}

}  // namespace krcm::app
