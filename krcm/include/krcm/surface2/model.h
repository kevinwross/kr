#pragma once

// Surface 2 (`cli-contract.md`): one command table and one option table for the
// whole family, with each option × VM cell recorded as implemented, a numbered
// gap, or structurally not applicable. This header is data: no I/O, no policy.
//
// The executable names the machine (P2), there are no aliases (P3), every value
// is typed (P4), and unknown names are typos rather than unsupported options (P9).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace krcm::surface2 {

inline constexpr std::string_view kSurface = "krvm surface 2";
inline constexpr std::uint32_t kSchemaVersion = 2;

enum class VmId : std::uint8_t { Kr32 = 0, Kr216 = 1, Kr232 = 2 };
inline constexpr std::size_t kVmCount = 3;

[[nodiscard]] constexpr std::size_t vm_index(VmId vm) noexcept {
    return static_cast<std::size_t>(vm);
}

[[nodiscard]] std::string_view vm_name(VmId vm) noexcept;

struct VmSpec {
    VmId id;
    std::string_view name;
    std::string_view version;  // "0.1.0"
    std::string_view traits;   // "(ISA 1, container 1, host ABI 1, debug 1)"
};

// One option × VM cell.
struct Support {
    enum class Kind : std::uint8_t { Implemented, Gap, NotApplicable };
    Kind kind = Kind::Implemented;
    std::string_view note;  // the gap number ("G-008") or the n/a sentence
};

[[nodiscard]] constexpr Support implemented() noexcept { return Support{}; }
[[nodiscard]] constexpr Support gap(std::string_view id) noexcept {
    return Support{Support::Kind::Gap, id};
}
[[nodiscard]] constexpr Support not_applicable(std::string_view reason) noexcept {
    return Support{Support::Kind::NotApplicable, reason};
}

enum class OptionKind : std::uint8_t { Flag, Value };

// A value's type is declared once and strictly converted once (P4).
enum class ValueType : std::uint8_t { None, Text, Path, Enum, Address, Count, Size };

struct CommandSpec {
    std::string_view name;
    std::uint8_t vm_mask = 0;  // bit vm_index(VmId)
    std::string_view arguments;
    std::string_view purpose;
};

struct OptionSpec {
    std::string_view name;
    OptionKind kind = OptionKind::Flag;
    ValueType type = ValueType::None;
    std::string_view default_text;  // "off" for a flag, else the declared default
    bool repeatable = false;
    // The union of the enum's declared values; empty for non-enum types.
    std::span<const std::string_view> values;
    // Per-VM value restriction: an empty span means "the union applies". `--dump`
    // is the only option that needs it today (each VM implements a different set).
    std::array<std::span<const std::string_view>, kVmCount> vm_values{};
    std::array<Support, kVmCount> vms{};
};

struct Spec {
    std::string_view surface = kSurface;
    std::uint32_t schema_version = kSchemaVersion;
    std::string_view grammar = "<vm> <command> [<image>] [options] [-- guest args]";
    std::span<const CommandSpec> commands;
    std::span<const OptionSpec> options;
    std::span<const VmSpec> vms;
};

[[nodiscard]] const Spec& spec() noexcept;

[[nodiscard]] const CommandSpec* find_command(std::string_view name) noexcept;
[[nodiscard]] const OptionSpec* find_option(std::string_view name) noexcept;

// True when the option declares `value` for the union or for `vm` specifically.
[[nodiscard]] bool declares_value(const OptionSpec& option, VmId vm,
                                  std::string_view value) noexcept;

// The values an option declares for one VM (per-VM restriction, else the union).
[[nodiscard]] std::span<const std::string_view> values_for(const OptionSpec& option,
                                                           VmId vm) noexcept;

// Closest declared option at most two edits away, for the did-you-mean line.
[[nodiscard]] std::string_view suggest_option(std::string_view name) noexcept;

}  // namespace krcm::surface2
