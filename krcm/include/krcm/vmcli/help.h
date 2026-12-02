#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

// Generated help for a `krvm surface 1` VM (ADR 0074). The help is rendered from
// the same `VmSpec` the parser and the schema use, so a VM that adopts the table
// gets the help for free and the three cannot disagree.
namespace krcm::vmcli {

namespace detail {

// The summary column of an option line. A label wider than the column wraps its
// summary onto the following line instead of pushing the column out.
inline constexpr std::size_t kHelpIndent = 2;
inline constexpr std::size_t kHelpColumn = 32;

inline void append_help_line(std::string& out, std::string_view label,
                             std::string_view summary) {
    out.append(kHelpIndent, ' ');
    out += label;
    if (kHelpIndent + label.size() < kHelpColumn) {
        out.append(kHelpColumn - kHelpIndent - label.size(), ' ');
    } else {
        out += '\n';
        out.append(kHelpColumn, ' ');
    }
    out += summary;
    out += '\n';
}

[[nodiscard]] inline std::string help_label(const OptionSpec& option) {
    std::string label(option.name);
    if (option.value.takes_value()) {
        label += ' ';
        label += option.value.placeholder;
    }
    return label;
}

[[nodiscard]] inline std::string help_summary(const OptionSpec& option,
                                              const VmSpec& vm) {
    std::string summary(option.summary);
    const std::string_view default_text = option.default_for(vm.id_value);
    if (option.name == "--max-steps") {
        summary += " (unit: ";
        summary += vm.budget_unit;
        summary += "; default: ";
        summary += default_text;
        summary += ")";
    } else if (!default_text.empty()) {
        summary += " (default: ";
        summary += default_text;
        summary += ")";
    }
    return summary;
}

}  // namespace detail

// The complete help text for one VM. `spellings` is the map the aliases section
// is drawn from; pass an empty span in a synthetic table that has no aliases.
[[nodiscard]] inline std::string help_text(
    const VmSpec& vm, std::span<const AliasSpec> spellings = kSpellings) {
    std::string out;
    out += "usage: ";
    out += vm.id;
    out += " vm <image> [options] [-- guest args]\n\n";
    out += "Run a ";
    out += vm.display_name;
    out += " image (";
    out += vm.image_description;
    out += ").\n\n";

    out += "Common options:\n";
    for (const OptionSpec& option : kCoreOptions) {
        if (!option.supports(vm.id_value)) {
            continue;
        }
        std::string label = detail::help_label(option);
        if (option.name == "--help") {
            label = "-h, --help";
        }
        detail::append_help_line(out, label, detail::help_summary(option, vm));
    }

    out += '\n';
    out += vm.id;
    out += " options:\n";
    if (vm.extensions.empty()) {
        out += "  (none)\n";
    } else {
        for (const OptionSpec& option : vm.extensions) {
            detail::append_help_line(out, detail::help_label(option),
                                     detail::help_summary(option, vm));
        }
    }

    out += "\nAliases (deprecated; removed at ";
    out += kAliasRemoval;
    out += "):\n";
    bool any_alias = false;
    for (const AliasSpec& row : spellings) {
        if (!row.deprecated()) {
            continue;
        }
        const std::string_view target = row.target_for(vm.id_value);
        if (target.empty() || find_option(vm, target) == nullptr) {
            continue;
        }
        any_alias = true;
        std::string summary = "use ";
        summary += target;
        detail::append_help_line(out, row.spelling, summary);
    }
    if (!any_alias) {
        out += "  (none)\n";
    }

    out += "\nsurface: ";
    out += kSurface;
    out += '\n';
    return out;
}

}  // namespace krcm::vmcli
