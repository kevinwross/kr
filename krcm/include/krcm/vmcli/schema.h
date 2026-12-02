#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

// The machine-readable form of the `krvm surface 1` tables (ADR 0074). A VM's
// `--dump-schema` prints exactly this document and krdbg's launcher reads it, so
// the output is byte-stable: the field order below is part of the document, and
// the checked-in golden under tests/fixtures/vmcli/ is the byte reference.
namespace krcm::vmcli {

namespace detail {

inline void json_indent(std::string& out, std::size_t depth) {
    out.append(depth * 2, ' ');
}

inline void json_escape(std::string& out, std::string_view text) {
    for (const char character : text) {
        const unsigned char byte = static_cast<unsigned char>(character);
        switch (character) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (byte < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += kHex[(byte >> 4) & 0x0F];
                    out += kHex[byte & 0x0F];
                } else {
                    out += character;
                }
                break;
        }
    }
}

inline void json_string(std::string& out, std::string_view text) {
    out += '"';
    json_escape(out, text);
    out += '"';
}

inline void json_nullable_string(std::string& out, std::string_view text) {
    if (text.empty()) {
        out += "null";
    } else {
        json_string(out, text);
    }
}

[[nodiscard]] inline std::string value_kind_name(ValueKind kind) {
    switch (kind) {
        case ValueKind::Flag: return "flag";
        case ValueKind::Address: return "address";
        case ValueKind::Count: return "count";
        case ValueKind::Size: return "size";
        case ValueKind::Path: return "path";
        case ValueKind::Text: return "text";
        case ValueKind::Enum: return "enum";
    }
    return "flag";
}

[[nodiscard]] inline std::string option_class_name(OptionClass option_class) {
    switch (option_class) {
        case OptionClass::Core: return "core";
        case OptionClass::Extension: return "extension";
    }
    return "core";
}

[[nodiscard]] inline std::string device_id_name(DeviceId id) {
    switch (id) {
        case DeviceId::Console: return "console";
        case DeviceId::Display: return "display";
        case DeviceId::Keyboard: return "keyboard";
    }
    return "console";
}

// One JSON array of VM ids for a support mask, in family order.
[[nodiscard]] inline std::string vm_list(std::uint8_t vms) {
    std::string out = "[";
    bool first = true;
    for (const VmSpec& vm : kVms) {
        if ((vms & vm_bit(vm.id_value)) == 0) {
            continue;
        }
        if (!first) {
            out += ", ";
        }
        first = false;
        json_string(out, vm.id);
    }
    out += ']';
    return out;
}

inline void emit_value(std::string& out, std::size_t depth,
                       const ValueSpec& value) {
    if (!value.takes_value()) {
        out += "null";
        return;
    }
    out += "{\n";
    json_indent(out, depth + 1);
    out += "\"kind\": ";
    json_string(out, value_kind_name(value.kind));
    if (!value.placeholder.empty()) {
        out += ",\n";
        json_indent(out, depth + 1);
        out += "\"placeholder\": ";
        json_string(out, value.placeholder);
    }
    if (value.kind == ValueKind::Address || value.kind == ValueKind::Count ||
        value.kind == ValueKind::Size) {
        out += ",\n";
        json_indent(out, depth + 1);
        out += "\"max\": ";
        out += std::to_string(value.max);
    }
    if (!value.unit.empty()) {
        out += ",\n";
        json_indent(out, depth + 1);
        out += "\"unit\": ";
        json_string(out, value.unit);
    }
    if (!value.enum_values.empty()) {
        out += ",\n";
        json_indent(out, depth + 1);
        out += "\"enum\": ";
        json_string(out, value.enum_values);
    }
    if (value.suffix) {
        out += ",\n";
        json_indent(out, depth + 1);
        out += "\"suffix\": true";
    }
    out += '\n';
    json_indent(out, depth);
    out += '}';
}

inline void emit_option(std::string& out, std::size_t depth,
                        const OptionSpec& option, const VmSpec& vm) {
    json_indent(out, depth);
    out += "{\n";
    json_indent(out, depth + 1);
    out += "\"name\": ";
    json_string(out, option.name);
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"class\": ";
    json_string(out, option_class_name(option.option_class));
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"value\": ";
    emit_value(out, depth + 1, option.value);
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"default\": ";
    json_nullable_string(out, option.default_for(vm.id_value));
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"repeatable\": ";
    out += option.repeatable ? "true" : "false";
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"summary\": ";
    json_string(out, option.summary);
    out += '\n';
    json_indent(out, depth);
    out += '}';
}

inline void emit_options(std::string& out, std::size_t depth,
                         const VmSpec& vm) {
    json_indent(out, depth);
    out += "[\n";
    bool first = true;
    for (const OptionSpec& option : kCoreOptions) {
        if (!option.supports(vm.id_value)) {
            continue;
        }
        if (!first) {
            out += ",\n";
        }
        first = false;
        emit_option(out, depth + 1, option, vm);
    }
    for (const OptionSpec& option : vm.extensions) {
        if (!first) {
            out += ",\n";
        }
        first = false;
        emit_option(out, depth + 1, option, vm);
    }
    out += '\n';
    json_indent(out, depth);
    out += ']';
}

inline void emit_legacy_exit(std::string& out, std::size_t depth,
                             const LegacyExitCodes& codes) {
    out += "{\n";
    json_indent(out, depth + 1);
    out += "\"budget\": ";
    out += std::to_string(codes.budget);
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"host_error\": ";
    out += std::to_string(codes.host_error);
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"usage\": ";
    out += std::to_string(codes.usage);
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"trap\": ";
    out += std::to_string(codes.trap);
    out += ",\n";
    json_indent(out, depth + 1);
    out += "\"note\": ";
    json_string(out, codes.note);
    out += '\n';
    json_indent(out, depth);
    out += '}';
}

}  // namespace detail

// The complete schema document. The layout is fixed: `schema`, `schema_version`,
// `surface`, `grammar`, `alias_removal`, `devices`, `exit_policy`, `spellings`,
// `vms`, in that order, two-space indent, trailing newline.
[[nodiscard]] inline std::string schema_json() {
    std::string out = "{\n";

    out += "  \"schema\": ";
    detail::json_string(out, kSchemaDocument);
    out += ",\n  \"schema_version\": ";
    out += std::to_string(kSchemaVersion);
    out += ",\n  \"surface\": ";
    detail::json_string(out, kSurface);
    out += ",\n  \"grammar\": ";
    detail::json_string(out, "<vm> vm <image> [options] [-- guest args]");
    out += ",\n  \"alias_removal\": ";
    detail::json_string(out, kAliasRemoval);
    out += ",\n";

    out += "  \"devices\": [\n";
    bool first = true;
    for (const DeviceSpec& device : kDevices) {
        if (!first) {
            out += ",\n";
        }
        first = false;
        detail::json_indent(out, 2);
        out += "{\n";
        detail::json_indent(out, 3);
        out += "\"id\": ";
        detail::json_string(out, detail::device_id_name(device.id));
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"name\": ";
        detail::json_string(out, device.name);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"text_option\": ";
        detail::json_string(out, device.text_option);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"file_option\": ";
        detail::json_string(out, device.file_option);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"vms\": ";
        out += detail::vm_list(device.vms);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"summary\": ";
        detail::json_string(out, device.summary);
        out += '\n';
        detail::json_indent(out, 2);
        out += '}';
    }
    out += "\n  ],\n";

    out += "  \"exit_policy\": {\n";
    out += "    \"default\": ";
    detail::json_string(out, kLegacyExitPolicy.name);
    out += ",\n    \"family\": {\n";
    out += "      \"guest\": ";
    detail::json_string(out, kFamilyExitPolicy.guest_verbatim ? "verbatim" : "remapped");
    out += ",\n      \"budget\": ";
    out += std::to_string(kFamilyExitPolicy.budget);
    out += ",\n      \"host_error\": ";
    out += std::to_string(kFamilyExitPolicy.host_error);
    out += ",\n      \"trap\": ";
    out += std::to_string(kFamilyExitPolicy.trap);
    out += "\n    },\n    \"legacy\": {\n";
    bool first_legacy = true;
    for (const VmSpec& vm : kVms) {
        if (!first_legacy) {
            out += ",\n";
        }
        first_legacy = false;
        detail::json_indent(out, 3);
        detail::json_string(out, vm.id);
        out += ": ";
        detail::emit_legacy_exit(out, 3, vm.legacy_exit);
    }
    out += "\n    }\n  },\n";

    out += "  \"spellings\": [\n";
    first = true;
    for (const AliasSpec& row : kSpellings) {
        if (!first) {
            out += ",\n";
        }
        first = false;
        detail::json_indent(out, 2);
        out += "{\n";
        detail::json_indent(out, 3);
        out += "\"spelling\": ";
        detail::json_string(out, row.spelling);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"canonical\": ";
        detail::json_string(out, row.canonical);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"deprecated\": ";
        out += row.deprecated() ? "true" : "false";
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"vms\": ";
        out += detail::vm_list(row.vms);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"targets\": {";
        bool first_target = true;
        for (const VmSpec& vm : kVms) {
            const std::string_view target = row.target_for(vm.id_value);
            if (target.empty()) {
                continue;
            }
            if (!first_target) {
                out += ", ";
            }
            first_target = false;
            detail::json_string(out, vm.id);
            out += ": ";
            detail::json_string(out, target);
        }
        out += "},\n";
        detail::json_indent(out, 3);
        out += "\"note\": ";
        detail::json_string(out, row.note);
        out += '\n';
        detail::json_indent(out, 2);
        out += '}';
    }
    out += "\n  ],\n";

    out += "  \"vms\": [\n";
    first = true;
    for (const VmSpec& vm : kVms) {
        if (!first) {
            out += ",\n";
        }
        first = false;
        detail::json_indent(out, 2);
        out += "{\n";
        detail::json_indent(out, 3);
        out += "\"id\": ";
        detail::json_string(out, vm.id);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"display_name\": ";
        detail::json_string(out, vm.display_name);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"image\": ";
        detail::json_string(out, vm.image_description);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"budget\": {\n";
        detail::json_indent(out, 4);
        out += "\"option\": ";
        detail::json_string(out, "--max-steps");
        out += ",\n";
        detail::json_indent(out, 4);
        out += "\"unit\": ";
        detail::json_string(out, vm.budget_unit);
        out += "\n";
        detail::json_indent(out, 3);
        out += "},\n";
        detail::json_indent(out, 3);
        out += "\"legacy_exit\": ";
        detail::emit_legacy_exit(out, 3, vm.legacy_exit);
        out += ",\n";
        detail::json_indent(out, 3);
        out += "\"options\": ";
        detail::emit_options(out, 3, vm);
        out += '\n';
        detail::json_indent(out, 2);
        out += '}';
    }
    out += "\n  ]\n";
    out += "}\n";
    return out;
}

}  // namespace krcm::vmcli
