#include "krdbg/target_catalog.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "krdbg/project.h"

namespace krdbg {
namespace {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Small text helpers
// ---------------------------------------------------------------------------

bool has_control_char(std::string_view text) {
    for (char ch : text) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte == 0x7FU) {
            return true;
        }
    }
    return false;
}

bool has_space(std::string_view text) {
    return text.find_first_of(" \t\r\n") != std::string_view::npos;
}

bool is_path_separator(char ch) { return ch == '/' || ch == '\\'; }

bool parse_hex_u64(std::string_view text, std::uint64_t& value) {
    if (text.size() < 3 || text[0] != '0' ||
        (text[1] != 'x' && text[1] != 'X')) {
        return false;
    }
    text.remove_prefix(2);
    std::uint64_t result = 0;
    for (char ch : text) {
        unsigned digit = 0;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<unsigned>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = static_cast<unsigned>(ch - 'a' + 10);
        } else if (ch >= 'A' && ch <= 'F') {
            digit = static_cast<unsigned>(ch - 'A' + 10);
        } else {
            return false;
        }
        if (result > (UINT64_MAX - digit) / 16U) {
            return false;
        }
        result = result * 16U + digit;
    }
    value = result;
    return true;
}

bool parse_address(std::string_view text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    unsigned base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text.remove_prefix(2);
    }
    if (text.empty()) {
        return false;
    }
    std::uint64_t result = 0;
    for (char ch : text) {
        unsigned digit = 0;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<unsigned>(ch - '0');
        } else if (base == 16 && ch >= 'a' && ch <= 'f') {
            digit = static_cast<unsigned>(ch - 'a' + 10);
        } else if (base == 16 && ch >= 'A' && ch <= 'F') {
            digit = static_cast<unsigned>(ch - 'A' + 10);
        } else {
            return false;
        }
        if (digit >= base) {
            return false;
        }
        if (result > (UINT64_MAX - digit) / base) {
            return false;
        }
        result = result * base + digit;
    }
    value = result;
    return true;
}

bool is_identifier_text(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    for (char ch : text) {
        const bool allowed = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' ||
                             ch == '.';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

bool valid_entry_symbol(std::string_view text) {
    return !text.empty() && !has_space(text) && !has_control_char(text);
}

// ---------------------------------------------------------------------------
// JSON value and parser (the catalog loader is independent of the project
// document parser so a broken catalog cannot be accepted by project rules)
// ---------------------------------------------------------------------------

struct Json {
    enum class Type { Null, Bool, Integer, Real, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    long long integer = 0;
    std::string text;
    std::vector<Json> array;
    std::map<std::string, Json> object;
};

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : input_(input) {}

    bool parse(Json& out, std::string& error) {
        skip_space();
        if (!parse_value(out)) {
            error = error_.empty() ? "invalid JSON" : error_;
            error += " at byte " + std::to_string(position_);
            return false;
        }
        skip_space();
        if (position_ != input_.size()) {
            error = "trailing data at byte " + std::to_string(position_);
            return false;
        }
        return true;
    }

private:
    void skip_space() {
        while (position_ < input_.size()) {
            const char ch = input_[position_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                ++position_;
            } else {
                break;
            }
        }
    }

    bool fail(std::string message) {
        if (error_.empty()) {
            error_ = std::move(message);
        }
        return false;
    }

    bool parse_value(Json& out) {
        skip_space();
        if (position_ >= input_.size()) {
            return fail("unexpected end of input");
        }
        switch (input_[position_]) {
        case '{': return parse_object(out);
        case '[': return parse_array(out);
        case '"':
            out.type = Json::Type::String;
            return parse_string(out.text);
        case 't':
            if (input_.substr(position_, 4) != "true") {
                return fail("invalid literal");
            }
            position_ += 4;
            out.type = Json::Type::Bool;
            out.boolean = true;
            return true;
        case 'f':
            if (input_.substr(position_, 5) != "false") {
                return fail("invalid literal");
            }
            position_ += 5;
            out.type = Json::Type::Bool;
            out.boolean = false;
            return true;
        case 'n':
            if (input_.substr(position_, 4) != "null") {
                return fail("invalid literal");
            }
            position_ += 4;
            out.type = Json::Type::Null;
            return true;
        default:
            return parse_number(out);
        }
    }

    bool parse_object(Json& out) {
        out = Json{};
        out.type = Json::Type::Object;
        ++position_;
        skip_space();
        if (position_ < input_.size() && input_[position_] == '}') {
            ++position_;
            return true;
        }
        while (true) {
            skip_space();
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            if (out.object.find(key) != out.object.end()) {
                return fail("duplicate key \"" + key + "\"");
            }
            skip_space();
            if (position_ >= input_.size() || input_[position_] != ':') {
                return fail("expected ':'");
            }
            ++position_;
            Json value;
            if (!parse_value(value)) {
                return false;
            }
            out.object.emplace(std::move(key), std::move(value));
            skip_space();
            if (position_ >= input_.size()) {
                return fail("unterminated object");
            }
            if (input_[position_] == '}') {
                ++position_;
                return true;
            }
            if (input_[position_] != ',') {
                return fail("expected ',' or '}'");
            }
            ++position_;
        }
    }

    bool parse_array(Json& out) {
        out = Json{};
        out.type = Json::Type::Array;
        ++position_;
        skip_space();
        if (position_ < input_.size() && input_[position_] == ']') {
            ++position_;
            return true;
        }
        while (true) {
            Json value;
            if (!parse_value(value)) {
                return false;
            }
            out.array.push_back(std::move(value));
            skip_space();
            if (position_ >= input_.size()) {
                return fail("unterminated array");
            }
            if (input_[position_] == ']') {
                ++position_;
                return true;
            }
            if (input_[position_] != ',') {
                return fail("expected ',' or ']'");
            }
            ++position_;
        }
    }

    bool parse_string(std::string& out) {
        skip_space();
        if (position_ >= input_.size() || input_[position_] != '"') {
            return fail("expected a string");
        }
        ++position_;
        out.clear();
        while (position_ < input_.size()) {
            const char ch = input_[position_++];
            if (ch == '"') {
                return true;
            }
            if (ch != '\\') {
                out.push_back(ch);
                continue;
            }
            if (position_ >= input_.size()) {
                return fail("unterminated escape");
            }
            const char escaped = input_[position_++];
            switch (escaped) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (position_ + 4 > input_.size()) {
                    return fail("short unicode escape");
                }
                std::uint32_t code = 0;
                for (int index = 0; index < 4; ++index) {
                    const char digit = input_[position_++];
                    code <<= 4;
                    if (digit >= '0' && digit <= '9') {
                        code |= static_cast<std::uint32_t>(digit - '0');
                    } else if (digit >= 'a' && digit <= 'f') {
                        code |= static_cast<std::uint32_t>(digit - 'a' + 10);
                    } else if (digit >= 'A' && digit <= 'F') {
                        code |= static_cast<std::uint32_t>(digit - 'A' + 10);
                    } else {
                        return fail("invalid unicode escape");
                    }
                }
                if (code < 0x80U) {
                    out.push_back(static_cast<char>(code));
                } else if (code < 0x800U) {
                    out.push_back(static_cast<char>(0xC0U | (code >> 6)));
                    out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
                } else {
                    out.push_back(static_cast<char>(0xE0U | (code >> 12)));
                    out.push_back(static_cast<char>(0x80U | ((code >> 6) & 0x3FU)));
                    out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
                }
                break;
            }
            default:
                return fail("unknown escape");
            }
        }
        return fail("unterminated string");
    }

    bool parse_number(Json& out) {
        const std::size_t start = position_;
        if (position_ < input_.size() && input_[position_] == '-') {
            ++position_;
        }
        bool has_digit = false;
        while (position_ < input_.size() && input_[position_] >= '0' &&
               input_[position_] <= '9') {
            has_digit = true;
            ++position_;
        }
        if (!has_digit) {
            return fail("invalid number");
        }
        bool real = false;
        if (position_ < input_.size() && input_[position_] == '.') {
            real = true;
            ++position_;
            bool fraction_digit = false;
            while (position_ < input_.size() && input_[position_] >= '0' &&
                   input_[position_] <= '9') {
                fraction_digit = true;
                ++position_;
            }
            if (!fraction_digit) {
                return fail("invalid number");
            }
        }
        if (position_ < input_.size() &&
            (input_[position_] == 'e' || input_[position_] == 'E')) {
            real = true;
            ++position_;
            if (position_ < input_.size() &&
                (input_[position_] == '+' || input_[position_] == '-')) {
                ++position_;
            }
            bool exponent_digit = false;
            while (position_ < input_.size() && input_[position_] >= '0' &&
                   input_[position_] <= '9') {
                exponent_digit = true;
                ++position_;
            }
            if (!exponent_digit) {
                return fail("invalid number");
            }
        }
        std::string raw(input_.substr(start, position_ - start));
        if (real) {
            out.type = Json::Type::Real;
            out.text = std::move(raw);
            return true;
        }
        const auto converted = std::from_chars(raw.data(), raw.data() + raw.size(),
                                               out.integer);
        if (converted.ec != std::errc() ||
            converted.ptr != raw.data() + raw.size()) {
            return fail("invalid integer");
        }
        out.type = Json::Type::Integer;
        return true;
    }

    std::string_view input_;
    std::size_t position_ = 0;
    std::string error_;
};

const Json* json_field(const Json& object, std::string_view key) {
    if (object.type != Json::Type::Object) {
        return nullptr;
    }
    const auto found = object.object.find(std::string(key));
    return found == object.object.end() ? nullptr : &found->second;
}

std::string join_field(std::string_view prefix, std::string_view key) {
    if (prefix.empty()) {
        return std::string(key);
    }
    return std::string(prefix) + "." + std::string(key);
}

std::string index_field(std::string_view prefix, std::size_t index) {
    return std::string(prefix) + "[" + std::to_string(index) + "]";
}

const char* json_type_name(Json::Type type) {
    switch (type) {
    case Json::Type::Null: return "null";
    case Json::Type::Bool: return "a boolean";
    case Json::Type::Integer: return "an integer";
    case Json::Type::Real: return "a number";
    case Json::Type::String: return "a string";
    case Json::Type::Array: return "an array";
    case Json::Type::Object: return "an object";
    }
    return "a value";
}

void report_unknown_fields(const Json& object,
                           std::initializer_list<std::string_view> allowed,
                           std::string_view prefix,
                           TargetCatalogDiagnostics& diagnostics) {
    for (const auto& [key, value] : object.object) {
        (void)value;
        const bool known =
            std::find(allowed.begin(), allowed.end(), key) != allowed.end();
        if (!known) {
            diagnostics.add_error(TargetCatalogCode::UnknownField,
                                  join_field(prefix, key),
                                  "unknown field \"" + key + "\"");
        }
    }
}

bool read_required_string(const Json& object, std::string_view key,
                          std::string& out, std::string_view prefix,
                          TargetCatalogDiagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField,
                              join_field(prefix, key),
                              "missing required field \"" + std::string(key) + "\"");
        return false;
    }
    if (item->type != Json::Type::String) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, join_field(prefix, key),
            std::string("must be a string, not ") + json_type_name(item->type));
        return false;
    }
    out = item->text;
    return true;
}

void optional_string(const Json& object, std::string_view key, std::string& out,
                     std::string_view prefix,
                     TargetCatalogDiagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        return;
    }
    if (item->type != Json::Type::String) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, join_field(prefix, key),
            std::string("must be a string, not ") + json_type_name(item->type));
        return;
    }
    out = item->text;
}

void optional_bool(const Json& object, std::string_view key, bool& out,
                   std::string_view prefix,
                   TargetCatalogDiagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        return;
    }
    if (item->type != Json::Type::Bool) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, join_field(prefix, key),
            std::string("must be a boolean, not ") + json_type_name(item->type));
        return;
    }
    out = item->boolean;
}

bool read_string_list(const Json& value, std::vector<std::string>& out,
                      const std::string& field,
                      TargetCatalogDiagnostics& diagnostics) {
    if (value.type != Json::Type::Array) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, field,
            std::string("must be an array of strings, not ") +
                json_type_name(value.type));
        return false;
    }
    bool ok = true;
    out.clear();
    for (std::size_t index = 0; index < value.array.size(); ++index) {
        const Json& item = value.array[index];
        const std::string item_field = index_field(field, index);
        if (item.type != Json::Type::String) {
            diagnostics.add_error(
                TargetCatalogCode::WrongType, item_field,
                std::string("must be a string, not ") +
                    json_type_name(item.type));
            ok = false;
            continue;
        }
        out.push_back(item.text);
    }
    return ok;
}

void optional_string_list(const Json& object, std::string_view key,
                          std::vector<std::string>& out, std::string_view prefix,
                          TargetCatalogDiagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        return;
    }
    read_string_list(*item, out, join_field(prefix, key), diagnostics);
}

// ---------------------------------------------------------------------------
// Catalog-relative asset paths
// ---------------------------------------------------------------------------

// Normalizes a catalog-relative path to the portable "/" form, or returns an
// empty string and reports why when it is absolute, escapes the catalog or has
// invalid characters. The raw spelling is only used in diagnostics.
std::string normalize_catalog_path(std::string_view raw, const std::string& field,
                                   TargetCatalogDiagnostics& diagnostics) {
    if (raw.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidPath, field,
                              "must not be empty");
        return {};
    }
    if (has_control_char(raw)) {
        diagnostics.add_error(TargetCatalogCode::InvalidPath, field,
                              "contains a control character");
        return {};
    }
    if (project::is_absolute_path(raw)) {
        diagnostics.add_error(TargetCatalogCode::AbsolutePath, field,
                              "must be relative to the catalog directory");
        return {};
    }
    std::vector<std::string> segments;
    std::string current;
    auto apply = [&segments, &current]() {
        if (current.empty() || current == ".") {
            current.clear();
            return;
        }
        if (current == "..") {
            if (!segments.empty() && segments.back() != "..") {
                segments.pop_back();
            } else {
                segments.push_back("..");
            }
        } else {
            segments.push_back(current);
        }
        current.clear();
    };
    for (char ch : raw) {
        if (ch == '\\') {
            ch = '/';
        }
        if (ch == '/') {
            apply();
        } else {
            current.push_back(ch);
        }
    }
    apply();
    std::string normalized;
    for (std::size_t index = 0; index < segments.size(); ++index) {
        if (index != 0) {
            normalized.push_back('/');
        }
        normalized += segments[index];
    }
    if (normalized.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidPath, field,
                              "must name a file, not the catalog directory");
        return {};
    }
    if (normalized == ".." ||
        (normalized.size() >= 3 && normalized.substr(0, 3) == "../")) {
        diagnostics.add_error(
            TargetCatalogCode::PathEscapesCatalog, field,
            "\"" + std::string(raw) +
                "\" escapes the catalog directory; assets must live under it");
        return {};
    }
    return normalized;
}

// Resolves a validated catalog-relative path under `directory` and checks it is
// a regular file. Returns the absolute portable path, or empty when missing.
std::string resolve_asset(const fs::path& directory, const std::string& relative) {
    std::error_code code;
    fs::path resolved = directory / fs::path(relative);
    resolved = resolved.lexically_normal();
    if (!fs::is_regular_file(resolved, code) || code) {
        return {};
    }
    return resolved.generic_string();
}

// ---------------------------------------------------------------------------
// Structural parsers
// ---------------------------------------------------------------------------

struct ParsedItem {
    TargetCatalogItem item;
    std::size_t group_index = 0;
    std::size_t item_index = 0;
};

void parse_unit(const Json& value, TargetCatalogUnit& unit,
                const std::string& field, const fs::path& directory,
                TargetCatalogDiagnostics& diagnostics) {
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, field,
            std::string("unit must be an object, not ") +
                json_type_name(value.type));
        return;
    }
    report_unknown_fields(
        value,
        {"path", "kind", "far_calls", "entry", "base", "compile_flags"}, field,
        diagnostics);
    std::string raw_path;
    if (read_required_string(value, "path", raw_path, field, diagnostics)) {
        const std::string normalized = normalize_catalog_path(
            raw_path, field + ".path", diagnostics);
        if (!normalized.empty()) {
            if (resolve_asset(directory, normalized).empty()) {
                diagnostics.add_error(
                    TargetCatalogCode::MissingAsset, field + ".path",
                    "catalog asset \"" + raw_path + "\" does not exist under " +
                        directory.generic_string());
            } else {
                unit.path = normalized;
            }
        }
    }
    const Json* kind = json_field(value, "kind");
    if (kind == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField, field + ".kind",
                              "missing required field \"kind\" (\"source\" or "
                              "\"object\")");
    } else if (kind->type != Json::Type::String) {
        diagnostics.add_error(TargetCatalogCode::WrongType, field + ".kind",
                              "\"kind\" must be \"source\" or \"object\"");
    } else if (kind->text == "source") {
        unit.kind = TargetCatalogUnitKind::Source;
    } else if (kind->text == "object") {
        unit.kind = TargetCatalogUnitKind::Object;
    } else {
        diagnostics.add_error(
            TargetCatalogCode::InvalidValue, field + ".kind",
            "unit kind \"" + kind->text + "\" is not \"source\" or \"object\"");
    }
    optional_bool(value, "far_calls", unit.far_calls, field, diagnostics);
    optional_string(value, "entry", unit.entry, field, diagnostics);
    optional_string(value, "base", unit.base, field, diagnostics);
    if (!unit.entry.empty() && !valid_entry_symbol(unit.entry)) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".entry",
                              "entry must be a symbol name without whitespace or "
                              "control characters");
    }
    if (!unit.base.empty()) {
        std::uint64_t address = 0;
        if (!parse_address(unit.base, address)) {
            diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".base",
                                  "base \"" + unit.base +
                                      "\" is not a decimal or 0x hexadecimal "
                                      "address");
        }
    }
    if (const Json* flags = json_field(value, "compile_flags")) {
        read_string_list(*flags, unit.compile_flags, field + ".compile_flags",
                         diagnostics);
        for (std::size_t index = 0; index < unit.compile_flags.size(); ++index) {
            const std::string& flag = unit.compile_flags[index];
            if (flag.empty() || has_control_char(flag)) {
                diagnostics.add_error(
                    TargetCatalogCode::InvalidValue,
                    index_field(field + ".compile_flags", index),
                    "a compile flag must be a non-empty argv element without "
                    "control characters");
            }
        }
    }
}

void parse_item(const Json& value, TargetCatalogItem& item,
                const std::string& field, const fs::path& directory,
                TargetCatalogDiagnostics& diagnostics) {
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, field,
            std::string("item must be an object, not ") +
                json_type_name(value.type));
        return;
    }
    report_unknown_fields(value,
                          {"id", "label", "description", "default", "fallback",
                           "units", "far_calls", "entry", "base", "requires",
                           "conflicts"},
                          field, diagnostics);
    read_required_string(value, "id", item.id, field, diagnostics);
    if (!item.id.empty() && !is_identifier_text(item.id)) {
        diagnostics.add_error(
            TargetCatalogCode::InvalidValue, field + ".id",
            "item id \"" + item.id +
                "\" may contain only letters, digits, '_', '-' and '.'");
    }
    read_required_string(value, "label", item.label, field, diagnostics);
    optional_string(value, "description", item.description, field, diagnostics);
    optional_bool(value, "default", item.is_default, field, diagnostics);
    optional_string(value, "fallback", item.fallback, field, diagnostics);
    optional_bool(value, "far_calls", item.far_calls, field, diagnostics);
    optional_string(value, "entry", item.entry, field, diagnostics);
    optional_string(value, "base", item.base, field, diagnostics);
    optional_string_list(value, "requires", item.requires_items, field, diagnostics);
    optional_string_list(value, "conflicts", item.conflicts, field, diagnostics);

    if (item.label.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".label",
                              "must not be empty");
    }
    if (!item.entry.empty() && !valid_entry_symbol(item.entry)) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".entry",
                              "entry must be a symbol name without whitespace or "
                              "control characters");
    }
    if (!item.base.empty()) {
        std::uint64_t address = 0;
        if (!parse_address(item.base, address)) {
            diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".base",
                                  "base \"" + item.base +
                                      "\" is not a decimal or 0x hexadecimal "
                                      "address");
        }
    }

    const Json* units = json_field(value, "units");
    if (units == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField, field + ".units",
                              "missing required field \"units\"");
    } else if (units->type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType, field + ".units",
                              "\"units\" must be an array");
    } else if (units->array.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".units",
                              "an item must name at least one unit");
    } else {
        std::set<std::string> seen_paths;
        for (std::size_t index = 0; index < units->array.size(); ++index) {
            TargetCatalogUnit unit;
            const std::string unit_field = index_field(field + ".units", index);
            parse_unit(units->array[index], unit, unit_field, directory,
                       diagnostics);
            if (!unit.path.empty() && !seen_paths.insert(unit.path).second) {
                diagnostics.add_error(
                    TargetCatalogCode::DuplicateUnit, unit_field + ".path",
                    "duplicate unit \"" + unit.path + "\" in this item");
            }
            item.units.push_back(std::move(unit));
        }
    }
}

void parse_group(const Json& value, TargetCatalogGroup& group,
                 const std::string& field, const fs::path& directory,
                 TargetCatalogDiagnostics& diagnostics) {
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, field,
            std::string("group must be an object, not ") +
                json_type_name(value.type));
        return;
    }
    report_unknown_fields(value,
                          {"id", "label", "section", "selection", "required",
                           "allow_none", "items"},
                          field, diagnostics);
    read_required_string(value, "id", group.id, field, diagnostics);
    if (!group.id.empty() && !is_identifier_text(group.id)) {
        diagnostics.add_error(
            TargetCatalogCode::InvalidValue, field + ".id",
            "group id \"" + group.id +
                "\" may contain only letters, digits, '_', '-' and '.'");
    }
    read_required_string(value, "label", group.label, field, diagnostics);
    if (group.label.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".label",
                              "must not be empty");
    }
    read_required_string(value, "section", group.section, field, diagnostics);
    if (!group.section.empty() && group.section != "libraries" &&
        group.section != "boot") {
        diagnostics.add_error(
            TargetCatalogCode::InvalidValue, field + ".section",
            "section \"" + group.section +
                "\" is not supported; use \"libraries\" or \"boot\"");
    }
    const Json* selection = json_field(value, "selection");
    if (selection == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField,
                              field + ".selection",
                              "missing required field \"selection\" (\"one\" or "
                              "\"many\")");
    } else if (selection->type != Json::Type::String) {
        diagnostics.add_error(TargetCatalogCode::WrongType, field + ".selection",
                              "\"selection\" must be \"one\" or \"many\"");
    } else if (selection->text == "one") {
        group.selection = TargetCatalogSelection::One;
    } else if (selection->text == "many") {
        group.selection = TargetCatalogSelection::Many;
    } else {
        diagnostics.add_error(
            TargetCatalogCode::InvalidValue, field + ".selection",
            "selection \"" + selection->text +
                "\" is not supported; use \"one\" or \"many\"");
    }
    optional_bool(value, "required", group.required, field, diagnostics);
    optional_bool(value, "allow_none", group.allow_none, field, diagnostics);
    if (group.selection == TargetCatalogSelection::One && group.required &&
        group.allow_none) {
        diagnostics.add_error(
            TargetCatalogCode::Conflict, field,
            "a one-of group cannot be both required and allow_none");
    }
    if (group.selection == TargetCatalogSelection::Many && group.allow_none) {
        diagnostics.add_error(
            TargetCatalogCode::InvalidValue, field + ".allow_none",
            "allow_none applies to one-of groups; a many group may already be "
            "empty");
    }

    const Json* items = json_field(value, "items");
    if (items == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField, field + ".items",
                              "missing required field \"items\"");
    } else if (items->type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType, field + ".items",
                              "\"items\" must be an array");
    } else if (items->array.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, field + ".items",
                              "a group must offer at least one item");
    } else {
        std::size_t default_count = 0;
        for (std::size_t index = 0; index < items->array.size(); ++index) {
            TargetCatalogItem item;
            parse_item(items->array[index], item,
                       index_field(field + ".items", index), directory,
                       diagnostics);
            if (item.is_default) {
                ++default_count;
            }
            group.items.push_back(std::move(item));
        }
        if (group.selection == TargetCatalogSelection::One && default_count > 1) {
            diagnostics.add_error(
                TargetCatalogCode::InvalidValue, field + ".items",
                "a one-of group may mark at most one item as default (found " +
                    std::to_string(default_count) + ")");
        }
    }
}

void parse_regions(const Json& memory, TargetCatalog& catalog,
                   const fs::path& directory,
                   TargetCatalogDiagnostics& diagnostics) {
    (void)directory;
    if (memory.type != Json::Type::Object) {
        diagnostics.add_error(
            TargetCatalogCode::WrongType, "memory",
            std::string("memory must be an object, not ") +
                json_type_name(memory.type));
        return;
    }
    report_unknown_fields(memory, {"regions"}, "memory", diagnostics);
    const Json* regions = json_field(memory, "regions");
    if (regions == nullptr) {
        return;
    }
    if (regions->type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType, "memory.regions",
                              "\"regions\" must be an array");
        return;
    }
    const unsigned bits = target_address_bits(catalog.target);
    const std::uint64_t limit = bits == 0 ? 0 : (std::uint64_t{1} << bits);
    std::set<std::string> ids;
    for (std::size_t index = 0; index < regions->array.size(); ++index) {
        const Json& value = regions->array[index];
        const std::string field = index_field("memory.regions", index);
        if (value.type != Json::Type::Object) {
            diagnostics.add_error(
                TargetCatalogCode::WrongType, field,
                std::string("memory region must be an object, not ") +
                    json_type_name(value.type));
            continue;
        }
        report_unknown_fields(value, {"id", "label", "start", "size", "kind"},
                              field, diagnostics);
        TargetMemoryRegion region;
        read_required_string(value, "id", region.id, field, diagnostics);
        read_required_string(value, "label", region.label, field, diagnostics);
        std::string start_text;
        std::string size_text;
        std::string kind_text;
        read_required_string(value, "start", start_text, field, diagnostics);
        read_required_string(value, "size", size_text, field, diagnostics);
        read_required_string(value, "kind", kind_text, field, diagnostics);
        if (!region.id.empty() && !is_identifier_text(region.id)) {
            diagnostics.add_error(
                TargetCatalogCode::InvalidValue, field + ".id",
                "region id \"" + region.id +
                    "\" may contain only letters, digits, '_', '-' and '.'");
        } else if (!region.id.empty() && !ids.insert(region.id).second) {
            diagnostics.add_error(TargetCatalogCode::DuplicateRegion,
                                  field + ".id",
                                  "duplicate memory region id \"" + region.id +
                                      "\"");
        }
        if (region.label.empty()) {
            diagnostics.add_error(TargetCatalogCode::InvalidValue,
                                  field + ".label", "must not be empty");
        }
        bool range_ok = true;
        if (!start_text.empty() && !parse_hex_u64(start_text, region.start)) {
            diagnostics.add_error(
                TargetCatalogCode::InvalidRange, field + ".start",
                "start \"" + start_text +
                    "\" is not a 0x-prefixed hexadecimal address");
            range_ok = false;
        }
        if (!size_text.empty() && !parse_hex_u64(size_text, region.size)) {
            diagnostics.add_error(
                TargetCatalogCode::InvalidRange, field + ".size",
                "size \"" + size_text +
                    "\" is not a 0x-prefixed hexadecimal size");
            range_ok = false;
        }
        if (range_ok) {
            if (region.size == 0) {
                diagnostics.add_error(TargetCatalogCode::InvalidRange,
                                      field + ".size",
                                      "a memory region must have a non-zero size");
                range_ok = false;
            } else if (limit != 0 &&
                       (region.start >= limit || region.size > limit - region.start)) {
                diagnostics.add_error(
                    TargetCatalogCode::InvalidRange, field,
                    "region \"" + region.id + "\" [" + start_text + ", +" +
                        size_text + ") exceeds the " +
                        std::to_string(bits) + "-bit " + catalog.target +
                        " address space");
                range_ok = false;
            }
        }
        if (!kind_text.empty()) {
            if (kind_text == "kernel") {
                region.kind = TargetMemoryRegionKind::Kernel;
            } else if (kind_text == "user") {
                region.kind = TargetMemoryRegionKind::User;
            } else if (kind_text == "ram") {
                region.kind = TargetMemoryRegionKind::Ram;
            } else if (kind_text == "device") {
                region.kind = TargetMemoryRegionKind::Device;
            } else if (kind_text == "framebuffer") {
                region.kind = TargetMemoryRegionKind::Framebuffer;
            } else if (kind_text == "reserved") {
                region.kind = TargetMemoryRegionKind::Reserved;
            } else if (kind_text == "unmapped") {
                region.kind = TargetMemoryRegionKind::Unmapped;
            } else {
                diagnostics.add_error(
                    TargetCatalogCode::InvalidValue, field + ".kind",
                    "region kind \"" + kind_text +
                        "\" is not one of kernel, user, ram, device, "
                        "framebuffer, reserved, unmapped");
            }
        }
        if (range_ok) {
            for (std::size_t previous = 0;
                 previous < catalog.memory_regions.size(); ++previous) {
                const TargetMemoryRegion& other = catalog.memory_regions[previous];
                if (other.kind != region.kind) {
                    continue;
                }
                if (region.start < other.end() && other.start < region.end()) {
                    diagnostics.add_error(
                        TargetCatalogCode::Overlap, field,
                        "region \"" + region.id + "\" overlaps \"" + other.id +
                            "\" in the same address space");
                    break;
                }
            }
        }
        catalog.memory_regions.push_back(std::move(region));
    }
}

void parse_examples(const Json& examples, TargetCatalog& catalog,
                    const fs::path& directory,
                    TargetCatalogDiagnostics& diagnostics) {
    if (examples.type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType, "examples",
                              "\"examples\" must be an array");
        return;
    }
    std::set<std::string> seen_paths;
    for (std::size_t index = 0; index < examples.array.size(); ++index) {
        const Json& value = examples.array[index];
        const std::string field = index_field("examples", index);
        if (value.type != Json::Type::Object) {
            diagnostics.add_error(
                TargetCatalogCode::WrongType, field,
                std::string("example must be an object, not ") +
                    json_type_name(value.type));
            continue;
        }
        report_unknown_fields(
            value, {"label", "path", "description"}, field, diagnostics);
        TargetCatalogExample example;
        read_required_string(value, "label", example.label, field, diagnostics);
        optional_string(value, "description", example.description, field,
                        diagnostics);
        std::string raw_path;
        if (!read_required_string(value, "path", raw_path, field, diagnostics)) {
            continue;
        }
        if (example.label.empty()) {
            diagnostics.add_error(TargetCatalogCode::InvalidValue,
                                  field + ".label", "must not be empty");
        }
        const std::string normalized =
            normalize_catalog_path(raw_path, field + ".path", diagnostics);
        if (normalized.empty()) {
            continue;
        }
        if (!seen_paths.insert(normalized).second) {
            diagnostics.add_error(TargetCatalogCode::DuplicateExample,
                                  field + ".path",
                                  "duplicate example path \"" + normalized + "\"");
            continue;
        }
        if (resolve_asset(directory, normalized).empty()) {
            // Examples are advisory: an absent example is omitted from the
            // clickable list with a warning rather than disabling the catalog.
            diagnostics.add_warning(
                TargetCatalogCode::ExampleMissing, field + ".path",
                "example \"" + raw_path + "\" does not exist under " +
                    directory.generic_string() + "; omitted");
            continue;
        }
        example.path = normalized;
        catalog.examples.push_back(std::move(example));
    }
}

// ---------------------------------------------------------------------------
// Cross-reference validation
// ---------------------------------------------------------------------------

void validate_references(const TargetCatalog& catalog,
                         const std::vector<ParsedItem>& items,
                         TargetCatalogDiagnostics& diagnostics) {
    std::map<std::string, const ParsedItem*> by_id;
    for (const ParsedItem& parsed : items) {
        if (!parsed.item.id.empty()) {
            by_id.emplace(parsed.item.id, &parsed);
        }
    }
    const auto items_field = [&catalog](std::size_t group_index,
                                        std::size_t item_index) {
        return index_field(index_field("groups", group_index) + ".items",
                           item_index);
    };

    for (const ParsedItem& parsed : items) {
        const TargetCatalogItem& item = parsed.item;
        const TargetCatalogGroup& group =
            catalog.groups[parsed.group_index];
        const std::string field = items_field(parsed.group_index, parsed.item_index);

        // Fallback: another item of the same one-of group. The fallback chain
        // must not loop.
        if (!item.fallback.empty()) {
            if (group.selection != TargetCatalogSelection::One) {
                diagnostics.add_error(
                    TargetCatalogCode::InvalidValue, field + ".fallback",
                    "fallback applies to a one-of group item only");
            } else if (item.fallback == item.id) {
                diagnostics.add_error(TargetCatalogCode::InvalidValue,
                                      field + ".fallback",
                                      "an item cannot be its own fallback");
            } else {
                const TargetCatalogItem* target = group.find_item(item.fallback);
                if (target == nullptr) {
                    diagnostics.add_error(
                        TargetCatalogCode::UnknownReference, field + ".fallback",
                        "fallback \"" + item.fallback +
                            "\" is not an item of group \"" + group.id + "\"");
                } else {
                    std::set<std::string> visited;
                    const std::string* next = &item.fallback;
                    while (next != nullptr && !next->empty()) {
                        if (!visited.insert(*next).second) {
                            diagnostics.add_error(
                                TargetCatalogCode::Cycle, field + ".fallback",
                                "fallback chain of \"" + item.id + "\" loops");
                            break;
                        }
                        const auto found = by_id.find(*next);
                        next = found == by_id.end() ? nullptr
                                                    : &found->second->item.fallback;
                    }
                }
            }
        }

        const auto check_reference_list = [&](const std::vector<std::string>& ids,
                                              std::string_view key) {
            std::set<std::string> seen;
            for (std::size_t index = 0; index < ids.size(); ++index) {
                const std::string& reference = ids[index];
                const std::string ref_field = index_field(field + "." +
                                                              std::string(key),
                                                          index);
                if (reference == item.id) {
                    diagnostics.add_error(TargetCatalogCode::InvalidValue,
                                          ref_field,
                                          "an item cannot reference itself");
                    continue;
                }
                if (!seen.insert(reference).second) {
                    diagnostics.add_error(TargetCatalogCode::InvalidValue,
                                          ref_field,
                                          "duplicate reference \"" + reference +
                                              "\"");
                    continue;
                }
                if (by_id.find(reference) == by_id.end()) {
                    diagnostics.add_error(
                        TargetCatalogCode::UnknownReference, ref_field,
                        "unknown item \"" + reference + "\"");
                }
            }
        };
        check_reference_list(item.requires_items, "requires");
        check_reference_list(item.conflicts, "conflicts");

        for (const std::string& required : item.requires_items) {
            if (std::find(item.conflicts.begin(), item.conflicts.end(),
                          required) != item.conflicts.end()) {
                diagnostics.add_error(
                    TargetCatalogCode::Conflict, field,
                    "item \"" + item.id + "\" both requires and conflicts with "
                    "\"" + required + "\"");
            }
        }
    }

    // requires graph: a cycle is a catalog error (no selection can satisfy it
    // by choosing items in order). Three-colour DFS over item ids.
    std::map<std::string, int> colour;
    bool cycle_reported = false;
    const auto visit = [&](const auto& self, const ParsedItem& parsed) -> void {
        const std::string& id = parsed.item.id;
        colour[id] = 1;
        for (const std::string& required : parsed.item.requires_items) {
            const auto found = by_id.find(required);
            if (found == by_id.end()) {
                continue;
            }
            const int state = colour[required];
            if (state == 1) {
                if (!cycle_reported) {
                    const std::string field =
                        items_field(parsed.group_index, parsed.item_index) +
                        ".requires";
                    diagnostics.add_error(
                        TargetCatalogCode::Cycle, field,
                        "requires chain of \"" + id + "\" loops through \"" +
                            required + "\"");
                    cycle_reported = true;
                }
            } else if (state == 0) {
                self(self, *found->second);
            }
        }
        colour[id] = 2;
    };
    for (const ParsedItem& parsed : items) {
        if (colour[parsed.item.id] == 0) {
            visit(visit, parsed);
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public: diagnostics, lookup and paths
// ---------------------------------------------------------------------------

std::string_view target_catalog_code_name(TargetCatalogCode code) {
    switch (code) {
    case TargetCatalogCode::JsonInvalid: return "json_invalid";
    case TargetCatalogCode::RootNotObject: return "root_not_object";
    case TargetCatalogCode::MissingField: return "missing_field";
    case TargetCatalogCode::WrongType: return "wrong_type";
    case TargetCatalogCode::UnknownField: return "unknown_field";
    case TargetCatalogCode::UnsupportedFormat: return "unsupported_format";
    case TargetCatalogCode::UnsupportedVersion: return "unsupported_version";
    case TargetCatalogCode::InvalidTarget: return "invalid_target";
    case TargetCatalogCode::InvalidValue: return "invalid_value";
    case TargetCatalogCode::InvalidPath: return "invalid_path";
    case TargetCatalogCode::AbsolutePath: return "absolute_path";
    case TargetCatalogCode::PathEscapesCatalog: return "path_escapes_catalog";
    case TargetCatalogCode::DuplicateGroup: return "duplicate_group";
    case TargetCatalogCode::DuplicateItem: return "duplicate_item";
    case TargetCatalogCode::DuplicateUnit: return "duplicate_unit";
    case TargetCatalogCode::DuplicateRegion: return "duplicate_region";
    case TargetCatalogCode::DuplicateExample: return "duplicate_example";
    case TargetCatalogCode::UnknownReference: return "unknown_reference";
    case TargetCatalogCode::Conflict: return "conflict";
    case TargetCatalogCode::Cycle: return "cycle";
    case TargetCatalogCode::MissingAsset: return "missing_asset";
    case TargetCatalogCode::InvalidRange: return "invalid_range";
    case TargetCatalogCode::Overlap: return "overlap";
    case TargetCatalogCode::UnreadableFile: return "unreadable_file";
    case TargetCatalogCode::TargetMismatch: return "target_mismatch";
    case TargetCatalogCode::UnsupportedOptimization:
        return "unsupported_optimization";
    case TargetCatalogCode::ExampleMissing: return "example_missing";
    }
    return "unknown";
}

std::string format_catalog_diagnostic(const TargetCatalogDiagnostic& diagnostic,
                                      std::string_view catalog_path) {
    std::string out;
    if (!catalog_path.empty()) {
        out += std::string(catalog_path) + ": ";
    }
    if (!diagnostic.field.empty()) {
        out += diagnostic.field + ": ";
    }
    out += diagnostic.message;
    return out;
}

void TargetCatalogDiagnostics::add_error(TargetCatalogCode code, std::string field,
                                         std::string message) {
    items.push_back(TargetCatalogDiagnostic{TargetCatalogSeverity::Error, code,
                                            std::move(field), std::move(message)});
}

void TargetCatalogDiagnostics::add_warning(TargetCatalogCode code,
                                           std::string field,
                                           std::string message) {
    items.push_back(TargetCatalogDiagnostic{TargetCatalogSeverity::Warning, code,
                                            std::move(field), std::move(message)});
}

bool TargetCatalogDiagnostics::has_errors() const {
    return std::any_of(items.begin(), items.end(),
                       [](const TargetCatalogDiagnostic& item) {
                           return item.severity == TargetCatalogSeverity::Error;
                       });
}

bool TargetCatalogDiagnostics::contains(TargetCatalogCode code) const {
    return std::any_of(items.begin(), items.end(),
                       [code](const TargetCatalogDiagnostic& item) {
                           return item.code == code;
                       });
}

std::size_t TargetCatalogDiagnostics::error_count() const {
    return static_cast<std::size_t>(std::count_if(
        items.begin(), items.end(), [](const TargetCatalogDiagnostic& item) {
            return item.severity == TargetCatalogSeverity::Error;
        }));
}

std::size_t TargetCatalogDiagnostics::warning_count() const {
    return static_cast<std::size_t>(std::count_if(
        items.begin(), items.end(), [](const TargetCatalogDiagnostic& item) {
            return item.severity == TargetCatalogSeverity::Warning;
        }));
}

unsigned target_address_bits(std::string_view target_id) {
    if (target_id == "kr216") {
        return 16;
    }
    if (target_id == "kr32" || target_id == "kr232") {
        return 32;
    }
    return 0;
}

const TargetCatalogItem* TargetCatalogGroup::find_item(
    std::string_view item_id) const {
    for (const TargetCatalogItem& item : items) {
        if (item.id == item_id) {
            return &item;
        }
    }
    return nullptr;
}

const TargetCatalogItem* TargetCatalogGroup::default_item() const {
    for (const TargetCatalogItem& item : items) {
        if (item.is_default) {
            return &item;
        }
    }
    return nullptr;
}

std::vector<const TargetCatalogItem*> TargetCatalogGroup::default_items() const {
    std::vector<const TargetCatalogItem*> defaults;
    for (const TargetCatalogItem& item : items) {
        if (item.is_default) {
            defaults.push_back(&item);
        }
    }
    return defaults;
}

const TargetCatalogGroup* TargetCatalog::find_group(
    std::string_view group_id) const {
    for (const TargetCatalogGroup& group : groups) {
        if (group.id == group_id) {
            return &group;
        }
    }
    return nullptr;
}

const TargetCatalogItem* TargetCatalog::find_item(
    std::string_view item_id) const {
    for (const TargetCatalogGroup& group : groups) {
        for (const TargetCatalogItem& item : group.items) {
            if (item.id == item_id) {
                return &item;
            }
        }
    }
    return nullptr;
}

const TargetCatalogItem* TargetCatalog::find_item(
    std::string_view group_id, std::string_view item_id) const {
    const TargetCatalogGroup* group = find_group(group_id);
    return group == nullptr ? nullptr : group->find_item(item_id);
}

bool TargetCatalog::supports_optimization(std::string_view level) const {
    return std::find(optimization_levels.begin(), optimization_levels.end(),
                     level) != optimization_levels.end();
}

bool TargetCatalog::supports_source_extension(std::string_view path) const {
    const std::size_t separator = path.find_last_of("/\\");
    const std::string_view name =
        separator == std::string_view::npos ? path : path.substr(separator + 1);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const std::string_view extension = name.substr(dot);
    for (const std::string& candidate : source_extensions) {
        if (candidate.size() != extension.size()) {
            continue;
        }
        bool equal = true;
        for (std::size_t index = 0; index < candidate.size(); ++index) {
            char left = candidate[index];
            char right = extension[index];
            if (left >= 'A' && left <= 'Z') {
                left = static_cast<char>(left - 'A' + 'a');
            }
            if (right >= 'A' && right <= 'Z') {
                right = static_cast<char>(right - 'A' + 'a');
            }
            if (left != right) {
                equal = false;
                break;
            }
        }
        if (equal) {
            return true;
        }
    }
    return false;
}

bool TargetCatalog::has_group(std::string_view group_id) const {
    return find_group(group_id) != nullptr;
}

bool TargetCatalog::has_boot_groups() const {
    return std::any_of(groups.begin(), groups.end(),
                       [](const TargetCatalogGroup& group) {
                           return group.section == "boot";
                       });
}

std::string TargetCatalog::asset_path(std::string_view relative) const {
    if (directory.empty()) {
        return std::string(relative);
    }
    fs::path base{std::string(directory)};
    if (!relative.empty()) {
        base /= fs::path(std::string(relative));
    }
    return base.lexically_normal().generic_string();
}

std::string target_catalog_directory_from_prefix(std::string_view prefix,
                                                 std::string_view target_id) {
    if (prefix.empty() || !project::is_target_id(target_id)) {
        return {};
    }
    return (fs::path(std::string(prefix)) / "share" / "krc" / "targets" /
            fs::path(std::string(target_id)))
        .lexically_normal()
        .generic_string();
}

std::string target_catalog_path_from_prefix(std::string_view prefix,
                                            std::string_view target_id) {
    const std::string directory =
        target_catalog_directory_from_prefix(prefix, target_id);
    if (directory.empty()) {
        return {};
    }
    return (fs::path(directory) / "catalog.json").generic_string();
}

std::string target_catalog_path_from_sysroot(std::string_view sysroot,
                                             std::string_view target_id) {
    if (sysroot.empty() || !project::is_target_id(target_id)) {
        return {};
    }
    return (fs::path(std::string(sysroot)) / ".." / "targets" /
            fs::path(std::string(target_id)) / "catalog.json")
        .lexically_normal()
        .generic_string();
}

// ---------------------------------------------------------------------------
// Public: catalog parsing and loading
// ---------------------------------------------------------------------------

bool target_catalog_from_json(std::string_view json,
                              std::string_view catalog_path,
                              TargetCatalog& catalog,
                              TargetCatalogDiagnostics& diagnostics) {
    std::error_code code;
    fs::path absolute{catalog_path.empty() ? std::string("catalog.json")
                                            : std::string(catalog_path)};
    if (catalog_path.empty()) {
        absolute = fs::absolute(absolute, code);
        if (code) {
            absolute = fs::path("catalog.json");
        }
    } else {
        absolute = fs::absolute(absolute, code);
        if (code) {
            absolute = fs::path(std::string(catalog_path));
        }
    }
    absolute = absolute.lexically_normal();
    const std::string file = absolute.generic_string();
    const fs::path directory =
        absolute.has_parent_path() ? absolute.parent_path() : fs::path(".");

    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error)) {
        diagnostics.add_error(TargetCatalogCode::JsonInvalid, "",
                              "invalid JSON: " + error);
        return false;
    }
    if (root.type != Json::Type::Object) {
        diagnostics.add_error(
            TargetCatalogCode::RootNotObject, "",
            std::string("the catalog document must be a JSON object, not ") +
                json_type_name(root.type));
        return false;
    }
    report_unknown_fields(
        root,
        {"format", "version", "target", "display_name", "project_extension",
         "optimization_levels", "default_optimization", "supports_listings",
         "source_extensions", "memory", "groups", "examples"},
        "", diagnostics);

    TargetCatalog parsed;
    parsed.file = file;
    parsed.directory = directory.generic_string();

    std::string format;
    const Json* format_json = json_field(root, "format");
    if (format_json == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField, "format",
                              "missing required field \"format\"");
    } else if (format_json->type != Json::Type::String) {
        diagnostics.add_error(TargetCatalogCode::WrongType, "format",
                              "\"format\" must be the string "
                              "\"krdbg-target-catalog\"");
    } else {
        format = format_json->text;
        if (format != "krdbg-target-catalog") {
            diagnostics.add_error(
                TargetCatalogCode::UnsupportedFormat, "format",
                "catalog format \"" + format +
                    "\" is not supported; expected \"krdbg-target-catalog\"");
        }
    }

    const Json* version = json_field(root, "version");
    if (version == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField, "version",
                              "missing required field \"version\"");
    } else if (version->type != Json::Type::Integer) {
        diagnostics.add_error(TargetCatalogCode::WrongType, "version",
                              "\"version\" must be an integer");
    } else if (version->integer != 1) {
        diagnostics.add_error(
            TargetCatalogCode::UnsupportedVersion, "version",
            "catalog version " + std::to_string(version->integer) +
                " is not supported; this host reads version 1");
    }

    read_required_string(root, "target", parsed.target, "", diagnostics);
    bool target_known = false;
    if (!parsed.target.empty()) {
        target_known = project::is_target_id(parsed.target);
        if (!target_known) {
            diagnostics.add_error(
                TargetCatalogCode::InvalidTarget, "target",
                "unknown target \"" + parsed.target +
                    "\"; a catalog target must be " + project::target_ids_text());
        }
    }
    const bool has_display_name = read_required_string(
        root, "display_name", parsed.display_name, "", diagnostics);
    if (has_display_name && parsed.display_name.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue, "display_name",
                              "must not be empty");
    }
    read_required_string(root, "project_extension", parsed.project_extension, "",
                         diagnostics);
    if (target_known && !parsed.project_extension.empty()) {
        const std::string expected =
            std::string(project::project_extension_for(parsed.target));
        if (parsed.project_extension != expected) {
            diagnostics.add_error(
                TargetCatalogCode::TargetMismatch, "project_extension",
                "project_extension \"" + parsed.project_extension +
                    "\" does not match target \"" + parsed.target +
                    "\" (expected \"" + expected + "\")");
        }
    }
    optional_bool(root, "supports_listings", parsed.supports_listings, "",
                  diagnostics);

    const Json* levels = json_field(root, "optimization_levels");
    if (levels == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField,
                              "optimization_levels",
                              "missing required field \"optimization_levels\"");
    } else if (levels->type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType,
                              "optimization_levels",
                              "\"optimization_levels\" must be an array of "
                              "optimization flags");
    } else if (levels->array.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue,
                              "optimization_levels",
                              "a catalog must offer at least one optimization "
                              "level");
    } else {
        std::set<std::string> seen;
        for (std::size_t index = 0; index < levels->array.size(); ++index) {
            const Json& item = levels->array[index];
            const std::string field = index_field("optimization_levels", index);
            if (item.type != Json::Type::String) {
                diagnostics.add_error(
                    TargetCatalogCode::WrongType, field,
                    std::string("must be a string, not ") +
                        json_type_name(item.type));
                continue;
            }
            if (!project::is_optimization_level(item.text)) {
                diagnostics.add_error(
                    TargetCatalogCode::UnsupportedOptimization, field,
                    "optimization \"" + item.text +
                        "\" is not supported; expected -O0, -O1, -O2 or -Os");
            }
            if (!seen.insert(item.text).second) {
                diagnostics.add_error(TargetCatalogCode::InvalidValue, field,
                                      "duplicate optimization \"" + item.text +
                                          "\"");
                continue;
            }
            parsed.optimization_levels.push_back(item.text);
        }
    }
    read_required_string(root, "default_optimization",
                         parsed.default_optimization, "", diagnostics);
    if (!parsed.default_optimization.empty() && !parsed.optimization_levels.empty() &&
        std::find(parsed.optimization_levels.begin(),
                  parsed.optimization_levels.end(),
                  parsed.default_optimization) ==
            parsed.optimization_levels.end()) {
        diagnostics.add_error(
            TargetCatalogCode::UnsupportedOptimization, "default_optimization",
            "default_optimization \"" + parsed.default_optimization +
                "\" is not one of the catalog's optimization_levels");
    }

    const Json* extensions = json_field(root, "source_extensions");
    if (extensions == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField,
                              "source_extensions",
                              "missing required field \"source_extensions\"");
    } else if (extensions->type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType, "source_extensions",
                              "\"source_extensions\" must be an array of "
                              "extensions");
    } else if (extensions->array.empty()) {
        diagnostics.add_error(TargetCatalogCode::InvalidValue,
                              "source_extensions",
                              "a catalog must offer at least one source "
                              "extension");
    } else {
        std::set<std::string> seen;
        for (std::size_t index = 0; index < extensions->array.size(); ++index) {
            const Json& item = extensions->array[index];
            const std::string field = index_field("source_extensions", index);
            if (item.type != Json::Type::String) {
                diagnostics.add_error(
                    TargetCatalogCode::WrongType, field,
                    std::string("must be a string, not ") +
                        json_type_name(item.type));
                continue;
            }
            if (item.text.size() < 2 || item.text[0] != '.' ||
                item.text.find_first_of(" \\/\t\r\n") != std::string::npos) {
                diagnostics.add_error(
                    TargetCatalogCode::InvalidValue, field,
                    "source extension \"" + item.text +
                        "\" must start with '.' and contain no whitespace or "
                        "path separators");
                continue;
            }
            if (!seen.insert(item.text).second) {
                diagnostics.add_error(TargetCatalogCode::InvalidValue, field,
                                      "duplicate source extension \"" +
                                          item.text + "\"");
                continue;
            }
            parsed.source_extensions.push_back(item.text);
        }
    }

    if (const Json* memory = json_field(root, "memory")) {
        parse_regions(*memory, parsed, directory, diagnostics);
    }

    std::vector<ParsedItem> items;
    const Json* groups = json_field(root, "groups");
    if (groups == nullptr) {
        diagnostics.add_error(TargetCatalogCode::MissingField, "groups",
                              "missing required field \"groups\"");
    } else if (groups->type != Json::Type::Array) {
        diagnostics.add_error(TargetCatalogCode::WrongType, "groups",
                              "\"groups\" must be an array");
    } else {
        std::set<std::string> group_ids;
        std::map<std::string, std::string> item_owner;
        for (std::size_t index = 0; index < groups->array.size(); ++index) {
            TargetCatalogGroup group;
            const std::string field = index_field("groups", index);
            parse_group(groups->array[index], group, field, directory,
                        diagnostics);
            if (!group.id.empty() && !group_ids.insert(group.id).second) {
                diagnostics.add_error(TargetCatalogCode::DuplicateGroup,
                                      field + ".id",
                                      "duplicate group id \"" + group.id + "\"");
            }
            for (std::size_t item_index = 0; item_index < group.items.size();
                 ++item_index) {
                const std::string& item_id = group.items[item_index].id;
                if (item_id.empty()) {
                    continue;
                }
                const auto inserted =
                    item_owner.emplace(item_id, group.id);
                if (!inserted.second) {
                    diagnostics.add_error(
                        TargetCatalogCode::DuplicateItem,
                        index_field(field + ".items", item_index) + ".id",
                        "item id \"" + item_id +
                            "\" is already used by group \"" +
                            inserted.first->second +
                            "\"; item ids must be unique across the catalog");
                }
            }
            for (std::size_t item_index = 0; item_index < group.items.size();
                 ++item_index) {
                ParsedItem entry;
                entry.group_index = index;
                entry.item_index = item_index;
                entry.item = group.items[item_index];
                items.push_back(std::move(entry));
            }
            parsed.groups.push_back(std::move(group));
        }
        validate_references(parsed, items, diagnostics);
    }

    if (const Json* examples = json_field(root, "examples")) {
        parse_examples(*examples, parsed, directory, diagnostics);
    }

    if (diagnostics.has_errors()) {
        return false;
    }
    catalog = std::move(parsed);
    return true;
}

TargetCatalogLoadResult load_target_catalog(std::string_view path_or_directory) {
    TargetCatalogLoadResult result;
    if (path_or_directory.empty()) {
        result.diagnostics.add_error(TargetCatalogCode::UnreadableFile, "",
                                     "the catalog path must not be empty");
        return result;
    }
    std::error_code code;
    fs::path given{std::string(path_or_directory)};
    fs::path absolute = fs::absolute(given, code);
    if (code) {
        absolute = given;
    }
    absolute = absolute.lexically_normal();
    if (fs::is_directory(absolute, code) && !code) {
        absolute /= "catalog.json";
        absolute = absolute.lexically_normal();
    }
    result.file = absolute.generic_string();

    std::ifstream input(absolute, std::ios::binary);
    if (!input) {
        result.diagnostics.add_error(
            TargetCatalogCode::UnreadableFile, "",
            "cannot read target catalog " + result.file);
        return result;
    }
    std::string text((std::istreambuf_iterator<char>(input)),
                     std::istreambuf_iterator<char>());
    if (input.bad()) {
        result.diagnostics.add_error(
            TargetCatalogCode::UnreadableFile, "",
            "cannot read target catalog " + result.file);
        return result;
    }
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEFU &&
        static_cast<unsigned char>(text[1]) == 0xBBU &&
        static_cast<unsigned char>(text[2]) == 0xBFU) {
        text.erase(0, 3);
    }
    result.ok = target_catalog_from_json(text, result.file, result.catalog,
                                         result.diagnostics);
    return result;
}

} // namespace krdbg
