#include "krcm/surface2/help.h"

#include "krcm/surface2/parse.h"

#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>

namespace krcm::surface2 {
namespace {

std::string_view support_suffix(const Support& cell) {
    switch (cell.kind) {
    case Support::Kind::Implemented:
        return "";
    case Support::Kind::Gap:
        return "  [gap]";
    case Support::Kind::NotApplicable:
        return "  [n/a]";
    }
    return "";
}

std::string option_line(const OptionSpec& option, VmId vm) {
    std::ostringstream out;
    out << "  " << option.name;
    if (option.kind == OptionKind::Value) {
        out << " <" << type_name(option.type) << ">";
    }
    out << "  default: " << option.default_text;
    if (option.repeatable) {
        out << " (repeatable)";
    }
    out << support_suffix(option.vms[vm_index(vm)]);
    return out.str();
}

}  // namespace

std::string help_text(VmId vm, std::string_view command) {
    const auto& model = spec();
    std::ostringstream out;
    out << "Surface 2 - " << model.surface << " (schema " << model.schema_version << ")\n";
    // The shared grammar names the executable as `<vm>`; this page is for one
    // machine, so print its name there (cli-contract.md §2).
    std::string grammar(model.grammar);
    constexpr std::string_view placeholder = "<vm>";
    if (const auto at = grammar.find(placeholder); at != std::string::npos) {
        grammar.replace(at, placeholder.size(), vm_name(vm));
    }
    out << "Usage: " << grammar << "\n";
    out << "\n";
    const std::uint8_t vm_bit = static_cast<std::uint8_t>(1u << vm_index(vm));
    out << "Commands:\n";
    for (const auto& candidate : model.commands) {
        if ((candidate.vm_mask & vm_bit) == 0) {
            continue;
        }
        if (!command.empty() && candidate.name != command) {
            continue;
        }
        out << "  " << candidate.name << " " << candidate.arguments << "  - "
            << candidate.purpose << "\n";
    }
    out << "\n";
    out << "Options (this machine's state in brackets):\n";
    for (const auto& option : model.options) {
        out << option_line(option, vm) << "\n";
    }
    return out.str();
}

std::string version_text(VmId vm) {
    for (const auto& candidate : spec().vms) {
        if (candidate.id == vm) {
            return std::string(kSurface) + " (schema " +
                   std::to_string(kSchemaVersion) + ")\n" + std::string(candidate.name) +
                   " " + std::string(candidate.version) + " " +
                   std::string(candidate.traits) + "\n";
        }
    }
    return std::string(kSurface) + "\n";
}

}  // namespace krcm::surface2
