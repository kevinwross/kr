#include "krcm/surface2/parse.h"

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace krcm::surface2 {
namespace {

std::string line(VmId vm, std::string_view message) {
    return std::string(vm_name(vm)) + ": " + std::string(message);
}

std::string quote(std::string_view what) { return "'" + std::string(what) + "'"; }

bool all_digits(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    for (const char c : text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

bool convert_number(std::string_view text, std::uint64_t& number) {
    number = 0;
    if (!all_digits(text)) {
        return false;
    }
    for (const char c : text) {
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (number > (UINT64_MAX - digit) / 10) {
            return false;
        }
        number = number * 10 + digit;
    }
    return true;
}

bool convert_address(std::string_view text, std::uint64_t& address) {
    if (text.size() > 2 && (text[0] == '0') && (text[1] == 'x' || text[1] == 'X')) {
        const std::string_view digits = text.substr(2);
        if (digits.empty() || digits.size() > 16) {
            return false;
        }
        address = 0;
        for (const char c : digits) {
            const unsigned char uc = static_cast<unsigned char>(c);
            std::uint64_t value = 0;
            if (uc >= '0' && uc <= '9') {
                value = static_cast<std::uint64_t>(uc - '0');
            } else if (uc >= 'a' && uc <= 'f') {
                value = static_cast<std::uint64_t>(uc - 'a') + 10;
            } else if (uc >= 'A' && uc <= 'F') {
                value = static_cast<std::uint64_t>(uc - 'A') + 10;
            } else {
                return false;
            }
            if (address > (UINT64_MAX - value) / 16) {
                return false;
            }
            address = address * 16 + value;
        }
        return true;
    }
    return convert_number(text, address);
}

// One optional K/M/G suffix, case-insensitive; the contract's example '5MM' is a
// value with two suffixes and is rejected.
bool convert_size(std::string_view text, std::uint64_t& bytes) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t multiplier = 1;
    std::string_view digits = text;
    const char last = static_cast<char>(
        std::tolower(static_cast<unsigned char>(text.back())));
    if (last == 'k' || last == 'm' || last == 'g') {
        multiplier = last == 'k' ? 1024ull
                     : last == 'm' ? 1024ull * 1024ull
                                   : 1024ull * 1024ull * 1024ull;
        digits = text.substr(0, text.size() - 1);
    }
    std::uint64_t value = 0;
    if (!convert_number(digits, value)) {
        return false;
    }
    if (value > UINT64_MAX / multiplier) {
        return false;
    }
    bytes = value * multiplier;
    return true;
}

std::string expected_values(const OptionSpec& option, VmId vm) {
    std::string result = "expected one of: ";
    bool first = true;
    for (const auto& declared : values_for(option, vm)) {
        if (!first) {
            result += ", ";
        }
        first = false;
        result += std::string(declared);
    }
    return result;
}

// Runs the option × VM cell check before any value conversion.
bool check_support(VmId vm, const OptionSpec& option, ParseResult& result) {
    const auto& cell = option.vms[vm_index(vm)];
    switch (cell.kind) {
    case Support::Kind::Implemented:
        return true;
    case Support::Kind::Gap:
        result.error = line(vm, quote(option.name) + " is not implemented on this machine (" +
                                     std::string(cell.note) + ")");
        return false;
    case Support::Kind::NotApplicable:
        result.error = line(vm, quote(option.name) + " is not applicable; " +
                                     std::string(cell.note));
        return false;
    }
    return false;
}

}  // namespace

const Value& Parsed::find(std::string_view name) const noexcept {
    const auto& options = spec().options;
    for (std::size_t index = 0; index < options.size(); ++index) {
        if (options[index].name == name) {
            return values[index];
        }
    }
    static const Value missing{};
    return missing;
}

bool Parsed::has(std::string_view name) const noexcept { return find(name).set; }

std::string_view type_name(ValueType type) noexcept {
    switch (type) {
    case ValueType::None:
        return "flag";
    case ValueType::Text:
        return "text";
    case ValueType::Path:
        return "path";
    case ValueType::Enum:
        return "enum";
    case ValueType::Address:
        return "addr";
    case ValueType::Count:
        return "count";
    case ValueType::Size:
        return "size";
    }
    return "value";
}

ParseResult parse(VmId vm, std::vector<std::string_view> args) {
    ParseResult result;
    result.parsed.values.assign(spec().options.size(), Value{});

    std::size_t index = 0;
    if (index >= args.size()) {
        result.error = line(vm, "expected a command (vm, dis, size" +
                                    std::string(vm == VmId::Kr32 ? ", os" : "") + ")");
        return result;
    }
    const CommandSpec* command = find_command(args[index]);
    if (command == nullptr) {
        result.error = line(vm, "unknown command " + quote(args[index]) +
                                    "; expected vm, dis, size" +
                                    std::string(vm == VmId::Kr32 ? ", os" : ""));
        return result;
    }
    const std::uint8_t vm_bit = static_cast<std::uint8_t>(1u << vm_index(vm));
    if ((command->vm_mask & vm_bit) == 0) {
        result.error = line(vm, "the " + quote(command->name) + " command is not available on this machine");
        return result;
    }
    result.parsed.command = command;
    ++index;

    bool parsing_options = true;
    bool seen_image = false;
    while (index < args.size()) {
        const std::string_view argument = args[index];
        if (parsing_options && argument == "--") {
            parsing_options = false;
            ++index;
            continue;
        }
        if (parsing_options && argument.size() > 1 && argument.front() == '-' &&
            argument != "-") {
            const OptionSpec* option = find_option(argument);
            if (option == nullptr) {
                const std::string_view suggestion = suggest_option(argument);
                std::string message = "unknown option " + quote(argument);
                if (!suggestion.empty()) {
                    message += "; did you mean " + quote(suggestion) + "?";
                }
                result.error = line(vm, message);
                return result;
            }
            const std::size_t option_index =
                static_cast<std::size_t>(option - spec().options.data());
            Value& slot = result.parsed.values[option_index];
            if (slot.set && !option->repeatable) {
                result.error = line(vm, "option " + quote(option->name) + " was given more than once");
                return result;
            }
            if (slot.set && option->repeatable) {
                // A repeatable option's repeated values are appended by the consumer
                // through the image/guest-argument channel it owns; the model keeps
                // the last value here and the consumer may re-read argv. The switch
                // currently has one repeatable option, --dump.
                ++index;
                continue;
            }
            if (!check_support(vm, *option, result)) {
                return result;
            }
            slot.set = true;
            if (option->kind == OptionKind::Flag) {
                slot.flag = true;
                slot.text = option->name;
                ++index;
                continue;
            }
            if (index + 1 >= args.size()) {
                result.error = line(vm, "option " + quote(option->name) +
                                            " needs a value (<" +
                                            std::string(type_name(option->type)) + ">)");
                return result;
            }
            const std::string_view raw = args[index + 1];
            slot.text = raw;
            switch (option->type) {
            case ValueType::Enum:
                if (!declares_value(*option, vm, raw)) {
                    result.error = line(vm, "invalid value for " + quote(option->name) +
                                                ": " + quote(raw) + " (" +
                                                expected_values(*option, vm) + ")");
                    return result;
                }
                break;
            case ValueType::Address:
                if (!convert_address(raw, slot.number)) {
                    result.error = line(vm, "invalid value for " + quote(option->name) +
                                                ": " + quote(raw) +
                                                " (expected an address, decimal or 0x hex)");
                    return result;
                }
                break;
            case ValueType::Count:
                if (!convert_number(raw, slot.number)) {
                    result.error = line(vm, "invalid value for " + quote(option->name) +
                                                ": " + quote(raw) +
                                                " (expected a non-negative count)");
                    return result;
                }
                break;
            case ValueType::Size:
                if (!convert_size(raw, slot.number)) {
                    result.error = line(vm, "invalid value for " + quote(option->name) +
                                                ": " + quote(raw) + " (one suffix allowed)");
                    return result;
                }
                break;
            case ValueType::Text:
            case ValueType::Path:
            case ValueType::None:
                break;
            }
            index += 2;
            continue;
        }
        if (!seen_image) {
            result.parsed.image = argument;
            seen_image = true;
            ++index;
            continue;
        }
        if (parsing_options) {
            result.error = line(vm, "unexpected argument " + quote(argument) +
                                        " (only one image is accepted)");
            return result;
        }
        result.parsed.guest_args.push_back(argument);
        ++index;
    }

    if (!seen_image) {
        result.error = line(vm, quote(command->name) + " needs an image");
        return result;
    }
    result.ok = true;
    return result;
}

}  // namespace krcm::surface2
