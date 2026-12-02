#pragma once

// `krcm::app` — the surface-2 driver (`cli-contract.md` §6).
//
// The driver owns the process: it resolves the machine from the executable name,
// pre-scans help/version/schema (which work before the VM is configured), parses
// the command line with the surface-2 model, hands a typed Reader to the VM's
// configure step, runs it, formats the stats and maps the Stop to the process
// status. No exception crosses this boundary; a failure is a Result.

#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "krcm/app/reader.h"
#include "krcm/surface2/model.h"

namespace krcm::app {

enum class StopKind : std::uint8_t { Clean, Budget, Trap, HostError, Usage };

struct Stop {
    StopKind kind = StopKind::Clean;
    int guest_status = 0;
};

struct Stats {
    std::uint64_t instructions = 0;
    std::uint64_t cycles = 0;
    std::uint64_t traps = 0;
    std::uint64_t steps = 0;
};

struct RunContext {
    std::FILE* out = stdout;
    std::FILE* err = stderr;
    bool stdin_is_terminal = false;
    std::span<const std::string_view> guest_args;
};

struct Result {
    bool ok = true;
    std::string message;
};

class App {
public:
    virtual ~App() = default;

    // The spec this machine implements. The family spec is the default; a VM
    // overrides only if it ever needs a narrower table.
    [[nodiscard]] virtual const surface2::Spec& spec() const { return surface2::spec(); }

    // Typed conversion, exactly once. The Reader records what it takes, so a test
    // can assert that every declared option is consumed.
    virtual Result configure(Reader& reader) = 0;

    virtual Stop run(const RunContext& context) = 0;

    // Filled during run; the driver formats --stats from it (decision E).
    [[nodiscard]] virtual Stats stats() const noexcept { return {}; }
};

// The process entry: argv[0] names the executable (kr32, kr216 or kr232).
[[nodiscard]] int run(int argc, char** argv, App& app);

// The testable entry: argv includes the executable name; the context carries the
// streams, guest arguments and terminal state.
[[nodiscard]] int run(std::span<const std::string_view> argv, App& app,
                      RunContext& context);

// The status mapping, exposed so a VM test can assert it without a process.
[[nodiscard]] int status_for(Stop stop) noexcept;

// The VM an executable name names, or nothing for an unknown name.
[[nodiscard]] std::optional<surface2::VmId> vm_for_executable(std::string_view name) noexcept;

// One executable-linked entry point calls this; the VM defines it.
[[nodiscard]] std::unique_ptr<App> make_app();

}  // namespace krcm::app
