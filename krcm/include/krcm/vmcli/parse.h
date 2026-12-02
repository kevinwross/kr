#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

// The strict parser for a `krvm surface 1` command line (ADR 0074). The parser
// owns the grammar, the alias resolution, the namespace rule, the numeric
// validation and the diagnostics; a VM supplies its `VmSpec` and executes the
// parsed options. Every diagnostic is a full sentence built here so two VMs do
// not word the same error two ways.
namespace krcm::vmcli {

// ---------------------------------------------------------------------------
// Numeric validation
// ---------------------------------------------------------------------------

enum class NumberStatus : std::uint8_t {
    Ok = 0,
    Empty = 1,
    Whitespace = 2,
    Sign = 3,
    MissingDigits = 4,
    TrailingJunk = 5,
    OutOfRange = 6,
};

struct NumberResult {
    NumberStatus status = NumberStatus::Ok;
    std::uint64_t value = 0;
    // The offset of the first rejected character; text.size() on success.
    std::size_t position = 0;
};

[[nodiscard]] constexpr bool ascii_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

[[nodiscard]] constexpr int ascii_hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

[[nodiscard]] constexpr bool ascii_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// Parses one strict unsigned integer: no sign, no whitespace, no trailing junk,
// `0x` requires at least one hexadecimal digit, and a value above `max` is
// rejected rather than wrapped. `position` names the first rejected character.
[[nodiscard]] constexpr NumberResult parse_unsigned(std::string_view text,
                                                    std::uint64_t max) noexcept {
    NumberResult result;
    if (text.empty()) {
        result.status = NumberStatus::Empty;
        result.position = 0;
        return result;
    }
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (ascii_space(text[index])) {
            result.status = NumberStatus::Whitespace;
            result.position = index;
            return result;
        }
    }
    if (text.front() == '+' || text.front() == '-') {
        result.status = NumberStatus::Sign;
        result.position = 0;
        return result;
    }
    std::uint64_t value = 0;
    std::size_t index = 0;
    std::uint64_t base = 10;
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        if (text.size() == 2) {
            result.status = NumberStatus::MissingDigits;
            result.position = 2;
            return result;
        }
        base = 16;
        index = 2;
    }
    for (; index < text.size(); ++index) {
        int digit = 0;
        if (base == 16) {
            digit = ascii_hex_value(text[index]);
        } else {
            digit = ascii_digit(text[index]) ? text[index] - '0' : -1;
        }
        if (digit < 0) {
            result.status = NumberStatus::TrailingJunk;
            result.position = index;
            return result;
        }
        const std::uint64_t magnitude = static_cast<std::uint64_t>(digit);
        if (magnitude > max || value > (max - magnitude) / base) {
            result.status = NumberStatus::OutOfRange;
            result.position = index;
            return result;
        }
        value = value * base + magnitude;
    }
    result.status = NumberStatus::Ok;
    result.value = value;
    result.position = text.size();
    return result;
}

struct ValueResult {
    NumberStatus status = NumberStatus::Ok;
    std::uint64_t value = 0;
    std::size_t position = 0;
};

// Validates one option value against its spec. A Size spec with `suffix` accepts
// one trailing K, M or G (case-insensitive). Path and Text reject an empty value.
// Enum is checked by the caller, which owns the spelling of the allowed words.
[[nodiscard]] inline ValueResult parse_value(const ValueSpec& spec,
                                             std::string_view text) noexcept {
    ValueResult result;
    if (spec.kind == ValueKind::Flag) {
        return result;
    }
    if (spec.kind == ValueKind::Path || spec.kind == ValueKind::Text) {
        if (text.empty()) {
            result.status = NumberStatus::Empty;
        }
        return result;
    }
    if (spec.kind == ValueKind::Enum) {
        return result;
    }
    if (spec.kind != ValueKind::Size) {
        const NumberResult number = parse_unsigned(text, spec.max);
        result.status = number.status;
        result.value = number.value;
        result.position = number.position;
        return result;
    }
    if (text.empty()) {
        result.status = NumberStatus::Empty;
        return result;
    }
    std::uint64_t multiplier = 1;
    std::string_view digits = text;
    if (spec.suffix) {
        const char last = text.back();
        if (last == 'k' || last == 'K') {
            multiplier = 1024;
            digits = text.substr(0, text.size() - 1);
        } else if (last == 'm' || last == 'M') {
            multiplier = 1024ull * 1024ull;
            digits = text.substr(0, text.size() - 1);
        } else if (last == 'g' || last == 'G') {
            multiplier = 1024ull * 1024ull * 1024ull;
            digits = text.substr(0, text.size() - 1);
        }
    }
    const NumberResult number = parse_unsigned(digits, spec.max / multiplier);
    result.status = number.status;
    result.position = number.position;
    if (number.status == NumberStatus::Ok) {
        result.value = number.value * multiplier;
    }
    return result;
}

// ---------------------------------------------------------------------------
// Parse results
// ---------------------------------------------------------------------------

enum class ParseCode : std::uint8_t {
    Ok = 0,
    // The host prints help, the version tuple or the schema document and exits 0.
    Help = 1,
    Version = 2,
    DumpSchema = 3,
    MissingImage = 4,
    UnknownOption = 5,
    ForeignNamespace = 6,
    MissingValue = 7,
    InvalidValue = 8,
    UnexpectedPositional = 9,
};

// A failed parse. `detail` is the reason phrase; `formatError` frames it with the
// VM name so the host prints one line and exits.
struct ParseError {
    ParseCode code = ParseCode::Ok;
    std::string spelling;
    std::string detail;
    std::string suggestion;
    std::string foreign_vm;
};

struct ParsedOption {
    // The canonical surface-1 name, which is always a declared option.
    std::string_view name;
    // The spelling as typed; for a deprecated option this differs from `name`.
    std::string_view spelling;
    // The value as typed; empty for a flag.
    std::string value;
    bool deprecated = false;
};

struct ParseResult {
    ParseCode code = ParseCode::Ok;
    const VmSpec* vm = nullptr;
    std::string_view image;
    std::vector<ParsedOption> options;
    std::vector<std::string> guest_args;
    // One deprecation sentence per deprecated option, in typing order.
    std::vector<std::string> warnings;
    ParseError error;

    // True when the command line is usable. Informational codes are handled by
    // the host before execution, so they are not an execution-ready result.
    [[nodiscard]] bool ok() const noexcept { return code == ParseCode::Ok; }
    [[nodiscard]] bool informational() const noexcept {
        return code == ParseCode::Help || code == ParseCode::Version ||
               code == ParseCode::DumpSchema;
    }
    // The first occurrence of a canonical option, or nullptr. The last occurrence
    // wins for every option except a repeatable one, whose callers read `options`.
    [[nodiscard]] const ParsedOption* find(std::string_view name) const noexcept {
        const ParsedOption* found = nullptr;
        for (const ParsedOption& option : options) {
            if (option.name == name) {
                found = &option;
            }
        }
        return found;
    }
};

// ---------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------

[[nodiscard]] inline std::string value_kind_words(ValueKind kind) {
    switch (kind) {
        case ValueKind::Flag: return "no value";
        case ValueKind::Address: return "an unsigned address";
        case ValueKind::Count: return "an unsigned integer";
        case ValueKind::Size: return "an unsigned byte count";
        case ValueKind::Path: return "a non-empty path";
        case ValueKind::Text: return "non-empty text";
        case ValueKind::Enum: return "one of the listed words";
    }
    return "a value";
}

[[nodiscard]] inline std::string number_reason(const NumberResult& result,
                                               std::string_view text) {
    switch (result.status) {
        case NumberStatus::Ok:
            return {};
        case NumberStatus::Empty:
            return "empty value";
        case NumberStatus::Whitespace:
            return "whitespace is not allowed";
        case NumberStatus::Sign:
            return "a sign is not allowed";
        case NumberStatus::MissingDigits:
            return "0x needs at least one hexadecimal digit";
        case NumberStatus::TrailingJunk: {
            std::string reason = "unexpected character '";
            if (result.position < text.size()) {
                reason.push_back(text[result.position]);
            }
            reason += "'";
            return reason;
        }
        case NumberStatus::OutOfRange:
            return "out of range";
    }
    return "invalid value";
}

// The sentence after `<vm>: ` for a value the parser rejected.
[[nodiscard]] inline std::string invalid_value_detail(std::string_view spelling,
                                                      std::string_view text,
                                                      const ValueSpec& spec,
                                                      const ValueResult& value) {
    std::string detail = "invalid value for '";
    detail += spelling;
    detail += "': '";
    detail += text;
    detail += "' (";
    if (value.status == NumberStatus::OutOfRange) {
        detail += "out of range: at most ";
        detail += std::to_string(spec.max);
    } else if (value.status == NumberStatus::Empty) {
        detail += "expected ";
        detail += value_kind_words(spec.kind);
    } else {
        const NumberResult number{value.status, value.value, value.position};
        detail += number_reason(number, text);
    }
    detail += ")";
    return detail;
}

// Builds the one-line diagnostic a host prints for a failed parse.
[[nodiscard]] inline std::string format_error(const VmSpec& vm, const ParseError& error) {
    std::string message(vm.id);
    message += ": ";
    switch (error.code) {
        case ParseCode::MissingImage:
            message += "vm needs an image path";
            break;
        case ParseCode::UnknownOption:
            message += "unknown option '";
            message += error.spelling;
            message += "'";
            if (!error.suggestion.empty()) {
                message += "; did you mean '";
                message += error.suggestion;
                message += "'?";
            }
            break;
        case ParseCode::ForeignNamespace:
            message += "'";
            message += error.spelling;
            message += "' is a ";
            message += error.foreign_vm;
            message += " option, not valid for ";
            message += vm.id;
            break;
        case ParseCode::MissingValue:
            message += "option '";
            message += error.spelling;
            message += "' needs a value (";
            message += error.detail;
            message += ")";
            break;
        case ParseCode::InvalidValue:
            message += error.detail;
            break;
        case ParseCode::UnexpectedPositional:
            message += "unexpected argument '";
            message += error.spelling;
            message += "'; the image is the only positional argument";
            break;
        case ParseCode::Ok:
        case ParseCode::Help:
        case ParseCode::Version:
        case ParseCode::DumpSchema:
            message += "no error";
            break;
    }
    return message;
}

// The one-line warning for a deprecated spelling. A host prints it once per
// occurrence before the run.
[[nodiscard]] inline std::string deprecation_warning(const VmSpec& vm,
                                                     const ParsedOption& option) {
    std::string warning(vm.id);
    warning += ": '";
    warning += option.spelling;
    warning += "' is deprecated; use '";
    warning += option.name;
    warning += "' (removed at ";
    warning += kAliasRemoval;
    warning += ")";
    return warning;
}

// ---------------------------------------------------------------------------
// Suggestions
// ---------------------------------------------------------------------------

// The largest edit distance at which a misspelling is still named. Two covers one
// wrong, missing or extra character and one transposition; three is a different
// word far more often than it is a typo.
inline constexpr std::size_t kSuggestionThreshold = 2;

// Plain Levenshtein distance with unit insertion, deletion and substitution.
[[nodiscard]] inline std::size_t edit_distance(std::string_view left,
                                               std::string_view right) {
    if (left.empty()) return right.size();
    if (right.empty()) return left.size();
    std::vector<std::size_t> previous(right.size() + 1);
    std::vector<std::size_t> current(right.size() + 1);
    for (std::size_t column = 0; column <= right.size(); ++column) {
        previous[column] = column;
    }
    for (std::size_t row = 1; row <= left.size(); ++row) {
        current[0] = row;
        for (std::size_t column = 1; column <= right.size(); ++column) {
            const std::size_t substitution =
                previous[column - 1] +
                (left[row - 1] == right[column - 1] ? 0u : 1u);
            const std::size_t insertion = current[column - 1] + 1;
            const std::size_t deletion = previous[column] + 1;
            std::size_t best = substitution;
            if (insertion < best) best = insertion;
            if (deletion < best) best = deletion;
            current[column] = best;
        }
        previous.swap(current);
    }
    return previous[right.size()];
}

// Picks the closest candidate within the threshold. The first candidate in the
// supplied order wins a tie, so the caller's table order makes the answer stable.
[[nodiscard]] inline std::string suggest(
    std::string_view spelling, std::span<const std::string_view> candidates) {
    std::string best;
    std::size_t best_distance = kSuggestionThreshold + 1;
    for (const std::string_view candidate : candidates) {
        if (candidate == spelling) {
            continue;
        }
        const std::size_t distance = edit_distance(spelling, candidate);
        if (distance < best_distance) {
            best_distance = distance;
            best = std::string(candidate);
        }
    }
    if (best.empty() || best_distance > kSuggestionThreshold ||
        best_distance >= spelling.size()) {
        return {};
    }
    return best;
}

namespace detail {

// Appends every spelling a VM accepts to `out`, in table order: the core options
// it supports, its extensions, then its spelling-map rows.
inline void collect_candidate_names(const VmSpec& vm,
                                    std::span<const AliasSpec> spellings,
                                    std::vector<std::string_view>& out) {
    out.clear();
    for (const OptionSpec& option : kCoreOptions) {
        if (option.supports(vm.id_value)) {
            out.push_back(option.name);
        }
    }
    for (const OptionSpec& option : vm.extensions) {
        out.push_back(option.name);
    }
    for (const AliasSpec& row : spellings) {
        if (row.target_for(vm.id_value) != std::string_view{}) {
            out.push_back(row.spelling);
        }
    }
}

[[nodiscard]] inline bool matches_enum(const ValueSpec& spec,
                                       std::string_view text) {
    std::size_t begin = 0;
    while (begin <= spec.enum_values.size()) {
        const std::size_t end = spec.enum_values.find('|', begin);
        const std::string_view word = spec.enum_values.substr(
            begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        if (word == text) {
            return true;
        }
        if (end == std::string_view::npos) {
            break;
        }
        begin = end + 1;
    }
    return false;
}

}  // namespace detail

// ---------------------------------------------------------------------------
// The parser
// ---------------------------------------------------------------------------

// Parses the arguments after the `vm` word: the image, the options, then `--`
// and the guest arguments. `argv` views must outlive the result's image and
// option spellings; copied values and guest arguments live in the result.
//
// The grammar is `<vm> vm <image> [options] [-- guest args]`. `--help`, `-h`,
// `--version` and `--dump-schema` are handled anywhere before `--` and stop
// option parsing; every other option is resolved in the supplied spelling map,
// validated, and recorded. A foreign namespace is a named error rather than an
// unknown option.
//
// A valued option accepts its value as the following argument or attached with
// `=`: `--screenshot shot.ppm` and `--screenshot=shot.ppm` are the same option
// and value, as are the deprecated aliases. The attached form is split only when
// the name before `=` resolves to a declared option that takes a value, so a flag
// written with `=` and an unrelated `=` inside a guest argument both stay what
// they are.
[[nodiscard]] inline ParseResult parse(const VmSpec& vm,
                                       std::span<const std::string_view> argv,
                                       std::span<const AliasSpec> spellings = kSpellings) {
    ParseResult result;
    result.vm = &vm;
    bool guest_only = false;
    std::vector<std::string_view> candidates;

    const auto fail = [&result](ParseCode code, std::string spelling) {
        result.code = code;
        result.error.code = code;
        result.error.spelling = std::move(spelling);
        return result;
    };

    for (std::size_t index = 0; index < argv.size(); ++index) {
        const std::string_view argument = argv[index];
        if (guest_only) {
            result.guest_args.emplace_back(argument);
            continue;
        }
        if (argument == "--") {
            guest_only = true;
            continue;
        }
        if (!argument.empty() && argument.front() == '-') {
            if (argument == "--help" || argument == "-h") {
                result.code = ParseCode::Help;
                return result;
            }
            if (argument == "--version") {
                result.code = ParseCode::Version;
                return result;
            }
            if (argument == "--dump-schema") {
                result.code = ParseCode::DumpSchema;
                return result;
            }
            // An attached `--name=value` splits only when the name resolves to a
            // declared option that takes a value. Otherwise the whole argument is
            // the spelling, so an unknown or foreign name is diagnosed as typed.
            std::string_view spelling = argument;
            std::string_view attached_value;
            bool attached = false;
            if (argument.rfind("--", 0) == 0) {
                const std::size_t equals = argument.find('=');
                if (equals != std::string_view::npos) {
                    const std::string_view name = argument.substr(0, equals);
                    const ResolvedOption probe = resolve_with(vm, name, spellings);
                    if (probe.found() && probe.option->value.takes_value()) {
                        spelling = name;
                        attached_value = argument.substr(equals + 1);
                        attached = true;
                    }
                }
            }
            const ResolvedOption resolved = resolve_with(vm, spelling, spellings);
            if (!resolved.found()) {
                const std::string_view foreign_vm =
                    foreign_namespace(vm.id_value, argument);
                if (!foreign_vm.empty()) {
                    ParseResult failure = fail(ParseCode::ForeignNamespace,
                                               std::string(argument));
                    failure.error.foreign_vm = std::string(foreign_vm);
                    return failure;
                }
                detail::collect_candidate_names(vm, spellings, candidates);
                ParseResult failure =
                    fail(ParseCode::UnknownOption, std::string(argument));
                failure.error.suggestion = suggest(argument, candidates);
                return failure;
            }
            ParsedOption option;
            option.name = resolved.canonical;
            option.spelling = spelling;
            option.deprecated = resolved.deprecated;
            const OptionSpec& spec = *resolved.option;
            if (spec.value.takes_value()) {
                std::string_view raw = attached_value;
                if (!attached) {
                    if (index + 1 >= argv.size()) {
                        ParseResult failure =
                            fail(ParseCode::MissingValue, std::string(spelling));
                        failure.error.detail = std::string(spec.value.placeholder);
                        return failure;
                    }
                    raw = argv[++index];
                }
                if (spec.value.kind == ValueKind::Enum) {
                    if (!detail::matches_enum(spec.value, raw)) {
                        std::string detail = "invalid value for '";
                        detail += spelling;
                        detail += "': '";
                        detail += raw;
                        detail += "' (expected one of ";
                        detail += spec.value.enum_values;
                        detail += ")";
                        ParseResult failure =
                            fail(ParseCode::InvalidValue, std::string(spelling));
                        failure.error.detail = std::move(detail);
                        return failure;
                    }
                } else {
                    const ValueResult value = parse_value(spec.value, raw);
                    if (value.status != NumberStatus::Ok) {
                        const std::string detail = invalid_value_detail(
                            spelling, raw, spec.value, value);
                        ParseResult failure =
                            fail(ParseCode::InvalidValue, std::string(spelling));
                        failure.error.detail = detail;
                        return failure;
                    }
                }
                option.value = std::string(raw);
            }
            if (option.deprecated) {
                result.warnings.push_back(deprecation_warning(vm, option));
            }
            result.options.push_back(std::move(option));
            continue;
        }
        if (result.image.empty()) {
            result.image = argument;
            continue;
        }
        ParseResult failure = fail(ParseCode::UnexpectedPositional,
                                   std::string(argument));
        return failure;
    }

    if (result.image.empty()) {
        result.code = ParseCode::MissingImage;
        result.error.code = ParseCode::MissingImage;
        return result;
    }
    return result;
}

}  // namespace krcm::vmcli
