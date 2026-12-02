#include "krcm/surface2/model.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace krcm::surface2 {

std::string_view vm_name(VmId vm) noexcept {
    switch (vm) {
    case VmId::Kr32:
        return "kr32";
    case VmId::Kr216:
        return "kr216";
    case VmId::Kr232:
        return "kr232";
    }
    return "unknown";
}

namespace {

constexpr std::uint8_t bit(VmId vm) noexcept {
    return static_cast<std::uint8_t>(1u << vm_index(vm));
}
constexpr std::uint8_t kAll = bit(VmId::Kr32) | bit(VmId::Kr216) | bit(VmId::Kr232);

constexpr std::array<std::string_view, 3> kDisplayValues{"auto", "window", "null"};
constexpr std::array<std::string_view, 3> kDisplaySourceValues{"auto", "framebuffer",
                                                              "text"};
constexpr std::array<std::string_view, 3> kDumpValues{"display", "disassembly",
                                                      "frame-hash"};
constexpr std::array<std::string_view, 2> kDisplaySourceKr32{"auto", "framebuffer"};
constexpr std::array<std::string_view, 3> kDumpKr32{"display", "disassembly", "frame-hash"};
constexpr std::array<std::string_view, 2> kDumpKr216{"display", "disassembly"};
constexpr std::array<std::string_view, 3> kDumpKr232{"display", "frame-hash", "disassembly"};

constexpr std::string_view kGapTraceNote = "G-003";
constexpr std::string_view kGapStatsNote = "G-004";
constexpr std::string_view kGapDisplayNote = "G-002";
constexpr std::string_view kGapKeyboardNote = "G-020";
constexpr std::string_view kGapFsKr216Note = "G-021";
constexpr std::string_view kGapFsKr232Note = "G-022";

constexpr std::array<Support, kVmCount> all_implemented() noexcept {
    return {implemented(), implemented(), implemented()};
}

constexpr std::array<Support, kVmCount> vms(Support kr32, Support kr216,
                                           Support kr232) noexcept {
    return {kr32, kr216, kr232};
}

constexpr OptionSpec flag(std::string_view name, std::string_view default_text,
                          std::array<Support, kVmCount> supports) noexcept {
    return OptionSpec{name, OptionKind::Flag, ValueType::None, default_text, false,
                      {}, {}, supports};
}

constexpr OptionSpec value(std::string_view name, ValueType type,
                           std::string_view default_text,
                           std::array<Support, kVmCount> supports,
                           bool repeatable = false) noexcept {
    return OptionSpec{name, OptionKind::Value, type, default_text, repeatable, {}, {},
                      supports};
}

constexpr OptionSpec value_enum(std::string_view name,
                                std::span<const std::string_view> values,
                                std::string_view default_text,
                                std::array<Support, kVmCount> supports,
                                bool repeatable = false) noexcept {
    return OptionSpec{name, OptionKind::Value, ValueType::Enum, default_text,
                      repeatable, values, {}, supports};
}

constexpr std::array<CommandSpec, 5> kCommands{{
    {"vm", kAll, "<image>", "run an image"},
    {"dis", kAll, "<image>", "disassemble an image, no execution"},
    {"size", kAll, "<image>", "section table: name, address, size, alignment, entry, base"},
    {"os", bit(VmId::Kr32), "[<kernel>]", "boot KR32OS (embedded or BIOS+kernel)"},
    {"dbg", kAll, "[<image>|os]",
     "debug an image (or, on kr32, the embedded OS) in the krdbg window"},
}};

constexpr std::array<OptionSpec, 47> kOptions{{
    // 4.1 Load.
    value("--base", ValueType::Address, "per-VM",
          vms(implemented(), not_applicable("kr216 images are self-addressed"),
              implemented())),
    flag("--flat", "off",
         vms(implemented(), not_applicable("kr216 images carry their own addresses"),
             implemented())),
    value("--bios", ValueType::Path, "embedded",
          vms(implemented(), not_applicable("kr216 boots a self-contained image"),
              not_applicable("kr232 has no BIOS"))),
    value("--user", ValueType::Path, "none",
          vms(not_applicable("kr32 has no user image"),
              not_applicable("kr216 has no user image"), implemented())),
    value("--ram", ValueType::Size, "128M",
          vms(implemented(), not_applicable("kr216 memory is fixed by its image"),
              not_applicable("kr232 memory is fixed by its image"))),
    // 4.2 Execution.
    value("--max-steps", ValueType::Count, "0", all_implemented()),
    flag("--trace", "off",
         vms(implemented(), gap(kGapTraceNote), implemented())),
    flag("--trace-tail", "off",
         vms(implemented(), gap(kGapTraceNote),
             not_applicable("kr232's trace has no tail form"))),
    flag("--trace-leave", "off",
         vms(implemented(), gap(kGapTraceNote),
             not_applicable("kr232's trace has no leave form"))),
    flag("--trace-sp", "off",
         vms(implemented(), gap(kGapTraceNote),
             not_applicable("kr232's trace has no stack-pointer form"))),
    flag("--trace-fault", "off",
         vms(implemented(), gap(kGapTraceNote),
             not_applicable("kr232's trace has no fault form"))),
    flag("--stats", "off",
         vms(implemented(), gap(kGapStatsNote), implemented())),
    value("--symbols", ValueType::Path, "none", all_implemented()),
    // 4.3 Debug instruments.
    value("--break", ValueType::Address, "none", all_implemented()),
    value("--break-max", ValueType::Count, "1", all_implemented()),
    value("--watch", ValueType::Address, "none", all_implemented()),
    value("--watch-page", ValueType::Address, "none", all_implemented()),
    flag("--watch-fp", "off", all_implemented()),
    // 4.4 Input devices.
    flag("--console", "off", all_implemented()),
    value("--console-input", ValueType::Text, "none", all_implemented()),
    value("--console-inputfile", ValueType::Path, "none", all_implemented()),
    value("--serial-input", ValueType::Text, "none",
          vms(implemented(), not_applicable("kr216 has no serial device"),
              not_applicable("kr232 has no serial device"))),
    value("--serial-inputfile", ValueType::Path, "none",
          vms(implemented(), not_applicable("kr216 has no serial device"),
              not_applicable("kr232 has no serial device"))),
    value("--display-input", ValueType::Text, "none",
          vms(implemented(), implemented(),
              implemented())),
    value("--display-inputfile", ValueType::Path, "none",
          vms(implemented(), implemented(),
              implemented())),
    value("--keyboard-input", ValueType::Text, "none",
          vms(implemented(), not_applicable("kr216 has no keyboard device"),
              implemented())),
    value("--keyboard-inputfile", ValueType::Path, "none",
          vms(implemented(), not_applicable("kr216 has no keyboard device"),
              implemented())),
    // 4.5 Presentation.
    value_enum("--display", std::span<const std::string_view>(kDisplayValues), "window",
               vms(implemented(), implemented(), implemented())),
    [] {
        OptionSpec option = value_enum(
            "--display-source",
            std::span<const std::string_view>(kDisplaySourceValues), "auto",
            vms(implemented(), not_applicable("kr216 presents text only"),
                implemented()));
        // kr32OS draws text into its framebuffer; the standalone terminal device
        // has no presenter snapshot, so `text` stays a kr32 difference for now.
        option.vm_values[0] = std::span<const std::string_view>(kDisplaySourceKr32);
        return option;
    }(),
    value("--screenshot", ValueType::Path, "none",
          vms(implemented(), implemented(), implemented())),
    // 4.6 Observation.
    [] {
        OptionSpec option = value_enum(
            "--dump", std::span<const std::string_view>(kDumpValues), "none",
            all_implemented(), true);
        option.vm_values[0] = std::span<const std::string_view>(kDumpKr32);
        option.vm_values[1] = std::span<const std::string_view>(kDumpKr216);
        option.vm_values[2] = std::span<const std::string_view>(kDumpKr232);
        return option;
    }(),
    // 4.7 Filesystem.
    value("--fs-root", ValueType::Path, ".",
          vms(implemented(), gap(kGapFsKr216Note), gap(kGapFsKr232Note))),
    value("--fs-quota", ValueType::Size, "1M",
          vms(implemented(), gap(kGapFsKr216Note), gap(kGapFsKr232Note))),
    flag("--fs-read-only", "off",
         vms(implemented(), gap(kGapFsKr216Note), gap(kGapFsKr232Note))),
    flag("--fs-disable", "off",
         vms(not_applicable("retired with kr16; the --fs-* options are the family interface"),
             not_applicable("retired with kr16; the --fs-* options are the family interface"),
             not_applicable("retired with kr16; the --fs-* options are the family interface"))),
    // 4.8 Process and introspection.
    flag("--help", "off", all_implemented()),
    flag("--version", "off", all_implemented()),
    flag("--dump-schema", "off", all_implemented()),
    // 4.9 Debugger (command: dbg).
    value("--load", ValueType::Path, "none", all_implemented()),
    value("--toolchain", ValueType::Path, "none", all_implemented()),
    value("--source-root", ValueType::Path, "cwd", all_implemented()),
    value("--break-line", ValueType::Count, "0", all_implemented()),
    value("--run", ValueType::Count, "0", all_implemented()),
    value("--frames", ValueType::Count, "0", all_implemented()),
    flag("--headless", "off", all_implemented()),
    flag("--no-stop-at-main", "off", all_implemented()),
    flag("--print-status", "off", all_implemented()),
}};

constexpr std::array<VmSpec, kVmCount> kVms{{
    {VmId::Kr32, "kr32", "0.3.0", "(ISA 0.3, container 1, host ABI 1, debug 1)"},
    {VmId::Kr216, "kr216", "0.1.0", "(ISA 1, container 1, host ABI 1, debug 1)"},
    {VmId::Kr232, "kr232", "0.1.0", "(ISA 1, container 1, host ABI 1, debug 1)"},
}};

std::size_t edit_distance(std::string_view a, std::string_view b) noexcept {
    constexpr std::size_t kMax = 64;
    if (a.size() > kMax || b.size() > kMax) {
        return kMax;
    }
    std::array<std::size_t, kMax + 1> previous{};
    std::array<std::size_t, kMax + 1> current{};
    for (std::size_t j = 0; j <= b.size(); ++j) {
        previous[j] = j;
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        current[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t substitution =
                previous[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            current[j] = std::min({previous[j] + 1, current[j - 1] + 1, substitution});
        }
        previous = current;
    }
    return previous[b.size()];
}

}  // namespace

const Spec& spec() noexcept {
    static constexpr Spec value{kSurface, kSchemaVersion,
                                "<vm> <command> [<image>] [options] [-- guest args]",
                                kCommands, kOptions, kVms};
    return value;
}

const CommandSpec* find_command(std::string_view name) noexcept {
    for (const auto& command : kCommands) {
        if (command.name == name) {
            return &command;
        }
    }
    return nullptr;
}

const OptionSpec* find_option(std::string_view name) noexcept {
    for (const auto& option : kOptions) {
        if (option.name == name) {
            return &option;
        }
    }
    return nullptr;
}

std::span<const std::string_view> values_for(const OptionSpec& option,
                                             VmId vm) noexcept {
    const auto& restricted = option.vm_values[vm_index(vm)];
    if (!restricted.empty()) {
        return restricted;
    }
    return option.values;
}

bool declares_value(const OptionSpec& option, VmId vm,
                    std::string_view value) noexcept {
    const auto declared = values_for(option, vm);
    return std::find(declared.begin(), declared.end(), value) != declared.end();
}

std::string_view suggest_option(std::string_view name) noexcept {
    std::string_view best;
    std::size_t best_distance = 3;
    for (const auto& option : kOptions) {
        const std::size_t distance = edit_distance(name, option.name);
        if (distance < best_distance) {
            best_distance = distance;
            best = option.name;
        }
    }
    return best;
}

}  // namespace krcm::surface2
