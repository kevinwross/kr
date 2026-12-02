#include "krcm/surface2/help.h"

#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>

#include "krcm/surface2/model.h"
#include "krcm/surface2/parse.h"

namespace krcm::surface2 {
namespace {

std::string json_string(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_list(std::string_view open, std::string_view close,
                      const std::string& body) {
    return std::string(open) + body + std::string(close);
}

std::string support_json(const Support& cell) {
    switch (cell.kind) {
    case Support::Kind::Implemented:
        return json_string("implemented");
    case Support::Kind::Gap:
        return json_string("gap:" + std::string(cell.note));
    case Support::Kind::NotApplicable:
        return json_string("n/a:" + std::string(cell.note));
    }
    return json_string("implemented");
}

std::string vms_json(std::uint8_t mask) {
    std::string body;
    bool first = true;
    for (const auto& vm : spec().vms) {
        if (((mask >> vm_index(vm.id)) & 1u) == 0) {
            continue;
        }
        if (!first) {
            body += ", ";
        }
        first = false;
        body += json_string(vm.name);
    }
    return json_list("[", "]", body);
}

std::string values_json(std::span<const std::string_view> values) {
    std::string body;
    bool first = true;
    for (const auto& value : values) {
        if (!first) {
            body += ", ";
        }
        first = false;
        body += json_string(value);
    }
    return json_list("[", "]", body);
}

std::string option_json(const OptionSpec& option) {
    std::ostringstream out;
    out << "    {";
    out << "\"name\": " << json_string(option.name);
    out << ", \"kind\": "
        << json_string(option.kind == OptionKind::Flag ? "flag" : "value");
    out << ", \"type\": " << json_string(option.kind == OptionKind::Flag
                                             ? std::string_view("none")
                                             : type_name(option.type));
    out << ", \"default\": " << json_string(option.default_text);
    out << ", \"repeatable\": " << (option.repeatable ? "true" : "false");
    if (!option.values.empty()) {
        out << ", \"values\": " << values_json(option.values);
    }
    bool restricted = false;
    for (const auto& per_vm : option.vm_values) {
        restricted = restricted || !per_vm.empty();
    }
    if (restricted) {
        out << ", \"vm_values\": {";
        bool first = true;
        for (const auto& vm : spec().vms) {
            const auto values = option.vm_values[vm_index(vm.id)];
            if (values.empty()) {
                continue;
            }
            if (!first) {
                out << ", ";
            }
            first = false;
            out << json_string(vm.name) << ": " << values_json(values);
        }
        out << "}";
    }
    out << ", \"vms\": [";
    bool first_vm = true;
    for (const auto& vm : spec().vms) {
        if (!first_vm) {
            out << ", ";
        }
        first_vm = false;
        out << support_json(option.vms[vm_index(vm.id)]);
    }
    out << "]";
    out << "}";
    return out.str();
}

}  // namespace

std::string schema_json() {
    const auto& model = spec();
    std::ostringstream out;
    out << "{\n";
    out << "  \"schema\": \"krvm\",\n";
    out << "  \"schema_version\": " << model.schema_version << ",\n";
    out << "  \"surface\": " << json_string(model.surface) << ",\n";
    out << "  \"grammar\": " << json_string(model.grammar) << ",\n";
    out << "  \"commands\": [\n";
    for (std::size_t index = 0; index < model.commands.size(); ++index) {
        const auto& command = model.commands[index];
        out << "    {\"name\": " << json_string(command.name)
            << ", \"arguments\": " << json_string(command.arguments)
            << ", \"purpose\": " << json_string(command.purpose)
            << ", \"vms\": " << vms_json(command.vm_mask) << "}";
        out << (index + 1 == model.commands.size() ? "\n" : ",\n");
    }
    out << "  ],\n";
    out << "  \"options\": [\n";
    for (std::size_t index = 0; index < model.options.size(); ++index) {
        out << option_json(model.options[index]);
        out << (index + 1 == model.options.size() ? "\n" : ",\n");
    }
    out << "  ],\n";
    out << "  \"exit_policy\": {\"guest\": \"verbatim\", \"budget\": 124, "
           "\"host_error\": 125, \"trap\": 126},\n";
    out << "  \"vms\": [\n";
    for (std::size_t index = 0; index < model.vms.size(); ++index) {
        const auto& vm = model.vms[index];
        out << "    {\"id\": " << json_string(vm.name)
            << ", \"version\": " << json_string(vm.version)
            << ", \"traits\": " << json_string(vm.traits) << "}";
        out << (index + 1 == model.vms.size() ? "\n" : ",\n");
    }
    out << "  ]\n";
    out << "}\n";
    return out.str();
}

}  // namespace krcm::surface2
