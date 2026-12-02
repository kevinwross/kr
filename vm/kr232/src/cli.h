#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "krcm/vmcli/parse.h"
#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

// kr232's adoption of the `krvm surface 1` CLI (ADR 0074, docs/vm-cli.md in the
// compiler checkout). The family tables live in `krcm::vmcli`; this header declares
// the VmSpec the executable parses against and the exit-status mapping, so the
// emulator and its unit tests read one copy.
//
// The VmSpec carries only the three kr232 extensions from the family table. Host
// options the frozen surface declares for kr232 (`--quiet`, `--display`,
// `--display-source`, `--screenshot`) are core rows now: the parser and the
// generated help read them from `krcm::vmcli::kCoreOptions`, so they are not
// repeated here and `--dump-schema` keeps printing the family document.
namespace kr232::cli {

// The three kr232 extensions from `krcm::vmcli`. They are copied from the family
// table rather than repeated, so a change there reaches this VmSpec.
inline constexpr std::array<krcm::vmcli::OptionSpec, 3> kExtensions{{
    krcm::vmcli::kKr232Extensions[0],
    krcm::vmcli::kKr232Extensions[1],
    krcm::vmcli::kKr232Extensions[2],
}};

// The kr232 row of the family table: same id, display name, image description,
// budget unit and legacy exit codes as `krcm::vmcli::kVms`.
inline constexpr krcm::vmcli::VmSpec kVm = krcm::vmcli::make_vm(
    "kr232", "KR232", "a flat binary or a .kr232 image", krcm::vmcli::VmId::Kr232,
    "instructions", kExtensions,
    krcm::vmcli::kFamilyExitCodes[krcm::vmcli::vm_index(krcm::vmcli::VmId::Kr232)]);

// A reason the machine stopped. `Clean` carries the guest's own exit status, which
// both policies pass through verbatim; the other kinds are host-caused stops that
// the selected policy maps to a process status.
enum class StopKind : std::uint8_t { Clean, Budget, Trap, HostError, Usage };

// Maps a stop to the process status under `policy` (docs/vm-cli.md, "Exit-code
// policy"). `legacy` is each VM's pre-surface-1 behaviour — kr232 answers 0 for a
// budget stop, 2 for a host or usage error and 1 for a trap. `family` answers 124
// for the budget, 125 for a host error (usage included) and 126 for a trap; a
// guest status passes through under both.
[[nodiscard]] constexpr int exit_status(
    const krcm::vmcli::ExitPolicy& policy, const krcm::vmcli::LegacyExitCodes& legacy,
    StopKind kind, int guest_status) noexcept {
    if (kind == StopKind::Clean) {
        return guest_status;
    }
    if (policy.kind == krcm::vmcli::ExitPolicyKind::Family) {
        switch (kind) {
            case StopKind::Budget: return policy.budget;
            case StopKind::Trap: return policy.trap;
            case StopKind::HostError:
            case StopKind::Usage: return policy.host_error;
            case StopKind::Clean: break;
        }
        return policy.host_error;
    }
    switch (kind) {
        case StopKind::Budget: return legacy.budget;
        case StopKind::Trap: return legacy.trap;
        case StopKind::HostError: return legacy.host_error;
        case StopKind::Usage: return legacy.usage;
        case StopKind::Clean: break;
    }
    return guest_status;
}

}  // namespace kr232::cli
