#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "krcm/vmcli/version.h"

// The `krvm surface 1` model and the family tables (ADR 0074). The library is
// header-only on purpose: a VM links `krcm::vmcli` and reads the same tables the
// schema and the help are generated from, so the three cannot drift from each
// other.
//
// The tables in this header are the reference contract: `kCoreOptions`,
// `kKr32Extensions`, `kKr16Extensions`, `kKr216Extensions`, `kKr232Extensions`,
// `kSpellings`, `kDevices`, `kFamilyExitCodes` and `kVms`. A VM adopts a table
// by consuming it (or by declaring its own `VmSpec` of the same types while it
// migrates); `docs/vm-cli.md` is the prose contract.
//
// The tables are built by the small `constexpr` factories below rather than by
// designated initializers with omitted fields: GCC's and Clang's `-Wextra`
// reject a partially initialized aggregate, and the repository builds with
// warnings as errors on both.
namespace krcm::vmcli {

// ---------------------------------------------------------------------------
// VMs
// ---------------------------------------------------------------------------

enum class VmId : std::uint8_t { Kr32 = 0, Kr16 = 1, Kr216 = 2, Kr232 = 3 };

inline constexpr std::size_t kVmCount = 4;

[[nodiscard]] constexpr std::size_t vm_index(VmId vm) noexcept {
    return static_cast<std::size_t>(vm);
}

// The mask bit for one VM. `vms` fields throughout this header are ORs of these.
[[nodiscard]] constexpr std::uint8_t vm_bit(VmId vm) noexcept {
    return static_cast<std::uint8_t>(1u << vm_index(vm));
}

inline constexpr std::uint8_t kVmKr32 = vm_bit(VmId::Kr32);
inline constexpr std::uint8_t kVmKr16 = vm_bit(VmId::Kr16);
inline constexpr std::uint8_t kVmKr216 = vm_bit(VmId::Kr216);
inline constexpr std::uint8_t kVmKr232 = vm_bit(VmId::Kr232);
inline constexpr std::uint8_t kAllVms =
    static_cast<std::uint8_t>(kVmKr32 | kVmKr16 | kVmKr216 | kVmKr232);

[[nodiscard]] constexpr std::string_view vm_name(VmId vm) noexcept {
    switch (vm) {
        case VmId::Kr32: return "kr32";
        case VmId::Kr16: return "kr16";
        case VmId::Kr216: return "kr216";
        case VmId::Kr232: return "kr232";
    }
    return "";
}

// ---------------------------------------------------------------------------
// Option model
// ---------------------------------------------------------------------------

// A core option is part of the common surface and names the same concept on every
// VM that supports it. An extension option is namespaced by its VM.
enum class OptionClass : std::uint8_t { Core = 0, Extension = 1 };

enum class ValueKind : std::uint8_t {
    Flag = 0,     // no value
    Address = 1,  // unsigned integer; the VM applies its own address width
    Count = 2,    // unsigned integer count
    Size = 3,     // unsigned integer byte count, optionally with a K/M/G suffix
    Path = 4,     // non-empty host path
    Text = 5,     // non-empty text
    Enum = 6,     // one of `enum_values`, separated by '|'
};

struct ValueSpec {
    ValueKind kind = ValueKind::Flag;
    std::uint64_t max = 0;
    std::string_view placeholder;
    std::string_view unit;
    std::string_view enum_values;
    // A Size value may carry one trailing K, M or G suffix (case-insensitive).
    bool suffix = false;

    [[nodiscard]] constexpr bool takes_value() const noexcept {
        return kind != ValueKind::Flag;
    }
};

[[nodiscard]] constexpr ValueSpec value_spec(ValueKind kind,
                                             std::uint64_t max = 0,
                                             std::string_view placeholder = {},
                                             std::string_view unit = {},
                                             std::string_view enum_values = {},
                                             bool suffix = false) noexcept {
    return ValueSpec{kind, max, placeholder, unit, enum_values, suffix};
}

inline constexpr ValueSpec kFlagValue = value_spec(ValueKind::Flag);
inline constexpr ValueSpec kAddressValue =
    value_spec(ValueKind::Address, 0xFFFF'FFFFull, "<addr>");
inline constexpr ValueSpec kCountValue =
    value_spec(ValueKind::Count, 0xFFFF'FFFF'FFFF'FFFFull, "<n>");
inline constexpr ValueSpec kBoundedCountValue =
    value_spec(ValueKind::Count, 0xFFFF'FFFFull, "<n>");
inline constexpr ValueSpec kSizeValue =
    value_spec(ValueKind::Size, 0xFFFF'FFFFull, "<bytes>");
inline constexpr ValueSpec kSuffixedSizeValue =
    value_spec(ValueKind::Size, 0xFFFF'FFFFull, "<bytes>", {}, {}, true);
inline constexpr ValueSpec kPathValue = value_spec(ValueKind::Path, 0, "<path>");
inline constexpr ValueSpec kTextValue = value_spec(ValueKind::Text, 0, "<text>");
inline constexpr ValueSpec kExitPolicyValue =
    value_spec(ValueKind::Enum, 0, "<legacy|family>", {}, "legacy|family");
// The display presentation options (ADR 0074). `--display` selects how the VM's
// display device is presented; `window` is the default, so an unchanged command
// line opens a platform window and an automated caller that must not open one
// passes `null` explicitly. `null` and `headless` select the same presenter
// backend by two names.
inline constexpr ValueSpec kDisplayValue = value_spec(
    ValueKind::Enum, 0, "<auto|window|headless|null>", {},
    "auto|window|headless|null");
// What a VM with more than one display device presents: kr232 owns a framebuffer
// and a terminal, so it chooses; kr216 owns the terminal only and does not carry
// this name.
inline constexpr ValueSpec kDisplaySourceValue = value_spec(
    ValueKind::Enum, 0, "<auto|framebuffer|text>", {},
    "auto|framebuffer|text");

// A per-VM default, printed by the help and the schema and interpreted by the
// VM's parser. An empty string means the option has no default or is unsupported.
struct Defaults {
    std::string_view kr32;
    std::string_view kr16;
    std::string_view kr216;
    std::string_view kr232;

    [[nodiscard]] constexpr std::string_view for_vm(VmId vm) const noexcept {
        switch (vm) {
            case VmId::Kr32: return kr32;
            case VmId::Kr16: return kr16;
            case VmId::Kr216: return kr216;
            case VmId::Kr232: return kr232;
        }
        return {};
    }
};

[[nodiscard]] constexpr Defaults defaults(std::string_view kr32 = {},
                                          std::string_view kr16 = {},
                                          std::string_view kr216 = {},
                                          std::string_view kr232 = {}) noexcept {
    return Defaults{kr32, kr16, kr216, kr232};
}

struct OptionSpec {
    // The canonical surface-1 spelling, for example "--max-steps".
    std::string_view name;
    OptionClass option_class = OptionClass::Core;
    ValueSpec value;
    // The VMs on which this option is valid.
    std::uint8_t vms = 0;
    Defaults defaults;
    // True when the option may appear more than once and every occurrence is
    // meaningful; every other option is last-wins.
    bool repeatable = false;
    std::string_view summary;

    [[nodiscard]] constexpr bool supports(VmId vm) const noexcept {
        return (vms & vm_bit(vm)) != 0;
    }
    [[nodiscard]] constexpr std::string_view default_for(VmId vm) const noexcept {
        return defaults.for_vm(vm);
    }
};

[[nodiscard]] constexpr OptionSpec option(
    std::string_view name, OptionClass option_class, ValueSpec value, std::uint8_t vms,
    std::string_view summary, Defaults explicit_defaults = {},
    bool repeatable = false) noexcept {
    return OptionSpec{name, option_class, value, vms, explicit_defaults, repeatable,
                      summary};
}

// ---------------------------------------------------------------------------
// Spelling map (the deprecated aliases and the canonical spellings)
// ---------------------------------------------------------------------------

// The deprecation state of one spelling. `removed_in` names the release boundary
// at which the spelling disappears; it is empty for a canonical spelling.
struct Deprecation {
    bool deprecated = false;
    std::string_view removed_in;
};

// One row of the 49-spelling map. `canonical` is the surface-1 name; `per_vm`
// carries a per-VM target for the spellings whose meaning differs by VM (the
// input options and the loader contract options). `target_for` therefore always
// answers exactly one name for a VM the spelling is valid on.
struct AliasSpec {
    std::string_view spelling;
    std::string_view canonical;
    std::uint8_t vms = 0;
    std::array<std::string_view, kVmCount> per_vm{};
    Deprecation deprecation;
    std::string_view note;

    [[nodiscard]] constexpr bool deprecated() const noexcept {
        return deprecation.deprecated;
    }
    [[nodiscard]] constexpr std::string_view target_for(VmId vm) const noexcept {
        if ((vms & vm_bit(vm)) == 0) {
            return {};
        }
        const std::string_view override_name = per_vm[vm_index(vm)];
        return override_name.empty() ? canonical : override_name;
    }
};

[[nodiscard]] constexpr AliasSpec alias(
    std::string_view spelling, std::string_view canonical, std::uint8_t vms,
    std::string_view note, bool deprecated = true,
    std::array<std::string_view, kVmCount> per_vm = {}) noexcept {
    const Deprecation deprecation{
        deprecated, deprecated ? kAliasRemoval : std::string_view{}};
    return AliasSpec{spelling, canonical, vms, per_vm, deprecation, note};
}

// ---------------------------------------------------------------------------
// Input devices
// ---------------------------------------------------------------------------

enum class DeviceId : std::uint8_t { Console = 0, Display = 1, Keyboard = 2 };

struct DeviceSpec {
    DeviceId id = DeviceId::Console;
    std::string_view name;
    std::string_view text_option;
    std::string_view file_option;
    std::uint8_t vms = 0;
    std::string_view summary;

    [[nodiscard]] constexpr bool supports(VmId vm) const noexcept {
        return (vms & vm_bit(vm)) != 0;
    }
};

[[nodiscard]] constexpr DeviceSpec device(DeviceId id, std::string_view name,
                                          std::string_view text_option,
                                          std::string_view file_option,
                                          std::uint8_t vms,
                                          std::string_view summary) noexcept {
    return DeviceSpec{id, name, text_option, file_option, vms, summary};
}

// ---------------------------------------------------------------------------
// Exit policy
// ---------------------------------------------------------------------------

enum class ExitPolicyKind : std::uint8_t { Legacy = 0, Family = 1 };

// The exit statuses a VM uses before it opts into the family policy. Every VM
// currently passes the guest's own status through; the host statuses differ.
struct LegacyExitCodes {
    int budget = 1;
    int host_error = 1;
    int usage = 2;
    int trap = 1;
    std::string_view note;
};

[[nodiscard]] constexpr LegacyExitCodes legacy_exit_codes(
    int budget, int host_error, int usage, int trap,
    std::string_view note) noexcept {
    return LegacyExitCodes{budget, host_error, usage, trap, note};
}

struct ExitPolicy {
    ExitPolicyKind kind = ExitPolicyKind::Legacy;
    std::string_view name;
    // The guest's own exit status is reported unchanged.
    bool guest_verbatim = true;
    // -1 means "use the VM's legacy status".
    int budget = -1;
    int host_error = -1;
    int trap = -1;
};

[[nodiscard]] constexpr ExitPolicy exit_policy(ExitPolicyKind kind,
                                               std::string_view name, int budget,
                                               int host_error, int trap,
                                               bool guest_verbatim = true) noexcept {
    return ExitPolicy{kind, name, guest_verbatim, budget, host_error, trap};
}

// The default policy: each VM keeps the statuses it has today.
inline constexpr ExitPolicy kLegacyExitPolicy =
    exit_policy(ExitPolicyKind::Legacy, "legacy", -1, -1, -1);
// The opt-in family policy: only host-caused stops are remapped, guest statuses
// are not. 124 is the budget, 125 a host error, 126 a trap.
inline constexpr ExitPolicy kFamilyExitPolicy =
    exit_policy(ExitPolicyKind::Family, "family", 124, 125, 126);

// ---------------------------------------------------------------------------
// VM specification
// ---------------------------------------------------------------------------

struct VmSpec {
    std::string_view id;
    std::string_view display_name;
    std::string_view image_description;
    VmId id_value = VmId::Kr32;
    // The unit `--max-steps` counts on this VM.
    std::string_view budget_unit;
    std::span<const OptionSpec> extensions;
    LegacyExitCodes legacy_exit;
};

[[nodiscard]] constexpr VmSpec make_vm(std::string_view id,
                                       std::string_view display_name,
                                       std::string_view image_description,
                                       VmId id_value, std::string_view budget_unit,
                                       std::span<const OptionSpec> extensions,
                                       LegacyExitCodes exit_codes) noexcept {
    return VmSpec{id, display_name, image_description, id_value, budget_unit,
                  extensions, exit_codes};
}

// ---------------------------------------------------------------------------
// The common core
// ---------------------------------------------------------------------------
//
// The core table names one concept per row. A row's `vms` mask is the per-VM
// support the schema and the help publish; its defaults are where the values
// that cannot be unified (address, budget, path) stay per-VM.

inline constexpr std::array<OptionSpec, 25> kCoreOptions{{
    option("--help", OptionClass::Core, kFlagValue, kAllVms,
           "print the generated help and exit"),
    option("--version", OptionClass::Core, kFlagValue, kAllVms,
           "print the version tuple and exit"),
    option("--dump-schema", OptionClass::Core, kFlagValue, kAllVms,
           "print the surface-1 schema document and exit"),
    option("--base", OptionClass::Core, kAddressValue,
           kVmKr32 | kVmKr16 | kVmKr232, "load a flat image at this address",
           defaults("0x10000", "0x0100", {}, "0")),
    option("--max-steps", OptionClass::Core, kCountValue, kAllVms,
           "stop after this many units; 0 means no limit",
           defaults("0", "0", "0", "0")),
    option("--console", OptionClass::Core, kFlagValue, kAllVms,
           "use stdin and stdout as the guest console and stop at end of input"),
    option("--symbols", OptionClass::Core, kPathValue, kAllVms,
           "label a trap report from a `krc --dump-symbols` listing"),
    option("--trace", OptionClass::Core, kFlagValue, kVmKr32 | kVmKr16 | kVmKr232,
           "print an instruction trace"),
    option("--stats", OptionClass::Core, kFlagValue, kVmKr32 | kVmKr16 | kVmKr232,
           "print the execution totals when the run stops"),
    option("--watch", OptionClass::Core, kAddressValue, kAllVms,
           "report every write to a word at this address"),
    option("--break", OptionClass::Core, kAddressValue, kAllVms,
           "dump state when the PC reaches this address"),
    option("--break-max", OptionClass::Core, kBoundedCountValue, kAllVms,
           "stop after this many --break hits", defaults("1", "1", "1", "1")),
    option("--watch-page", OptionClass::Core, kAddressValue, kAllVms,
           "report every write inside the page containing this address"),
    option("--watch-fp", OptionClass::Core, kFlagValue, kAllVms,
           "report every frame-pointer change"),
    option("--console-input", OptionClass::Core, kTextValue, kVmKr32 | kVmKr216,
           "queue text on the console input device"),
    option("--console-inputfile", OptionClass::Core, kPathValue,
           kVmKr32 | kVmKr216, "queue a file's bytes on the console input device"),
    option("--display-input", OptionClass::Core, kTextValue, kVmKr216 | kVmKr232,
           "queue text on the display line-editor input device"),
    option("--display-inputfile", OptionClass::Core, kPathValue,
           kVmKr216 | kVmKr232, "queue a file's bytes on the display input device"),
    option("--keyboard-input", OptionClass::Core, kTextValue, kVmKr16,
           "queue text on the keyboard input device"),
    option("--keyboard-inputfile", OptionClass::Core, kPathValue, kVmKr16,
           "queue a file's bytes on the keyboard input device"),
    // The display presentation group (ADR 0074). These are canonical surface-1
    // names with no legacy spelling, so they have no row in the 49-spelling map:
    // a VM presents its own display device, and the frozen input options above
    // only queue bytes for the guest to read. `--display` defaults to `window`
    // on the VMs that declare it; headless callers pass `null` explicitly.
    option("--display", OptionClass::Core, kDisplayValue, kVmKr216 | kVmKr232,
           "present the guest display; auto is the compiled backend; "
           "headless/null is the null backend",
           defaults({}, {}, "window", "window")),
    option("--display-source", OptionClass::Core, kDisplaySourceValue, kVmKr232,
           "what the display presents: the committed frame or the terminal grid",
           defaults({}, {}, {}, "auto")),
    option("--screenshot", OptionClass::Core, kPathValue, kVmKr216 | kVmKr232,
           "write the presented image as a binary PPM when the run stops"),
    option("--quiet", OptionClass::Core, kFlagValue, kAllVms,
           "suppress deprecation warnings on stderr"),
    option("--exit-policy", OptionClass::Core, kExitPolicyValue, kAllVms,
           "choose the exit-status policy; legacy is the default",
           defaults("legacy", "legacy", "legacy", "legacy")),
}};

// ---------------------------------------------------------------------------
// The per-VM extensions
// ---------------------------------------------------------------------------

inline constexpr std::array<OptionSpec, 13> kKr32Extensions{{
    option("--kr32.os", OptionClass::Extension, kFlagValue, kVmKr32,
           "boot KR32OS instead of a single image"),
    option("--kr32.embedded", OptionClass::Extension, kFlagValue, kVmKr32,
           "use the embedded kernel and BIOS (requires --kr32.os)"),
    option("--kr32.bios", OptionClass::Extension, kPathValue, kVmKr32,
           "load a BIOS ROM"),
    option("--kr32.ram-size", OptionClass::Extension, kSizeValue, kVmKr32,
           "machine RAM in bytes", defaults("134217728")),
    option("--kr32.fs-root", OptionClass::Extension, kPathValue, kVmKr32,
           "host filesystem sandbox root", defaults(".")),
    option("--kr32.read-only", OptionClass::Extension, kFlagValue, kVmKr32,
           "deny host filesystem writes"),
    option("--kr32.quota", OptionClass::Extension, kSizeValue, kVmKr32,
           "filesystem quota in bytes", defaults("1048576")),
    option("--kr32.arg", OptionClass::Extension, kTextValue, kVmKr32,
           "append one guest argument (repeatable)", {}, true),
    option("--kr32.serial-input", OptionClass::Extension, kTextValue, kVmKr32,
           "queue text on the serial tty device"),
    option("--kr32.trace-tail", OptionClass::Extension, kFlagValue, kVmKr32,
           "keep the most recent program counters for the stop report"),
    option("--kr32.trace-leave", OptionClass::Extension, kFlagValue, kVmKr32,
           "report a return that leaves the loaded image"),
    option("--kr32.trace-sp", OptionClass::Extension, kFlagValue, kVmKr32,
           "report a stack pointer that leaves RAM"),
    option("--kr32.trace-fault", OptionClass::Extension, kFlagValue, kVmKr32,
           "report every delivered fault"),
}};

inline constexpr std::array<OptionSpec, 12> kKr16Extensions{{
    option("--kr16.raw", OptionClass::Extension, kFlagValue, kVmKr16,
           "treat the image as a flat binary"),
    option("--kr16.bios", OptionClass::Extension, kPathValue, kVmKr16,
           "load a 3.75 KiB BIOS ROM"),
    option("--kr16.no-bios", OptionClass::Extension, kFlagValue, kVmKr16,
           "start at the image entry point without the BIOS"),
    option("--kr16.realtime", OptionClass::Extension, kFlagValue, kVmKr16,
           "pace execution to the requested clock rate"),
    option("--kr16.mhz", OptionClass::Extension, kBoundedCountValue, kVmKr16,
           "real-time clock rate in MHz", defaults({}, "1")),
    option("--kr16.fs-root", OptionClass::Extension, kPathValue, kVmKr16,
           "host filesystem sandbox root", defaults({}, "sandbox")),
    option("--kr16.fs-quota", OptionClass::Extension, kSuffixedSizeValue, kVmKr16,
           "recursive quota over the sandbox root", defaults({}, "5M")),
    option("--kr16.fs-readonly", OptionClass::Extension, kFlagValue, kVmKr16,
           "deny host filesystem writes"),
    option("--kr16.no-host-fs", OptionClass::Extension, kFlagValue, kVmKr16,
           "disable host filesystem services"),
    option("--kr16.headless", OptionClass::Extension, kFlagValue, kVmKr16,
           "run without a display"),
    option("--kr16.trace-syscalls", OptionClass::Extension, kFlagValue, kVmKr16,
           "print host syscall calls"),
    option("--kr16.interactive", OptionClass::Extension, kFlagValue, kVmKr16,
           "interactive monitor (unavailable until kr16 implements it)"),
}};

inline constexpr std::array<OptionSpec, 2> kKr216Extensions{{
    option("--kr216.display-dump", OptionClass::Extension, kFlagValue, kVmKr216,
           "print the console bytes and the display grid after the run"),
    option("--kr216.dump-disassembly", OptionClass::Extension, kFlagValue, kVmKr216,
           "print the executable section's instructions before the run"),
}};

inline constexpr std::array<OptionSpec, 3> kKr232Extensions{{
    option("--kr232.frame-hash", OptionClass::Extension, kFlagValue, kVmKr232,
           "print the committed frame's hash"),
    option("--kr232.transcript", OptionClass::Extension, kFlagValue, kVmKr232,
           "print the console bytes and the display grid after the run"),
    option("--kr232.user", OptionClass::Extension, kPathValue, kVmKr232,
           "preload a user image for the kernel to enter"),
}};

// ---------------------------------------------------------------------------
// The 49-spelling map
// ---------------------------------------------------------------------------
//
// Every option spelling the four current `vm` commands accept, plus the short
// help form `-h` and the executable-level `--version`, is one row. Fifteen rows
// are canonical long spellings, one is the `-h` short form, and thirty-three are
// deprecated aliases removed at the next major release. `docs/vm-cli.md` records
// the derivation.

inline constexpr std::array<AliasSpec, 49> kSpellings{{
    // Canonical core spellings.
    alias("--trace", "--trace", kVmKr32 | kVmKr16 | kVmKr232,
          "instruction trace; kr216 has none", false),
    alias("--break", "--break", kAllVms, "debug instrument", false),
    alias("--watch", "--watch", kAllVms, "debug instrument", false),
    alias("--watch-fp", "--watch-fp", kAllVms, "debug instrument", false),
    alias("--watch-page", "--watch-page", kAllVms, "debug instrument", false),
    alias("--break-max", "--break-max", kAllVms, "debug instrument", false),
    alias("--base", "--base", kVmKr32 | kVmKr16 | kVmKr232,
          "loader contract; the meaning stays per-VM", false),
    alias("--console", "--console", kAllVms, "console device", false),
    alias("--symbols", "--symbols", kAllVms, "symbol listing", false),
    alias("--max-steps", "--max-steps", kAllVms, "budget; the unit is per-VM", false),
    alias("--display-input", "--display-input", kVmKr216 | kVmKr232,
          "display input device", false),
    alias("--display-inputfile", "--display-inputfile", kVmKr216 | kVmKr232,
          "display input device", false),
    alias("--help", "--help", kAllVms, "generated help", false),
    alias("--stats", "--stats", kVmKr32 | kVmKr16, "execution totals", false),
    alias("--version", "--version", kVmKr32 | kVmKr16 | kVmKr232, "version tuple",
          false),
    alias("-h", "--help", kVmKr16 | kVmKr32, "short form of --help", false),

    // kr232 aliases.
    alias("--frame-hash", "--kr232.frame-hash", kVmKr232,
          "renamed into the kr232 namespace"),
    alias("--transcript", "--kr232.transcript", kVmKr232,
          "renamed into the kr232 namespace"),
    alias("--user", "--kr232.user", kVmKr232, "renamed into the kr232 namespace"),

    // kr216 aliases.
    alias("--max-instructions", "--max-steps", kVmKr216,
          "kr216 counts instructions, so the alias is exact"),
    alias("--display-dump", "--kr216.display-dump", kVmKr216,
          "renamed into the kr216 namespace"),
    alias("--dump-disassembly", "--kr216.dump-disassembly", kVmKr216,
          "renamed into the kr216 namespace"),

    // kr16 aliases.
    alias("--raw", "--kr16.raw", kVmKr16, "loader contract, kr16 namespace"),
    alias("--no-bios", "--kr16.no-bios", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--max-cycles", "--max-steps", kVmKr16,
          "kr16 counts cycles; --max-steps keeps that unit"),
    alias("--trace-syscalls", "--kr16.trace-syscalls", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--realtime", "--kr16.realtime", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--mhz", "--kr16.mhz", kVmKr16, "renamed into the kr16 namespace"),
    alias("--fs-quota", "--kr16.fs-quota", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--fs-readonly", "--kr16.fs-readonly", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--no-host-fs", "--kr16.no-host-fs", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--headless", "--kr16.headless", kVmKr16,
          "renamed into the kr16 namespace"),
    alias("--line-input", "--kr16.headless", kVmKr16,
          "the current parser treats --line-input as --headless"),
    alias("-i", "--kr16.interactive", kVmKr16,
          "renamed; the interactive monitor is still unavailable"),

    // kr32 aliases.
    alias("--os", "--kr32.os", kVmKr32, "renamed into the kr32 namespace"),
    alias("--embedded", "--kr32.embedded", kVmKr32,
          "renamed into the kr32 namespace"),
    alias("--ram-size", "--kr32.ram-size", kVmKr32,
          "renamed into the kr32 namespace"),
    alias("--read-only", "--kr32.read-only", kVmKr32,
          "renamed into the kr32 namespace"),
    alias("--quota", "--kr32.quota", kVmKr32, "renamed into the kr32 namespace"),
    alias("--arg", "--kr32.arg", kVmKr32, "renamed into the kr32 namespace"),
    alias("--serial-input", "--kr32.serial-input", kVmKr32,
          "renamed; the serial tty is a kr32 device"),
    alias("--trace-tail", "--kr32.trace-tail", kVmKr32,
          "renamed into the kr32 namespace"),
    alias("--trace-leave", "--kr32.trace-leave", kVmKr32,
          "renamed into the kr32 namespace"),
    alias("--trace-sp", "--kr32.trace-sp", kVmKr32,
          "renamed into the kr32 namespace"),
    alias("--trace-fault", "--kr32.trace-fault", kVmKr32,
          "renamed into the kr32 namespace"),

    // Ambiguous spellings: the target is per-VM.
    alias("--input", "--console-input", kAllVms,
          "kr32 console text; kr16 keyboard file; kr216 console text; kr232 display text",
          true, {"", "--keyboard-inputfile", "", "--display-input"}),
    alias("--inputfile", "--console-inputfile", kAllVms,
          "the file form follows the per-VM --input device", true,
          {"", "--keyboard-inputfile", "", "--display-inputfile"}),
    alias("--bios", "--kr32.bios", kVmKr32 | kVmKr16,
          "loader contract, per-VM namespace", true,
          {"--kr32.bios", "--kr16.bios", "", ""}),
    alias("--fs-root", "--kr32.fs-root", kVmKr32 | kVmKr16,
          "the sandbox root, per-VM namespace", true,
          {"--kr32.fs-root", "--kr16.fs-root", "", ""}),
}};

// ---------------------------------------------------------------------------
// The input devices
// ---------------------------------------------------------------------------

inline constexpr std::array<DeviceSpec, 3> kDevices{{
    device(DeviceId::Console, "console", "--console-input", "--console-inputfile",
           kVmKr32 | kVmKr216, "the console and debug-serial input device"),
    device(DeviceId::Display, "display", "--display-input", "--display-inputfile",
           kVmKr216 | kVmKr232, "the display line-editor input device"),
    device(DeviceId::Keyboard, "keyboard", "--keyboard-input",
           "--keyboard-inputfile", kVmKr16, "the keyboard event device"),
}};

// ---------------------------------------------------------------------------
// The family
// ---------------------------------------------------------------------------

inline constexpr std::array<LegacyExitCodes, kVmCount> kFamilyExitCodes{{
    legacy_exit_codes(1, 1, 2, 1,
                      "budget 1; load and host errors 1; usage 2; faults 1"),
    legacy_exit_codes(124, 1, 2, 1,
                      "budget 124; load and host errors 1; usage 2; faults 1"),
    legacy_exit_codes(3, 2, 2, 4,
                      "budget 3; load and host errors 2; usage 2; faults 4"),
    legacy_exit_codes(0, 2, 2, 1,
                      "budget 0; load and host errors 2; usage 2; traps 1"),
}};

inline constexpr std::array<VmSpec, kVmCount> kVms{{
    make_vm("kr32", "KR32", "a flat binary or a .kr32 container", VmId::Kr32,
            "instructions", kKr32Extensions,
            kFamilyExitCodes[vm_index(VmId::Kr32)]),
    make_vm("kr16", "KR16", "a .kr16 container or a flat binary", VmId::Kr16,
            "cycles", kKr16Extensions,
            kFamilyExitCodes[vm_index(VmId::Kr16)]),
    make_vm("kr216", "KR216", "a .kr216 container", VmId::Kr216,
            "instructions", kKr216Extensions,
            kFamilyExitCodes[vm_index(VmId::Kr216)]),
    make_vm("kr232", "KR232", "a flat binary or a .kr232 image", VmId::Kr232,
            "instructions", kKr232Extensions,
            kFamilyExitCodes[vm_index(VmId::Kr232)]),
}};

// ---------------------------------------------------------------------------
// Lookups
// ---------------------------------------------------------------------------

// A canonical spelling declared for this VM, or nullptr.
[[nodiscard]] constexpr const OptionSpec* find_option(const VmSpec& vm,
                                                      std::string_view spelling) noexcept {
    for (const OptionSpec& candidate : kCoreOptions) {
        if (candidate.name == spelling && candidate.supports(vm.id_value)) {
            return &candidate;
        }
    }
    for (const OptionSpec& candidate : vm.extensions) {
        if (candidate.name == spelling) {
            return &candidate;
        }
    }
    return nullptr;
}

// A resolution attempt for one spelling on one VM.
struct ResolvedOption {
    // The declared option when the spelling is canonical (or a spelling-map row
    // that resolves to a declared name); nullptr when unresolved.
    const OptionSpec* option = nullptr;
    // The spelling-map row when the typed spelling is a row, nullptr otherwise.
    const AliasSpec* alias = nullptr;
    // The surface-1 name. Empty when the spelling does not resolve.
    std::string_view canonical;
    // True when the typed spelling is a deprecated alias.
    bool deprecated = false;

    [[nodiscard]] constexpr bool found() const noexcept {
        return option != nullptr;
    }
};

// Resolves a spelling for a VM against an explicit spelling map: a declared
// option first, then the map. The result's `canonical` is always a declared name
// of this VM when found.
[[nodiscard]] constexpr ResolvedOption resolve_with(
    const VmSpec& vm, std::string_view spelling,
    std::span<const AliasSpec> spellings) noexcept {
    ResolvedOption resolved;
    if (const OptionSpec* declared = find_option(vm, spelling)) {
        resolved.option = declared;
        resolved.canonical = declared->name;
        for (const AliasSpec& row : spellings) {
            if (row.spelling == spelling) {
                resolved.alias = &row;
                resolved.deprecated = row.deprecated();
                break;
            }
        }
        return resolved;
    }
    for (const AliasSpec& row : spellings) {
        if (row.spelling != spelling) {
            continue;
        }
        const std::string_view target = row.target_for(vm.id_value);
        if (!target.empty()) {
            resolved.option = find_option(vm, target);
            resolved.alias = &row;
            resolved.canonical = target;
            resolved.deprecated = row.deprecated();
        }
        break;
    }
    return resolved;
}

// Resolves a spelling against the family spelling map.
[[nodiscard]] constexpr ResolvedOption resolve(const VmSpec& vm,
                                               std::string_view spelling) noexcept {
    return resolve_with(vm, spelling, kSpellings);
}

// Names of the other VM namespaces a spelling claims to belong to, or empty.
// `--kr16.raw` typed on kr32 is a foreign-namespace error, whether or not kr16
// declares that spelling.
[[nodiscard]] constexpr std::string_view foreign_namespace(VmId vm,
                                                           std::string_view spelling) noexcept {
    constexpr std::array<std::string_view, kVmCount> prefixes{
        "--kr32.", "--kr16.", "--kr216.", "--kr232."};
    for (std::size_t index = 0; index < kVmCount; ++index) {
        if (spelling.rfind(prefixes[index], 0) == 0 && index != vm_index(vm)) {
            return vm_name(static_cast<VmId>(index));
        }
    }
    return {};
}

}  // namespace krcm::vmcli
