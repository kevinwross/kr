#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "krcm/vmcli/parse.h"
#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

// kr216's adoption of the `krvm surface 1` CLI (ADR 0074, `docs/vm-cli.md` in
// the compiler checkout). The family tables live in `krcm::vmcli`; this header
// declares the row the executable parses against and the exit-status mapping, so
// the emulator and its unit tests read one copy.
//
// The family table is consumed unchanged: kr216 declares only its two extension
// rows here, and the promoted display names (`--display`, `--screenshot`,
// `--quiet`) arrive through the shared core table. `--dump-schema` therefore
// keeps printing the family document, and every addition stays local to this
// repository and out of the schema golden.
namespace kr216::cli {

// The kr216 row of the family table: same id, display name, image description,
// budget unit and legacy exit codes as `krcm::vmcli::kVms`.
inline constexpr krcm::vmcli::VmSpec kVm = krcm::vmcli::make_vm(
    "kr216", "KR216", "a .kr216 container", krcm::vmcli::VmId::Kr216,
    "instructions", krcm::vmcli::kKr216Extensions,
    krcm::vmcli::kFamilyExitCodes[krcm::vmcli::vm_index(krcm::vmcli::VmId::Kr216)]);

// kr216 addresses are 16 bits. The family parser validates the unsigned syntax
// and the family 32-bit maximum; the VM applies its own width afterwards, as
// docs/vm-cli.md's "Strict numeric validation" requires.
inline constexpr std::uint64_t kAddressMax = 0xFFFFu;

// The family parser has already validated the value, so re-reading it cannot
// fail; an address's width is the only check left to the VM.
[[nodiscard]] inline std::uint64_t option_number(
    const krcm::vmcli::ParsedOption& option) noexcept {
    return krcm::vmcli::parse_unsigned(option.value, 0xFFFF'FFFF'FFFF'FFFFull).value;
}

[[nodiscard]] inline bool address_fits(std::uint64_t value) noexcept {
    return value <= kAddressMax;
}

// The diagnostic for an address wider than kr216's space, in the family parser's
// out-of-range form so the two validators read as one contract.
[[nodiscard]] inline std::string address_out_of_range(
    const krcm::vmcli::VmSpec& vm, const krcm::vmcli::ParsedOption& option) {
    std::string message(vm.id);
    message += ": invalid value for '";
    message += option.spelling;
    message += "': '";
    message += option.value;
    message += "' (out of range: at most ";
    message += std::to_string(kAddressMax);
    message += ")";
    return message;
}

// The compatibility expansion for `--display`: this VM's documented spelling of
// the off/auto choice is the bare flag, while the promoted surface option takes
// a value. Rewrite the one bare token to the attached form the family parser
// accepts; every other argument, and every word after `--`, is left untouched.
// This is a spelling expansion, not a second parser.
inline constexpr std::string_view kBareDisplay = "--display=auto";

[[nodiscard]] inline std::vector<std::string_view> expand_bare_display(
    std::span<const std::string_view> args) {
    std::vector<std::string_view> expanded(args.begin(), args.end());
    bool guest_only = false;
    for (std::string_view& argument : expanded) {
        if (guest_only) {
            continue;
        }
        if (argument == "--") {
            guest_only = true;
        } else if (argument == "--display") {
            argument = kBareDisplay;
        }
    }
    return expanded;
}

// `--exit-policy` is last-wins like every non-repeatable option. The policy also
// decides the status of a usage error, so it is read from the options the parser
// had accepted before the fault.
[[nodiscard]] inline const krcm::vmcli::ExitPolicy& requested_policy(
    const krcm::vmcli::ParseResult& parsed) noexcept {
    const krcm::vmcli::ExitPolicy* policy = &krcm::vmcli::kLegacyExitPolicy;
    for (const krcm::vmcli::ParsedOption& option : parsed.options) {
        if (option.name == "--exit-policy") {
            policy = option.value == "family" ? &krcm::vmcli::kFamilyExitPolicy
                                              : &krcm::vmcli::kLegacyExitPolicy;
        }
    }
    return *policy;
}

// `--quiet` suppresses the deprecation warnings and nothing else; it may appear
// before or after a deprecated spelling.
[[nodiscard]] inline bool requested_quiet(const krcm::vmcli::ParseResult& parsed) noexcept {
    for (const krcm::vmcli::ParsedOption& option : parsed.options) {
        if (option.name == "--quiet") {
            return true;
        }
    }
    return false;
}

// A reason the machine stopped. `Clean` carries the guest's own exit status, which
// both policies pass through verbatim; the other kinds are host-caused stops that
// the selected policy maps to a process status.
enum class StopKind : std::uint8_t { Clean, Budget, Trap, HostError, Usage };

// Maps a stop to the process status under `policy` (docs/vm-cli.md, "Exit-code
// policy"). `legacy` is each VM's pre-surface-1 behaviour — kr216 answers 3 for a
// budget stop, 2 for a host or usage error and 4 for a trap. `family` answers 124
// for the budget, 125 for a host error (usage included) and 126 for a trap; a
// guest status passes through under both.
[[nodiscard]] constexpr int exit_status(const krcm::vmcli::ExitPolicy& policy,
                                        const krcm::vmcli::LegacyExitCodes& legacy,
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

}  // namespace kr216::cli
