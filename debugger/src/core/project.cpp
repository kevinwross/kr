#include "krdbg/project.h"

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
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace krdbg::project {
namespace {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Small text helpers
// ---------------------------------------------------------------------------

bool is_path_separator(char ch) { return ch == '/' || ch == '\\'; }

char lower_ascii(char ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return static_cast<char>(ch - 'A' + 'a');
    }
    return ch;
}

std::string ascii_lower(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = lower_ascii(ch);
    }
    return out;
}

bool path_text_equal(std::string_view left, std::string_view right) {
#if defined(_WIN32)
    // Windows paths compare case-insensitively; the spelling is preserved
    // everywhere else in the model, only the comparison folds case.
    return ascii_lower(left) == ascii_lower(right);
#else
    return left == right;
#endif
}

std::string path_key(std::string_view normalized) {
#if defined(_WIN32)
    return ascii_lower(normalized);
#else
    return std::string(normalized);
#endif
}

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
    return text.find(' ') != std::string_view::npos;
}

bool ends_with_ignore_case(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) {
        return false;
    }
    return path_text_equal(text.substr(text.size() - suffix.size()), suffix);
}

std::string file_name_of(std::string_view path) {
    const std::size_t separator = path.find_last_of("/\\");
    return std::string(separator == std::string_view::npos ? path
                                                          : path.substr(separator + 1));
}

bool has_supported_source_extension(std::string_view path) {
    const std::string name = file_name_of(path);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string extension = ascii_lower(name.substr(dot));
    return extension == ".c" || extension == ".cc" || extension == ".cpp" ||
           extension == ".cxx" || extension == ".s";
}

// ---------------------------------------------------------------------------
// JSON value and parser
// ---------------------------------------------------------------------------

struct Json {
    enum class Type { Null, Bool, Integer, Real, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    long long integer = 0;
    std::string text;  // string value, or the raw token of a real number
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
        ++position_;  // '{'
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
        ++position_;  // '['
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

std::string escape_json(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    for (char ch : text) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(ch) < 32U) {
                char buffer[8] = {};
                std::snprintf(buffer, sizeof(buffer), "\\u%04X",
                              static_cast<unsigned>(ch));
                out += buffer;
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

std::string quote_json(std::string_view text) {
    return "\"" + escape_json(text) + "\"";
}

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

// ---------------------------------------------------------------------------
// Lexical filesystem helpers
// ---------------------------------------------------------------------------

bool path_part_equal(const fs::path& left, const fs::path& right) {
    // Compare the portable spelling: `native()` is wide on Windows and the
    // comparison helper works on UTF-8 bytes.
    return path_text_equal(left.generic_string(), right.generic_string());
}

bool path_is_under(const fs::path& base, const fs::path& candidate) {
    auto base_it = base.begin();
    auto candidate_it = candidate.begin();
    for (; base_it != base.end(); ++base_it, ++candidate_it) {
        if (candidate_it == candidate.end()) {
            return false;
        }
        if (!path_part_equal(*base_it, *candidate_it)) {
            return false;
        }
    }
    return true;
}

fs::path absolute_lexical(const fs::path& root, std::string_view relative) {
    fs::path candidate = root;
    if (!relative.empty()) {
        candidate /= fs::path(std::string(relative));
    }
    return candidate.lexically_normal();
}

bool normalized_escapes_root(std::string_view normalized) {
    return normalized == ".." ||
           (normalized.size() >= 3 && normalized.substr(0, 3) == "../");
}

// ---------------------------------------------------------------------------
// Diagnostics plumbing
// ---------------------------------------------------------------------------

void append_diagnostics(Diagnostics& target, const Diagnostics& source) {
    target.items.insert(target.items.end(), source.items.begin(),
                        source.items.end());
}

class PathRegistry {
public:
    // Registers a normalized path; a repeated path reports DuplicatePath and
    // returns false, naming the field that registered it first.
    bool add(const std::string& normalized, std::string_view raw,
             const std::string& field, Diagnostics& diagnostics) {
        const std::string key = path_key(normalized);
        const auto found = entries_.find(key);
        if (found != entries_.end()) {
            diagnostics.add_error(
                DiagnosticCode::DuplicatePath, field,
                "duplicate path \"" + std::string(raw) + "\" (already listed as " +
                    found->second + ")");
            return false;
        }
        entries_.emplace(key, field);
        return true;
    }

    [[nodiscard]] bool contains(const std::string& normalized) const {
        return entries_.find(path_key(normalized)) != entries_.end();
    }

private:
    std::map<std::string, std::string> entries_;
};

struct ExternalPaths {
    bool has_root = false;
    // Without a root an absolute external entry cannot be compared with a
    // relative source; the check is then permissive rather than wrong.
    bool permissive = false;
    fs::path root;
    std::vector<fs::path> absolute;
    std::vector<std::string> relative;

    [[nodiscard]] bool covers(const std::string& normalized) const {
        if (normalized.empty()) {
            return false;
        }
        if (permissive) {
            return true;
        }
        if (is_absolute_path(normalized)) {
            const fs::path candidate = fs::path(normalized).lexically_normal();
            for (const fs::path& entry : absolute) {
                if (path_is_under(entry, candidate)) {
                    return true;
                }
            }
            return false;
        }
        if (has_root) {
            const fs::path candidate = absolute_lexical(root, normalized);
            for (const fs::path& entry : absolute) {
                if (path_is_under(entry, candidate)) {
                    return true;
                }
            }
            return false;
        }
        for (const std::string& entry : relative) {
            if (normalized == entry) {
                return true;
            }
            if (normalized.size() > entry.size() &&
                normalized.compare(0, entry.size(), entry) == 0 &&
                normalized[entry.size()] == '/') {
                return true;
            }
        }
        return false;
    }
};

void collect_external_paths(const std::vector<ExternalEntry>& entries,
                            const ExternalPaths& base, ExternalPaths& paths,
                            Diagnostics& diagnostics) {
    paths.has_root = base.has_root;
    paths.root = base.root;
    PathRegistry registry;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const ExternalEntry& entry = entries[index];
        const std::string field = index_field("external", index);
        if (entry.reason.empty()) {
            diagnostics.add_error(
                DiagnosticCode::ExternalReasonMissing, field + ".reason",
                "an external entry needs a reason explaining why the path lives "
                "outside the project root");
        }
        if (entry.path.empty()) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, field + ".path",
                                  "must not be empty");
            continue;
        }
        if (has_control_char(entry.path)) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, field + ".path",
                                  "contains a control character");
            continue;
        }
        if (is_absolute_path(entry.path)) {
            if (!paths.has_root) {
                paths.permissive = true;
                continue;
            }
            const fs::path absolute = fs::path(entry.path).lexically_normal();
            if (!registry.add(absolute.generic_string(), entry.path,
                              field + ".path", diagnostics)) {
                continue;
            }
            if (path_is_under(paths.root, absolute)) {
                diagnostics.add_warning(
                    DiagnosticCode::ExternalInsideRoot, field + ".path",
                    "external path \"" + entry.path +
                        "\" is inside the project root");
            }
            paths.absolute.push_back(absolute);
            continue;
        }
        const std::string normalized = normalize_relative_path(entry.path);
        if (normalized.empty()) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, field + ".path",
                                  "must name a path, not the project root");
            continue;
        }
        if (!registry.add(normalized, entry.path, field + ".path", diagnostics)) {
            continue;
        }
        if (!normalized_escapes_root(normalized)) {
            diagnostics.add_warning(
                DiagnosticCode::ExternalInsideRoot, field + ".path",
                "external path \"" + entry.path +
                    "\" is inside the project root");
        }
        if (paths.has_root) {
            paths.absolute.push_back(absolute_lexical(paths.root, normalized));
        }
        paths.relative.push_back(normalized);
    }
}

// ---------------------------------------------------------------------------
// Field readers (shape only: a wrong type is a diagnostic, a missing optional
// field leaves the default in place)
// ---------------------------------------------------------------------------

void report_unknown_fields(
    const Json& object,
    std::initializer_list<std::string_view> allowed,
    std::string_view prefix, Diagnostics& diagnostics) {
    for (const auto& [key, value] : object.object) {
        (void)value;
        const bool known =
            std::find(allowed.begin(), allowed.end(), key) != allowed.end();
        if (!known) {
            diagnostics.add_error(DiagnosticCode::UnknownField,
                                  join_field(prefix, key),
                                  "unknown field \"" + key + "\"");
        }
    }
}

void optional_string(const Json& object, std::string_view key, std::string& out,
                     std::string_view prefix, Diagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        return;
    }
    if (item->type != Json::Type::String) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, join_field(prefix, key),
            std::string("must be a string, not ") + json_type_name(item->type));
        return;
    }
    out = item->text;
}

void optional_bool(const Json& object, std::string_view key, bool& out,
                   std::string_view prefix, Diagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        return;
    }
    if (item->type != Json::Type::Bool) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, join_field(prefix, key),
            std::string("must be a boolean, not ") + json_type_name(item->type));
        return;
    }
    out = item->boolean;
}

bool read_string_list(const Json& value, std::vector<std::string>& out,
                      const std::string& field, Diagnostics& diagnostics) {
    if (value.type != Json::Type::Array) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, field,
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
                DiagnosticCode::WrongType, item_field,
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
                          Diagnostics& diagnostics) {
    const Json* item = json_field(object, key);
    if (item == nullptr) {
        return;
    }
    read_string_list(*item, out, join_field(prefix, key), diagnostics);
}

void parse_external_entries(const Json& value, std::vector<ExternalEntry>& out,
                            Diagnostics& diagnostics) {
    if (value.type != Json::Type::Array) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, "external",
            std::string("must be an array of {path, reason} entries, not ") +
                json_type_name(value.type));
        return;
    }
    for (std::size_t index = 0; index < value.array.size(); ++index) {
        const Json& item = value.array[index];
        const std::string field = index_field("external", index);
        if (item.type != Json::Type::Object) {
            diagnostics.add_error(
                DiagnosticCode::WrongType, field,
                std::string("must be an object with \"path\" and \"reason\", not ") +
                    json_type_name(item.type));
            continue;
        }
        report_unknown_fields(item, {"path", "reason"}, field, diagnostics);
        ExternalEntry entry;
        optional_string(item, "path", entry.path, field, diagnostics);
        optional_string(item, "reason", entry.reason, field, diagnostics);
        out.push_back(std::move(entry));
    }
}

void parse_external_build(const Json& value, std::optional<ExternalBuild>& out,
                          Diagnostics& diagnostics) {
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, "build",
            std::string("must be an object, not ") + json_type_name(value.type));
        return;
    }
    report_unknown_fields(value, {"kind", "command", "image"}, "build",
                          diagnostics);
    ExternalBuild build;
    optional_string(value, "kind", build.kind, "build", diagnostics);
    optional_string_list(value, "command", build.command, "build", diagnostics);
    optional_string(value, "image", build.image, "build", diagnostics);
    out = std::move(build);
}

// ---------------------------------------------------------------------------
// Path and value validation helpers
// ---------------------------------------------------------------------------

std::string relative_path_candidate(const std::string& raw,
                                    const std::string& field,
                                    Diagnostics& diagnostics) {
    if (raw.empty()) {
        diagnostics.add_error(DiagnosticCode::InvalidPath, field,
                              "must not be empty");
        return {};
    }
    if (has_control_char(raw)) {
        diagnostics.add_error(DiagnosticCode::InvalidPath, field,
                              "contains a control character");
        return {};
    }
    if (is_absolute_path(raw)) {
        diagnostics.add_error(DiagnosticCode::AbsolutePath, field,
                              "must be relative to the project root");
        return {};
    }
    const std::string normalized = normalize_relative_path(raw);
    if (normalized.empty()) {
        diagnostics.add_error(DiagnosticCode::InvalidPath, field,
                              "must name a file or directory, not the project "
                              "root itself");
        return {};
    }
    return normalized;
}

// Validates one project-relative path. When `allow_external` is true an escaping
// path is accepted only if an external entry covers it (the plan's explicit
// exception); build outputs and the build root stay inside the root always.
// Returns the normalized "/" form, or an empty string on failure.
std::string check_path(const std::string& raw, const std::string& field,
                       bool allow_external, const ExternalPaths& external,
                       Diagnostics& diagnostics) {
    if (is_absolute_path(raw)) {
        if (!allow_external) {
            diagnostics.add_error(DiagnosticCode::AbsolutePath, field,
                                  "must be relative to the project root");
            return {};
        }
        if (has_control_char(raw)) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, field,
                                  "contains a control character");
            return {};
        }
        const std::string absolute =
            fs::path(raw).lexically_normal().generic_string();
        if (!external.covers(absolute)) {
            diagnostics.add_error(
                DiagnosticCode::PathEscapesRoot, field,
                "\"" + raw +
                    "\" is an absolute path outside the project root; list it "
                    "under \"external\" to allow it");
            return {};
        }
        diagnostics.add_warning(DiagnosticCode::ExternalPathUsed, field,
                                "external path \"" + raw +
                                    "\" is outside the project root");
        return absolute;
    }
    const std::string normalized =
        relative_path_candidate(raw, field, diagnostics);
    if (normalized.empty()) {
        return {};
    }
    if (!normalized_escapes_root(normalized)) {
        return normalized;
    }
    if (!allow_external) {
        diagnostics.add_error(
            DiagnosticCode::PathEscapesRoot, field,
            "\"" + raw + "\" must stay inside the project root");
        return {};
    }
    if (!external.covers(normalized)) {
        diagnostics.add_error(
            DiagnosticCode::PathEscapesRoot, field,
            "\"" + raw +
                "\" escapes the project root; list it under \"external\" to "
                "allow it");
        return {};
    }
    diagnostics.add_warning(
        DiagnosticCode::ExternalPathUsed, field,
        "external path \"" + raw + "\" is outside the project root");
    return normalized;
}

bool parse_address(std::string_view text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    unsigned base = 10;
    if (text.size() > 2 && text[0] == '0' &&
        (text[1] == 'x' || text[1] == 'X')) {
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

bool is_identifier(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char ch = text[index];
        const bool alpha = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                           ch == '_';
        const bool digit = ch >= '0' && ch <= '9';
        if (index == 0 ? !alpha : !(alpha || digit)) {
            return false;
        }
    }
    return true;
}

bool valid_define(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    const std::size_t equals = text.find('=');
    const std::string_view name =
        equals == std::string_view::npos ? text : text.substr(0, equals);
    if (!is_identifier(name)) {
        return false;
    }
    if (equals != std::string_view::npos &&
        has_control_char(text.substr(equals + 1))) {
        return false;
    }
    return true;
}

bool command_argument_ok(const std::string& argument, const std::string& field,
                         Diagnostics& diagnostics) {
    if (argument.empty()) {
        diagnostics.add_error(DiagnosticCode::InvalidBuildCommand, field,
                              "a command argument must not be empty");
        return false;
    }
    if (has_control_char(argument)) {
        diagnostics.add_error(DiagnosticCode::InvalidBuildCommand, field,
                              "a command argument contains a control character");
        return false;
    }
    for (std::size_t position = 0; position < argument.size();) {
        if (argument[position] != '<') {
            ++position;
            continue;
        }
        const std::size_t close = argument.find('>', position + 1);
        if (close == std::string::npos) {
            diagnostics.add_error(
                DiagnosticCode::InvalidBuildCommand, field,
                "unterminated placeholder in \"" + argument + "\"");
            return false;
        }
        const std::string name =
            argument.substr(position + 1, close - position - 1);
        if (name != "krc" && name != "krld" && name != "sysroot") {
            diagnostics.add_error(
                DiagnosticCode::UnknownPlaceholder, field,
                "unknown placeholder <" + name + "> in \"" + argument +
                    "\"; expected <krc>, <krld> or <sysroot>");
            return false;
        }
        position = close + 1;
    }
    return true;
}

void validate_common_values(const std::string& optimization,
                            const std::string& entry, const std::string& base,
                            const std::vector<std::string>& include_paths,
                            const std::vector<std::string>& defines,
                            const ExternalPaths& external,
                            const std::string& field_prefix,
                            Diagnostics& diagnostics) {
    if (!is_optimization_level(optimization)) {
        diagnostics.add_error(
            DiagnosticCode::InvalidOptimization, field_prefix + "optimization",
            "unsupported optimization \"" + optimization +
                "\"; expected -O0, -O1, -O2 or -Os");
    }
    if (!entry.empty() && (has_control_char(entry) || has_space(entry))) {
        diagnostics.add_error(DiagnosticCode::InvalidValue,
                              field_prefix + "entry",
                              "entry must be a symbol name without whitespace "
                              "or control characters");
    }
    if (!base.empty()) {
        std::uint64_t address = 0;
        const bool parsed = parse_address(base, address);
        (void)address;
        if (!parsed) {
            diagnostics.add_error(
                DiagnosticCode::InvalidValue, field_prefix + "base",
                "base \"" + base +
                    "\" is not a decimal or 0x hexadecimal address");
        }
    }
    PathRegistry include_registry;
    for (std::size_t index = 0; index < include_paths.size(); ++index) {
        const std::string item_field = index_field(field_prefix + "include_paths",
                                                   index);
        const std::string normalized = check_path(include_paths[index], item_field,
                                                  true, external, diagnostics);
        if (!normalized.empty()) {
            include_registry.add(normalized, include_paths[index], item_field,
                                 diagnostics);
        }
    }
    for (std::size_t index = 0; index < defines.size(); ++index) {
        if (!valid_define(defines[index])) {
            diagnostics.add_error(
                DiagnosticCode::InvalidDefine,
                index_field(field_prefix + "defines", index),
                "invalid define \"" + defines[index] +
                    "\"; expected NAME or NAME=VALUE");
        }
    }
}

void validate_external_and_build(const std::vector<ExternalEntry>& external,
                                 const std::optional<ExternalBuild>& build,
                                 const ExternalPaths& paths,
                                 Diagnostics& diagnostics) {
    (void)external;
    if (!build.has_value()) {
        return;
    }
    const ExternalBuild& value = *build;
    if (value.kind != "external") {
        diagnostics.add_error(
            DiagnosticCode::InvalidBuildKind, "build.kind",
            "build kind \"" + value.kind +
                "\" is not supported; the only project build kind is "
                "\"external\"");
    }
    if (value.command.empty()) {
        diagnostics.add_error(
            DiagnosticCode::InvalidBuildCommand, "build.command",
            "an external build needs a non-empty argv array");
    } else {
        for (std::size_t index = 0; index < value.command.size(); ++index) {
            command_argument_ok(value.command[index],
                                index_field("build.command", index), diagnostics);
        }
    }
    check_path(value.image, "build.image", false, paths, diagnostics);
}

// ---------------------------------------------------------------------------
// v2 selections parsing
// ---------------------------------------------------------------------------

void parse_selections(const Json& value, ProjectSelections& selections,
                      Diagnostics& diagnostics,
                      std::string_view field_prefix = {}) {
    const std::string base =
        field_prefix.empty() ? std::string("selections")
                             : std::string(field_prefix) + ".selections";
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, base,
            std::string("must be an object keyed by catalog group id, not ") +
                json_type_name(value.type));
        return;
    }
    for (const auto& [group, selection] : value.object) {
        const std::string field = join_field(base, group);
        std::vector<std::string> ids;
        if (selection.type == Json::Type::Null) {
            // Explicit "none".
            selections.groups[group] = {};
            continue;
        }
        if (selection.type == Json::Type::String) {
            if (!selection.text.empty()) {
                ids.push_back(selection.text);
            }
        } else if (selection.type == Json::Type::Array) {
            if (!read_string_list(selection, ids, field, diagnostics)) {
                continue;
            }
        } else {
            diagnostics.add_error(
                DiagnosticCode::WrongType, field,
                std::string("must be an item id, an array of item ids or null, "
                            "not ") +
                    json_type_name(selection.type));
            continue;
        }
        selections.groups[group] = std::move(ids);
    }
}

// ---------------------------------------------------------------------------
// v2 document parsing
// ---------------------------------------------------------------------------

void parse_project_document(const Json& root, Project& project,
                            Diagnostics& diagnostics) {
    if (root.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::RootNotObject, "",
            std::string("the project document must be a JSON object, not ") +
                json_type_name(root.type));
        return;
    }
    report_unknown_fields(
        root,
        {"format", "version", "target", "name", "description", "build_root",
         "sources", "optimization", "listings", "selections", "custom_objects",
         "output", "entry", "base", "far_calls", "include_paths", "defines",
         "external", "build"},
        "", diagnostics);

    const Json* format = json_field(root, "format");
    if (format == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "format",
                              "missing required field \"format\"");
    } else if (format->type != Json::Type::String) {
        diagnostics.add_error(DiagnosticCode::WrongType, "format",
                              "\"format\" must be the string \"krproj\"");
    } else if (format->text != kProjectFormat) {
        diagnostics.add_error(DiagnosticCode::UnsupportedFormat, "format",
                              "project format \"" + format->text +
                                  "\" is not supported; expected \"krproj\"");
    }

    const Json* version = json_field(root, "version");
    if (version == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "version",
                              "missing required field \"version\"");
    } else if (version->type != Json::Type::Integer) {
        diagnostics.add_error(DiagnosticCode::WrongType, "version",
                              "\"version\" must be an integer");
    } else if (version->integer ==
               static_cast<long long>(kLegacyProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version 1 is a legacy read-only document; load it for "
            "conversion to version 2 instead of parsing it as v2");
    } else if (version->integer ==
               static_cast<long long>(kMultiTargetProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version 3 is a multi-target document; load it with "
            "load_multi_target_project() or load_project(..., target) instead "
            "of parsing it as single-target version 2");
    } else if (version->integer !=
               static_cast<long long>(kProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(version->integer) +
                " is not supported; this host reads version " +
                std::to_string(kProjectFormatVersion) + " (single-target) and " +
                std::to_string(kMultiTargetProjectFormatVersion) +
                " (multi-target)");
    } else {
        project.version = kProjectFormatVersion;
    }

    const Json* target = json_field(root, "target");
    if (target == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "target",
                              "missing required field \"target\"");
    } else if (target->type != Json::Type::String) {
        diagnostics.add_error(DiagnosticCode::WrongType, "target",
                              "\"target\" must be a target id string");
    } else {
        project.target = target->text;
        if (!is_target_id(target->text)) {
            diagnostics.add_error(
                DiagnosticCode::InvalidTarget, "target",
                "unknown target \"" + target->text +
                    "\"; a project target must be " + target_ids_text());
        }
    }

    optional_string(root, "name", project.name, "", diagnostics);
    optional_string(root, "description", project.description, "", diagnostics);

    if (const Json* build_root = json_field(root, "build_root")) {
        if (build_root->type != Json::Type::String) {
            diagnostics.add_error(DiagnosticCode::WrongType, "build_root",
                                  "\"build_root\" must be a string");
        } else if (build_root->text.empty()) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, "build_root",
                                  "must not be empty");
        } else {
            project.build_root = build_root->text;
        }
    }

    if (const Json* sources = json_field(root, "sources")) {
        read_string_list(*sources, project.sources, "sources", diagnostics);
    }
    optional_string(root, "optimization", project.optimization, "", diagnostics);
    optional_bool(root, "listings", project.listings, "", diagnostics);
    if (const Json* selections = json_field(root, "selections")) {
        parse_selections(*selections, project.selections, diagnostics);
    }
    optional_string(root, "output", project.output, "", diagnostics);
    optional_string(root, "entry", project.entry, "", diagnostics);
    optional_string(root, "base", project.base, "", diagnostics);
    optional_bool(root, "far_calls", project.far_calls, "", diagnostics);
    optional_string_list(root, "include_paths", project.include_paths, "",
                         diagnostics);
    optional_string_list(root, "defines", project.defines, "", diagnostics);
    optional_string_list(root, "custom_objects", project.custom_objects, "",
                         diagnostics);

    if (const Json* external = json_field(root, "external")) {
        parse_external_entries(*external, project.external, diagnostics);
    }
    if (const Json* build = json_field(root, "build")) {
        if (build->type != Json::Type::Null) {
            parse_external_build(*build, project.build, diagnostics);
        }
    }
}

// ---------------------------------------------------------------------------
// v3 multi-target document parsing
// ---------------------------------------------------------------------------

void parse_target_profile_v3(const Json& value, TargetProfile& profile,
                             const std::string& field,
                             Diagnostics& diagnostics) {
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, field,
            std::string("target profile must be an object, not ") +
                json_type_name(value.type));
        return;
    }
    report_unknown_fields(
        value,
        {"optimization", "listings", "selections", "output", "entry", "base",
         "far_calls", "include_paths", "defines", "custom_objects"},
        field, diagnostics);
    optional_string(value, "optimization", profile.optimization, field,
                    diagnostics);
    optional_bool(value, "listings", profile.listings, field, diagnostics);
    if (const Json* selections = json_field(value, "selections")) {
        parse_selections(*selections, profile.selections, diagnostics, field);
    }
    optional_string(value, "output", profile.output, field, diagnostics);
    optional_string(value, "entry", profile.entry, field, diagnostics);
    optional_string(value, "base", profile.base, field, diagnostics);
    optional_bool(value, "far_calls", profile.far_calls, field, diagnostics);
    optional_string_list(value, "include_paths", profile.include_paths, field,
                         diagnostics);
    optional_string_list(value, "defines", profile.defines, field, diagnostics);
    optional_string_list(value, "custom_objects", profile.custom_objects, field,
                         diagnostics);
}

void parse_multi_target_document(const Json& root, MultiTargetProject& project,
                                 Diagnostics& diagnostics) {
    if (root.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::RootNotObject, "",
            std::string("the project document must be a JSON object, not ") +
                json_type_name(root.type));
        return;
    }
    report_unknown_fields(
        root,
        {"format", "version", "name", "description", "build_root", "sources",
         "targets", "external", "build"},
        "", diagnostics);

    const Json* format = json_field(root, "format");
    if (format == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "format",
                              "missing required field \"format\"");
    } else if (format->type != Json::Type::String) {
        diagnostics.add_error(DiagnosticCode::WrongType, "format",
                              "\"format\" must be the string \"krproj\"");
    } else if (format->text != kProjectFormat) {
        diagnostics.add_error(DiagnosticCode::UnsupportedFormat, "format",
                              "project format \"" + format->text +
                                  "\" is not supported; expected \"krproj\"");
    }

    const Json* version = json_field(root, "version");
    if (version == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "version",
                              "missing required field \"version\"");
    } else if (version->type != Json::Type::Integer) {
        diagnostics.add_error(DiagnosticCode::WrongType, "version",
                              "\"version\" must be an integer");
    } else if (version->integer ==
               static_cast<long long>(kLegacyProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version 1 is a legacy read-only document; load it for "
            "migration instead of parsing it as multi-target version 3");
    } else if (version->integer ==
               static_cast<long long>(kProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version 2 is a single-target document; it requires a "
            "target extension (.kr32proj, .kr216proj or .kr232proj) instead of "
            "the multi-target .krproj format");
    } else if (version->integer !=
               static_cast<long long>(kMultiTargetProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(version->integer) +
                " is not supported; this host reads version 1 (legacy), "
                "version 2 (single-target) and version 3 (multi-target)");
    } else {
        project.version = kMultiTargetProjectFormatVersion;
    }

    optional_string(root, "name", project.name, "", diagnostics);
    optional_string(root, "description", project.description, "", diagnostics);

    if (const Json* build_root = json_field(root, "build_root")) {
        if (build_root->type != Json::Type::String) {
            diagnostics.add_error(DiagnosticCode::WrongType, "build_root",
                                  "\"build_root\" must be a string");
        } else if (build_root->text.empty()) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, "build_root",
                                  "must not be empty");
        } else {
            project.build_root = build_root->text;
        }
    }

    if (const Json* sources = json_field(root, "sources")) {
        read_string_list(*sources, project.sources, "sources", diagnostics);
    }

    const Json* targets = json_field(root, "targets");
    if (targets == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "targets",
                              "missing required field \"targets\"");
    } else if (targets->type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, "targets",
            "\"targets\" must be an object keyed by target id");
    } else if (targets->object.empty()) {
        diagnostics.add_error(DiagnosticCode::NoTargets, "targets",
                              "a multi-target project needs at least one target "
                              "profile (" + target_ids_text() + ")");
    } else {
        std::map<std::string, std::string> first_spelling;
        for (const auto& [key, value] : targets->object) {
            (void)value;
            first_spelling.emplace(ascii_lower(key), key);
        }
        for (const auto& [key, value] : targets->object) {
            const std::string field = join_field("targets", key);
            const std::string lower = ascii_lower(key);
            const auto first = first_spelling.find(lower);
            const bool is_first = first != first_spelling.end() &&
                                  first->second == key;
            if (!is_first) {
                diagnostics.add_error(
                    DiagnosticCode::DuplicateTarget, field,
                    "target \"" + key + "\" duplicates target \"" +
                        (first == first_spelling.end() ? std::string("?")
                                                       : first->second) +
                        "\"");
                TargetProfile ignored;
                parse_target_profile_v3(value, ignored, field, diagnostics);
                continue;
            }
            if (!is_target_id(key)) {
                diagnostics.add_error(
                    DiagnosticCode::InvalidTarget, field,
                    "unknown target \"" + key + "\"; a project target must be " +
                        target_ids_text());
                TargetProfile ignored;
                parse_target_profile_v3(value, ignored, field, diagnostics);
                continue;
            }
            TargetProfile profile;
            parse_target_profile_v3(value, profile, field, diagnostics);
            project.targets.emplace(key, std::move(profile));
        }
    }

    if (const Json* external = json_field(root, "external")) {
        parse_external_entries(*external, project.external, diagnostics);
    }
    if (const Json* build = json_field(root, "build")) {
        if (build->type != Json::Type::Null) {
            parse_external_build(*build, project.build, diagnostics);
        }
    }
}

// ---------------------------------------------------------------------------
// Catalog selection validation
// ---------------------------------------------------------------------------

void validate_selections(const Project& project, const TargetCatalog& catalog,
                         Diagnostics& diagnostics,
                         std::string_view field_prefix = {}) {
    std::string base = "selections";
    if (!field_prefix.empty()) {
        base = std::string(field_prefix);
        if (base.back() != '.') {
            base.push_back('.');
        }
        base += "selections";
    }
    for (const auto& [group_id, ids] : project.selections.groups) {
        (void)ids;
        if (catalog.find_group(group_id) == nullptr) {
            diagnostics.add_error(
                DiagnosticCode::UnknownSelection,
                join_field(base, group_id),
                "unknown selection group \"" + group_id +
                    "\"; target " + catalog.target + " declares no such group");
        }
    }

    // Item id -> group id for every selected item (item ids are catalog-unique).
    std::map<std::string, std::string> selected;
    for (const TargetCatalogGroup& group : catalog.groups) {
        const std::string field = join_field(base, group.id);
        const auto found = project.selections.groups.find(group.id);
        if (found == project.selections.groups.end()) {
            if (group.required) {
                diagnostics.add_error(
                    DiagnosticCode::MissingSelection, field,
                    "group \"" + group.id + "\" requires a selection (" +
                        (group.selection == TargetCatalogSelection::One
                             ? "one item"
                             : "at least one item") +
                        ")");
            }
            continue;
        }
        const std::vector<std::string>& ids = found->second;
        if (ids.empty()) {
            if (group.selection == TargetCatalogSelection::One) {
                if (!group.allow_none) {
                    diagnostics.add_error(
                        DiagnosticCode::SelectionNotAllowed, field,
                        "group \"" + group.id +
                            "\" does not allow an empty (\"none\") selection");
                }
            } else if (group.required) {
                diagnostics.add_error(
                    DiagnosticCode::MissingSelection, field,
                    "group \"" + group.id + "\" requires at least one item");
            }
            continue;
        }
        if (group.selection == TargetCatalogSelection::One && ids.size() > 1) {
            diagnostics.add_error(
                DiagnosticCode::InvalidSelection, field,
                "group \"" + group.id + "\" selects exactly one item; got " +
                    std::to_string(ids.size()));
        }
        std::set<std::string> seen;
        for (std::size_t index = 0; index < ids.size(); ++index) {
            const std::string item_field = index_field(field, index);
            const std::string& id = ids[index];
            if (!seen.insert(id).second) {
                diagnostics.add_error(DiagnosticCode::DuplicateSelection,
                                      item_field,
                                      "duplicate selection \"" + id + "\"");
                continue;
            }
            if (group.find_item(id) == nullptr) {
                std::string offered;
                for (const TargetCatalogItem& item : group.items) {
                    if (!offered.empty()) {
                        offered += ", ";
                    }
                    offered += item.id;
                }
                diagnostics.add_error(
                    DiagnosticCode::UnknownSelection, item_field,
                    "unknown item \"" + id + "\" for group \"" + group.id +
                        "\"; offered: " + offered);
                continue;
            }
            selected.emplace(id, group.id);
        }
    }

    std::set<std::string> reported_pairs;
    for (const TargetCatalogGroup& group : catalog.groups) {
        const auto found = project.selections.groups.find(group.id);
        if (found == project.selections.groups.end()) {
            continue;
        }
        const std::vector<std::string>& ids = found->second;
        for (std::size_t index = 0; index < ids.size(); ++index) {
            const TargetCatalogItem* item = group.find_item(ids[index]);
            if (item == nullptr) {
                continue;
            }
            const std::string field =
                index_field(join_field(base, group.id), index);
            for (const std::string& required : item->requires_items) {
                if (selected.find(required) == selected.end()) {
                    diagnostics.add_error(
                        DiagnosticCode::Conflict, field,
                        "item \"" + item->id + "\" requires item \"" + required +
                            "\", which is not selected");
                }
            }
            for (const std::string& conflicted : item->conflicts) {
                if (selected.find(conflicted) == selected.end()) {
                    continue;
                }
                const std::string pair =
                    item->id < conflicted
                        ? item->id + "|" + conflicted
                        : conflicted + "|" + item->id;
                if (!reported_pairs.insert(pair).second) {
                    continue;
                }
                diagnostics.add_error(
                    DiagnosticCode::Conflict, field,
                    "item \"" + item->id + "\" conflicts with item \"" +
                        conflicted + "\"");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Legacy v1 parsing (read-only)
// ---------------------------------------------------------------------------

bool parse_auto_or_list(const Json& value, v1::AutoMode& mode,
                        std::vector<std::string>& list,
                        const std::string& field, Diagnostics& diagnostics) {
    if (value.type == Json::Type::String) {
        if (value.text == "auto") {
            mode = v1::AutoMode::Auto;
            list.clear();
            return true;
        }
        diagnostics.add_error(DiagnosticCode::InvalidValue, field,
                              "must be \"auto\" or an array of project-relative "
                              "paths, not \"" +
                                  value.text + "\"");
        return false;
    }
    if (value.type == Json::Type::Array) {
        mode = v1::AutoMode::Manual;
        return read_string_list(value, list, field, diagnostics);
    }
    diagnostics.add_error(DiagnosticCode::WrongType, field,
                          "must be \"auto\" or an array of project-relative paths");
    return false;
}

bool parse_target_sources(const Json& value, v1::TargetSources& out,
                          const std::string& field, Diagnostics& diagnostics) {
    if (value.type == Json::Type::Array) {
        // Shorthand: a bare array is the target's additions.
        return read_string_list(value, out.add, field, diagnostics);
    }
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, field,
            "must be an array of additions or an object with \"add\"/\"exclude\"");
        return false;
    }
    report_unknown_fields(value, {"add", "exclude"}, field, diagnostics);
    bool ok = true;
    if (const Json* add = json_field(value, "add")) {
        ok = read_string_list(*add, out.add, join_field(field, "add"),
                              diagnostics) &&
             ok;
    }
    if (const Json* exclude = json_field(value, "exclude")) {
        ok = read_string_list(*exclude, out.exclude,
                              join_field(field, "exclude"), diagnostics) &&
             ok;
    }
    return ok;
}

bool parse_target_profile(const Json& value, v1::TargetProfile& out,
                          const std::string& field, Diagnostics& diagnostics) {
    if (value.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::WrongType, field,
            std::string("target profile must be an object, not ") +
                json_type_name(value.type));
        return false;
    }
    report_unknown_fields(
        value,
        {"sources", "output", "optimization", "entry", "base", "far_calls",
         "include_paths", "defines", "libraries", "runtime"},
        field, diagnostics);
    bool ok = true;
    if (const Json* sources = json_field(value, "sources")) {
        ok = parse_target_sources(*sources, out.sources,
                                  join_field(field, "sources"), diagnostics) &&
             ok;
    }
    optional_string(value, "output", out.output, field, diagnostics);
    optional_string(value, "optimization", out.optimization, field, diagnostics);
    optional_string(value, "entry", out.entry, field, diagnostics);
    optional_string(value, "base", out.base, field, diagnostics);
    optional_bool(value, "far_calls", out.far_calls, field, diagnostics);
    optional_string_list(value, "include_paths", out.include_paths, field,
                         diagnostics);
    optional_string_list(value, "defines", out.defines, field, diagnostics);
    if (const Json* libraries = json_field(value, "libraries")) {
        ok = parse_auto_or_list(*libraries, out.libraries, out.library_objects,
                                join_field(field, "libraries"), diagnostics) &&
             ok;
    }
    if (const Json* runtime = json_field(value, "runtime")) {
        ok = parse_auto_or_list(*runtime, out.runtime, out.runtime_units,
                                join_field(field, "runtime"), diagnostics) &&
             ok;
    }
    return ok;
}

void parse_v1_document(const Json& root, v1::Project& project,
                       Diagnostics& diagnostics) {
    if (root.type != Json::Type::Object) {
        diagnostics.add_error(
            DiagnosticCode::RootNotObject, "",
            std::string("the project document must be a JSON object, not ") +
                json_type_name(root.type));
        return;
    }
    report_unknown_fields(
        root,
        {"format", "version", "name", "description", "build_root", "sources",
         "targets", "external", "build"},
        "", diagnostics);

    const Json* format = json_field(root, "format");
    if (format == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "format",
                              "missing required field \"format\"");
    } else if (format->type != Json::Type::String) {
        diagnostics.add_error(DiagnosticCode::WrongType, "format",
                              "\"format\" must be the string \"krproj\"");
    } else if (format->text != kProjectFormat) {
        diagnostics.add_error(DiagnosticCode::UnsupportedFormat, "format",
                              "project format \"" + format->text +
                                  "\" is not supported; expected \"krproj\"");
    }

    const Json* version = json_field(root, "version");
    if (version == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "version",
                              "missing required field \"version\"");
    } else if (version->type != Json::Type::Integer) {
        diagnostics.add_error(DiagnosticCode::WrongType, "version",
                              "\"version\" must be an integer");
    } else if (version->integer !=
               static_cast<long long>(kLegacyProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(version->integer) +
                " is not a legacy version-1 document");
    } else {
        project.version = kLegacyProjectFormatVersion;
    }

    optional_string(root, "name", project.name, "", diagnostics);
    optional_string(root, "description", project.description, "", diagnostics);

    if (const Json* build_root = json_field(root, "build_root")) {
        if (build_root->type != Json::Type::String) {
            diagnostics.add_error(DiagnosticCode::WrongType, "build_root",
                                  "\"build_root\" must be a string");
        } else if (build_root->text.empty()) {
            diagnostics.add_error(DiagnosticCode::InvalidPath, "build_root",
                                  "must not be empty");
        } else {
            project.build_root = build_root->text;
        }
    }

    if (const Json* sources = json_field(root, "sources")) {
        read_string_list(*sources, project.sources, "sources", diagnostics);
    }

    const Json* targets = json_field(root, "targets");
    if (targets == nullptr) {
        diagnostics.add_error(DiagnosticCode::MissingField, "targets",
                              "missing required field \"targets\"");
    } else if (targets->type != Json::Type::Object) {
        diagnostics.add_error(DiagnosticCode::WrongType, "targets",
                              "\"targets\" must be an object keyed by target id");
    } else if (targets->object.empty()) {
        diagnostics.add_error(DiagnosticCode::NoTargets, "targets",
                              "a project needs at least one target (" +
                                  target_ids_text() + ")");
    } else {
        std::map<std::string, std::string> first_spelling;
        for (const auto& [key, value] : targets->object) {
            (void)value;
            first_spelling.emplace(ascii_lower(key), key);
        }
        for (const auto& [key, value] : targets->object) {
            const std::string field = join_field("targets", key);
            const std::string lower = ascii_lower(key);
            const auto first = first_spelling.find(lower);
            const bool is_first = first != first_spelling.end() &&
                                  first->second == key;
            if (!is_first) {
                diagnostics.add_error(
                    DiagnosticCode::DuplicateTarget, field,
                    "target \"" + key + "\" duplicates target \"" +
                        (first == first_spelling.end() ? std::string("?")
                                                       : first->second) +
                        "\"");
                v1::TargetProfile ignored;
                parse_target_profile(value, ignored, field, diagnostics);
                continue;
            }
            if (!is_target_id(key)) {
                diagnostics.add_error(
                    DiagnosticCode::InvalidTarget, field,
                    "unknown target \"" + key + "\"; a project target must be " +
                        target_ids_text());
                v1::TargetProfile ignored;
                parse_target_profile(value, ignored, field, diagnostics);
                continue;
            }
            v1::TargetProfile profile;
            parse_target_profile(value, profile, field, diagnostics);
            project.targets.emplace(key, std::move(profile));
        }
    }

    if (const Json* external = json_field(root, "external")) {
        parse_external_entries(*external, project.external, diagnostics);
    }
    if (const Json* build = json_field(root, "build")) {
        if (build->type != Json::Type::Null) {
            parse_external_build(*build, project.build, diagnostics);
        }
    }
}

void validate_v1_target_profile(const v1::TargetProfile& profile,
                                const std::string& field,
                                const PathRegistry& shared_sources,
                                const ExternalPaths& external,
                                Diagnostics& diagnostics) {
    if (!profile.output.empty()) {
        check_path(profile.output, field + ".output", false, external,
                   diagnostics);
    }
    validate_common_values(profile.optimization, profile.entry, profile.base,
                           profile.include_paths, profile.defines, external,
                           field + ".", diagnostics);
    if (profile.libraries == v1::AutoMode::Manual) {
        PathRegistry objects;
        for (std::size_t index = 0; index < profile.library_objects.size();
             ++index) {
            const std::string item_field =
                index_field(field + ".library_objects", index);
            const std::string normalized =
                check_path(profile.library_objects[index], item_field, true,
                           external, diagnostics);
            if (!normalized.empty()) {
                objects.add(normalized, profile.library_objects[index],
                            item_field, diagnostics);
            }
        }
    } else if (!profile.library_objects.empty()) {
        diagnostics.add_error(DiagnosticCode::InvalidValue,
                              field + ".libraries",
                              "objects are listed but \"libraries\" is \"auto\"");
    }
    if (profile.runtime == v1::AutoMode::Manual) {
        PathRegistry units;
        for (std::size_t index = 0; index < profile.runtime_units.size();
             ++index) {
            const std::string item_field =
                index_field(field + ".runtime_units", index);
            const std::string normalized =
                check_path(profile.runtime_units[index], item_field, true,
                           external, diagnostics);
            if (!normalized.empty()) {
                units.add(normalized, profile.runtime_units[index], item_field,
                          diagnostics);
            }
        }
    } else if (!profile.runtime_units.empty()) {
        diagnostics.add_error(DiagnosticCode::InvalidValue, field + ".runtime",
                              "units are listed but \"runtime\" is \"auto\"");
    }

    PathRegistry add_paths;
    for (std::size_t index = 0; index < profile.sources.add.size(); ++index) {
        const std::string item_field =
            index_field(field + ".sources.add", index);
        const std::string& raw = profile.sources.add[index];
        const std::string normalized =
            check_path(raw, item_field, true, external, diagnostics);
        if (normalized.empty()) {
            continue;
        }
        if (!has_supported_source_extension(raw)) {
            diagnostics.add_warning(
                DiagnosticCode::UnsupportedSourceExtension, item_field,
                "\"" + raw +
                    "\" does not have a supported source extension "
                    "(.c, .cc, .cpp, .cxx, .s)");
        }
        if (shared_sources.contains(normalized)) {
            diagnostics.add_error(
                DiagnosticCode::Conflict, item_field,
                "\"" + raw + "\" is already in the shared sources");
            continue;
        }
        add_paths.add(normalized, raw, item_field, diagnostics);
    }
    PathRegistry exclude_paths;
    for (std::size_t index = 0; index < profile.sources.exclude.size();
         ++index) {
        const std::string item_field =
            index_field(field + ".sources.exclude", index);
        const std::string& raw = profile.sources.exclude[index];
        const std::string normalized =
            check_path(raw, item_field, true, external, diagnostics);
        if (normalized.empty()) {
            continue;
        }
        if (add_paths.contains(normalized)) {
            diagnostics.add_error(
                DiagnosticCode::Conflict, item_field,
                "\"" + raw + "\" is both added and excluded by this target");
            continue;
        }
        exclude_paths.add(normalized, raw, item_field, diagnostics);
    }
}

Diagnostics validate_v1_project(const v1::Project& project,
                                std::string_view root) {
    Diagnostics diagnostics;
    if (project.version != kLegacyProjectFormatVersion) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(project.version) +
                " is not a legacy version-1 document");
    }

    ExternalPaths base;
    base.has_root = !root.empty();
    if (base.has_root) {
        std::error_code code;
        fs::path absolute = fs::absolute(fs::path(std::string(root)), code);
        if (code) {
            absolute = fs::path(std::string(root));
        }
        base.root = absolute.lexically_normal();
    }
    ExternalPaths external;
    collect_external_paths(project.external, base, external, diagnostics);

    check_path(project.build_root, "build_root", false, external, diagnostics);

    PathRegistry shared_sources;
    for (std::size_t index = 0; index < project.sources.size(); ++index) {
        const std::string field = index_field("sources", index);
        const std::string& raw = project.sources[index];
        const std::string normalized =
            check_path(raw, field, true, external, diagnostics);
        if (normalized.empty()) {
            continue;
        }
        if (!has_supported_source_extension(raw)) {
            diagnostics.add_warning(
                DiagnosticCode::UnsupportedSourceExtension, field,
                "\"" + raw +
                    "\" does not have a supported source extension "
                    "(.c, .cc, .cpp, .cxx, .s)");
        }
        shared_sources.add(normalized, raw, field, diagnostics);
    }

    if (project.targets.empty()) {
        diagnostics.add_error(DiagnosticCode::NoTargets, "targets",
                              "a project needs at least one target (" +
                                  target_ids_text() + ")");
    }
    for (const auto& [id, profile] : project.targets) {
        const std::string field = "targets." + id;
        if (!is_target_id(id)) {
            diagnostics.add_error(
                DiagnosticCode::InvalidTarget, field,
                "unknown target \"" + id + "\"; a project target must be " +
                    target_ids_text());
        }
        validate_v1_target_profile(profile, field, shared_sources, external,
                                   diagnostics);
    }

    validate_external_and_build(project.external, project.build, external,
                                diagnostics);
    return diagnostics;
}

// ---------------------------------------------------------------------------
// v2 structural + catalog validation bodies (public wrappers follow)
// ---------------------------------------------------------------------------

Diagnostics validate_v2_structural(const Project& project, std::string_view root) {
    Diagnostics diagnostics;
    if (project.version != kProjectFormatVersion) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(project.version) +
                " is not supported; this host writes version " +
                std::to_string(kProjectFormatVersion));
    }
    if (project.target.empty()) {
        diagnostics.add_error(DiagnosticCode::InvalidTarget, "target",
                              "missing target; a project target must be " +
                                  target_ids_text());
    } else if (!is_target_id(project.target)) {
        diagnostics.add_error(
            DiagnosticCode::InvalidTarget, "target",
            "unknown target \"" + project.target +
                "\"; a project target must be " + target_ids_text());
    }

    ExternalPaths base;
    base.has_root = !root.empty();
    if (base.has_root) {
        std::error_code code;
        fs::path absolute = fs::absolute(fs::path(std::string(root)), code);
        if (code) {
            absolute = fs::path(std::string(root));
        }
        base.root = absolute.lexically_normal();
    }
    ExternalPaths external;
    collect_external_paths(project.external, base, external, diagnostics);

    check_path(project.build_root, "build_root", false, external, diagnostics);

    PathRegistry sources;
    for (std::size_t index = 0; index < project.sources.size(); ++index) {
        const std::string field = index_field("sources", index);
        const std::string& raw = project.sources[index];
        const std::string normalized =
            check_path(raw, field, true, external, diagnostics);
        if (!normalized.empty()) {
            sources.add(normalized, raw, field, diagnostics);
        }
    }

    validate_common_values(project.optimization, project.entry, project.base,
                           project.include_paths, project.defines, external, "",
                           diagnostics);
    if (!project.output.empty()) {
        check_path(project.output, "output", false, external, diagnostics);
    }

    PathRegistry objects;
    for (std::size_t index = 0; index < project.custom_objects.size(); ++index) {
        const std::string field = index_field("custom_objects", index);
        const std::string& raw = project.custom_objects[index];
        const std::string normalized =
            check_path(raw, field, true, external, diagnostics);
        if (!normalized.empty()) {
            objects.add(normalized, raw, field, diagnostics);
        }
    }

    validate_external_and_build(project.external, project.build, external,
                                diagnostics);
    return diagnostics;
}

void validate_v2_catalog(const Project& project, const TargetCatalog& catalog,
                         Diagnostics& diagnostics,
                         std::string_view field_prefix = {}) {
    const auto field_of = [field_prefix](std::string_view name) {
        return field_prefix.empty() ? std::string(name)
                                    : std::string(field_prefix) + std::string(name);
    };
    if (catalog.target != project.target) {
        diagnostics.add_error(
            DiagnosticCode::TargetMismatch, field_of("target"),
            "project target \"" + project.target +
                "\" does not match the supplied catalog, which is for \"" +
                catalog.target + "\"");
    }
    if (is_optimization_level(project.optimization) &&
        !catalog.supports_optimization(project.optimization)) {
        std::string offered;
        for (const std::string& level : catalog.optimization_levels) {
            if (!offered.empty()) {
                offered += ", ";
            }
            offered += level;
        }
        diagnostics.add_error(
            DiagnosticCode::InvalidOptimization, field_of("optimization"),
            "optimization \"" + project.optimization +
                "\" is not offered by the " + catalog.target +
                " catalog; offered: " + offered);
    }
    if (project.listings && !catalog.supports_listings) {
        diagnostics.add_error(
            DiagnosticCode::ListingsUnsupported, field_of("listings"),
            "target " + catalog.target + " does not support listings");
    }
    for (std::size_t index = 0; index < project.sources.size(); ++index) {
        const std::string& raw = project.sources[index];
        if (!catalog.supports_source_extension(raw)) {
            std::string offered;
            for (const std::string& extension : catalog.source_extensions) {
                if (!offered.empty()) {
                    offered += ", ";
                }
                offered += extension;
            }
            diagnostics.add_warning(
                DiagnosticCode::UnsupportedSourceExtension,
                index_field(field_of("sources"), index),
                "\"" + raw +
                    "\" does not have a source extension offered by the " +
                    catalog.target + " catalog (" + offered + ")");
        }
    }
    validate_selections(project, catalog, diagnostics, field_prefix);
}

// ---------------------------------------------------------------------------
// v3 structural + catalog validation bodies
// ---------------------------------------------------------------------------

void validate_target_profile_structural(const TargetProfile& profile,
                                        const std::string& field_prefix,
                                        const ExternalPaths& external,
                                        Diagnostics& diagnostics) {
    validate_common_values(profile.optimization, profile.entry, profile.base,
                           profile.include_paths, profile.defines, external,
                           field_prefix, diagnostics);
    if (!profile.output.empty()) {
        check_path(profile.output, field_prefix + "output", false, external,
                   diagnostics);
    }
    PathRegistry objects;
    for (std::size_t index = 0; index < profile.custom_objects.size(); ++index) {
        const std::string field =
            index_field(field_prefix + "custom_objects", index);
        const std::string& raw = profile.custom_objects[index];
        const std::string normalized =
            check_path(raw, field, true, external, diagnostics);
        if (!normalized.empty()) {
            objects.add(normalized, raw, field, diagnostics);
        }
    }
}

Diagnostics validate_multi_target_structural(const MultiTargetProject& project,
                                             std::string_view root) {
    Diagnostics diagnostics;
    if (project.version != kMultiTargetProjectFormatVersion) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            project.version == kProjectFormatVersion
                ? "a version-2 single-target model is not a multi-target "
                  "document; use validate_project()"
                : "project version " + std::to_string(project.version) +
                      " is not supported; this host writes multi-target "
                      "version " +
                      std::to_string(kMultiTargetProjectFormatVersion));
    }
    if (project.targets.empty()) {
        diagnostics.add_error(
            DiagnosticCode::NoTargets, "targets",
            "a multi-target project needs at least one target profile (" +
                target_ids_text() + ")");
    }

    std::map<std::string, std::string> first_spelling;
    for (const auto& [id, profile] : project.targets) {
        (void)profile;
        const std::string lower = ascii_lower(id);
        const auto inserted = first_spelling.emplace(lower, id);
        if (!inserted.second && inserted.first->second != id) {
            diagnostics.add_error(
                DiagnosticCode::DuplicateTarget, join_field("targets", id),
                "target \"" + id + "\" duplicates target \"" +
                    inserted.first->second + "\"");
        }
        if (!is_target_id(id)) {
            diagnostics.add_error(
                DiagnosticCode::InvalidTarget, join_field("targets", id),
                "unknown target \"" + id + "\"; a project target must be " +
                    target_ids_text());
        }
    }

    ExternalPaths base;
    base.has_root = !root.empty();
    if (base.has_root) {
        std::error_code code;
        fs::path absolute = fs::absolute(fs::path(std::string(root)), code);
        if (code) {
            absolute = fs::path(std::string(root));
        }
        base.root = absolute.lexically_normal();
    }
    ExternalPaths external;
    collect_external_paths(project.external, base, external, diagnostics);

    check_path(project.build_root, "build_root", false, external, diagnostics);

    PathRegistry sources;
    for (std::size_t index = 0; index < project.sources.size(); ++index) {
        const std::string field = index_field("sources", index);
        const std::string& raw = project.sources[index];
        const std::string normalized =
            check_path(raw, field, true, external, diagnostics);
        if (!normalized.empty()) {
            sources.add(normalized, raw, field, diagnostics);
        }
    }

    for (const std::string& id : target_profile_ids(project)) {
        const TargetProfile& profile = project.targets.at(id);
        validate_target_profile_structural(profile, "targets." + id + ".",
                                           external, diagnostics);
    }

    validate_external_and_build(project.external, project.build, external,
                                diagnostics);
    return diagnostics;
}

void validate_multi_target_catalog(const MultiTargetProject& project,
                                   const TargetCatalogMap& catalogs,
                                   Diagnostics& diagnostics) {
    for (const std::string& id : target_profile_ids(project)) {
        const auto found = catalogs.find(id);
        if (found == catalogs.end() || found->second == nullptr) {
            continue;
        }
        const TargetCatalog& catalog = *found->second;
        if (catalog.target != id) {
            diagnostics.add_error(
                DiagnosticCode::TargetMismatch, join_field("targets", id),
                "the supplied catalog is for target \"" + catalog.target +
                    "\", not the profile for \"" + id + "\"");
            continue;
        }
        TargetResolutionResult resolved = resolve_target_project(project, id);
        if (!resolved.ok) {
            append_diagnostics(diagnostics, resolved.diagnostics);
            continue;
        }
        validate_v2_catalog(resolved.project, catalog, diagnostics,
                            "targets." + id + ".");
    }
}

// ---------------------------------------------------------------------------
// Writer helpers
// ---------------------------------------------------------------------------

std::string indent(int level) {
    return std::string(static_cast<std::size_t>(level) * 2, ' ');
}

std::string string_array_value(const std::vector<std::string>& values,
                               int value_level) {
    if (values.empty()) {
        return "[]";
    }
    std::string out = "[\n";
    for (std::size_t index = 0; index < values.size(); ++index) {
        out += indent(value_level + 1);
        out += quote_json(values[index]);
        out += index + 1 == values.size() ? "\n" : ",\n";
    }
    out += indent(value_level);
    out += "]";
    return out;
}

std::string join_object(const std::vector<std::string>& field_lines,
                        int value_level) {
    if (field_lines.empty()) {
        return "{}";
    }
    std::string out = "{\n";
    for (std::size_t index = 0; index < field_lines.size(); ++index) {
        out += field_lines[index];
        out += index + 1 == field_lines.size() ? "\n" : ",\n";
    }
    out += indent(value_level);
    out += "}";
    return out;
}

std::string join_array(const std::vector<std::string>& element_lines,
                       int value_level) {
    if (element_lines.empty()) {
        return "[]";
    }
    std::string out = "[\n";
    for (std::size_t index = 0; index < element_lines.size(); ++index) {
        out += element_lines[index];
        out += index + 1 == element_lines.size() ? "\n" : ",\n";
    }
    out += indent(value_level);
    out += "]";
    return out;
}

std::vector<std::string> ordered_selection_groups(const ProjectSelections& s) {
    static const std::vector<std::string> preferred = {"runtime", "libraries",
                                                      "kernel"};
    std::vector<std::string> ids;
    for (const std::string& id : preferred) {
        if (s.groups.find(id) != s.groups.end()) {
            ids.push_back(id);
        }
    }
    for (const auto& [id, value] : s.groups) {
        (void)value;
        if (std::find(preferred.begin(), preferred.end(), id) ==
            preferred.end()) {
            ids.push_back(id);
        }
    }
    return ids;
}

// One-of selections are a string, or null for an explicit "none"; many
// selections are an array. The array-vs-string shape comes from the catalog
// shape recorded in `many_groups` (or, without a catalog, from a multi-element
// heuristic).
std::string selections_value(const ProjectSelections& selections,
                             const TargetCatalog* catalog,
                             int value_level = 1) {
    std::vector<std::string> fields;
    for (const std::string& id : ordered_selection_groups(selections)) {
        const std::vector<std::string>& ids = selections.groups.at(id);
        const TargetCatalogGroup* group =
            catalog == nullptr ? nullptr : catalog->find_group(id);
        const bool many =
            group != nullptr
                ? group->selection == TargetCatalogSelection::Many
                : (selections.many_groups.count(id) != 0 || ids.size() > 1);
        std::string value;
        if (many) {
            value = string_array_value(ids, value_level + 1);
        } else if (ids.empty()) {
            value = "null";
        } else {
            value = quote_json(ids.front());
        }
        fields.push_back(indent(value_level + 1) + quote_json(id) + ": " +
                         value);
    }
    return join_object(fields, value_level);
}

std::string external_value(const std::vector<ExternalEntry>& entries) {
    std::vector<std::string> elements;
    for (const ExternalEntry& entry : entries) {
        std::vector<std::string> fields;
        fields.push_back(indent(3) + "\"path\": " + quote_json(entry.path));
        fields.push_back(indent(3) + "\"reason\": " + quote_json(entry.reason));
        elements.push_back(indent(2) + join_object(fields, 2));
    }
    return join_array(elements, 1);
}

std::string build_value(const ExternalBuild& build) {
    std::vector<std::string> fields;
    fields.push_back(indent(2) + "\"kind\": " +
                     quote_json(build.kind.empty() ? std::string("external")
                                                   : build.kind));
    fields.push_back(indent(2) + "\"command\": " +
                     string_array_value(build.command, 2));
    fields.push_back(indent(2) + "\"image\": " + quote_json(build.image));
    return join_object(fields, 1);
}

std::string v2_project_json(const Project& project, const TargetCatalog* catalog) {
    std::vector<std::string> fields;
    fields.push_back(indent(1) + "\"format\": \"krproj\"");
    fields.push_back(indent(1) + "\"version\": " +
                     std::to_string(project.version));
    fields.push_back(indent(1) + "\"target\": " + quote_json(project.target));
    fields.push_back(indent(1) + "\"name\": " + quote_json(project.name));
    fields.push_back(indent(1) + "\"description\": " +
                     quote_json(project.description));
    fields.push_back(indent(1) + "\"build_root\": " +
                     quote_json(resolve_build_root(project)));
    fields.push_back(indent(1) + "\"sources\": " +
                     string_array_value(project.sources, 1));
    fields.push_back(indent(1) + "\"optimization\": " +
                     quote_json(project.optimization.empty()
                                    ? std::string("-O2")
                                    : project.optimization));
    fields.push_back(indent(1) + "\"listings\": " +
                     (project.listings ? "true" : "false"));
    fields.push_back(indent(1) + "\"selections\": " +
                     selections_value(project.selections, catalog));
    fields.push_back(indent(1) + "\"output\": " + quote_json(project.output));
    fields.push_back(indent(1) + "\"entry\": " + quote_json(project.entry));
    fields.push_back(indent(1) + "\"base\": " + quote_json(project.base));
    fields.push_back(indent(1) + "\"far_calls\": " +
                     (project.far_calls ? "true" : "false"));
    fields.push_back(indent(1) + "\"include_paths\": " +
                     string_array_value(project.include_paths, 1));
    fields.push_back(indent(1) + "\"defines\": " +
                     string_array_value(project.defines, 1));
    fields.push_back(indent(1) + "\"custom_objects\": " +
                     string_array_value(project.custom_objects, 1));
    fields.push_back(indent(1) + "\"external\": " +
                     external_value(project.external));
    fields.push_back(indent(1) + "\"build\": " +
                     (project.build.has_value() ? build_value(*project.build)
                                                : std::string("null")));
    std::string out = "{\n";
    for (std::size_t index = 0; index < fields.size(); ++index) {
        out += fields[index];
        out += index + 1 == fields.size() ? "\n" : ",\n";
    }
    out += "}";
    return out;
}

std::string target_profile_value(const TargetProfile& profile, int value_level) {
    const std::string inner = indent(value_level + 1);
    std::vector<std::string> fields;
    fields.push_back(inner + "\"optimization\": " +
                     quote_json(profile.optimization.empty()
                                    ? std::string("-O2")
                                    : profile.optimization));
    fields.push_back(inner + "\"listings\": " +
                     (profile.listings ? "true" : "false"));
    fields.push_back(inner + "\"selections\": " +
                     selections_value(profile.selections, nullptr,
                                      value_level + 1));
    fields.push_back(inner + "\"output\": " + quote_json(profile.output));
    fields.push_back(inner + "\"entry\": " + quote_json(profile.entry));
    fields.push_back(inner + "\"base\": " + quote_json(profile.base));
    fields.push_back(inner + "\"far_calls\": " +
                     (profile.far_calls ? "true" : "false"));
    fields.push_back(inner + "\"include_paths\": " +
                     string_array_value(profile.include_paths,
                                        value_level + 1));
    fields.push_back(inner + "\"defines\": " +
                     string_array_value(profile.defines, value_level + 1));
    fields.push_back(inner + "\"custom_objects\": " +
                     string_array_value(profile.custom_objects,
                                        value_level + 1));
    return join_object(fields, value_level);
}

std::string targets_value(const MultiTargetProject& project) {
    std::vector<std::string> elements;
    for (const std::string& id : target_profile_ids(project)) {
        elements.push_back(indent(2) + quote_json(id) + ": " +
                           target_profile_value(project.targets.at(id), 2));
    }
    return join_object(elements, 1);
}

std::string multi_target_project_json(const MultiTargetProject& project) {
    std::vector<std::string> fields;
    fields.push_back(indent(1) + "\"format\": \"krproj\"");
    fields.push_back(indent(1) + "\"version\": " +
                     std::to_string(project.version));
    fields.push_back(indent(1) + "\"name\": " + quote_json(project.name));
    fields.push_back(indent(1) + "\"description\": " +
                     quote_json(project.description));
    fields.push_back(indent(1) + "\"build_root\": " +
                     quote_json(resolve_build_root(project)));
    fields.push_back(indent(1) + "\"sources\": " +
                     string_array_value(project.sources, 1));
    fields.push_back(indent(1) + "\"targets\": " + targets_value(project));
    fields.push_back(indent(1) + "\"external\": " +
                     external_value(project.external));
    fields.push_back(indent(1) + "\"build\": " +
                     (project.build.has_value() ? build_value(*project.build)
                                                : std::string("null")));
    return join_object(fields, 0);
}

// ---------------------------------------------------------------------------
// File I/O helpers
// ---------------------------------------------------------------------------

bool read_text_file(const std::string& path, std::string& text,
                    std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open " + path;
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(input),
                std::istreambuf_iterator<char>());
    if (input.bad()) {
        error = "cannot read " + path;
        return false;
    }
    // A checked-in file may carry an editor's UTF-8 byte-order mark; the schema
    // itself is plain UTF-8 without one.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEFU &&
        static_cast<unsigned char>(text[1]) == 0xBBU &&
        static_cast<unsigned char>(text[2]) == 0xBFU) {
        text.erase(0, 3);
    }
    return true;
}

bool write_text_file(const std::string& path, const std::string& text,
                     Diagnostics& diagnostics) {
    const fs::path file(path);
    std::error_code code;
    if (!file.parent_path().empty()) {
        fs::create_directories(file.parent_path(), code);
        if (code) {
            diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                                  "cannot create " +
                                      file.parent_path().generic_string());
            return false;
        }
    }
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    if (!output) {
        diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                              "cannot write " + path);
        return false;
    }
    output << text;
    output.flush();
    if (!output) {
        diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                              "write failed for " + path);
        return false;
    }
    return true;
}

std::vector<fs::path> project_files_in(const fs::path& directory) {
    std::vector<fs::path> files;
    std::error_code code;
    fs::directory_iterator iterator(directory, code);
    if (code) {
        return files;
    }
    for (; iterator != fs::directory_iterator(); iterator.increment(code)) {
        if (code) {
            return files;
        }
        std::error_code entry_code;
        const fs::path candidate = iterator->path();
        if (fs::is_regular_file(candidate, entry_code) && !entry_code &&
            candidate.has_filename() &&
            is_project_file_name(candidate.filename().generic_string())) {
            files.push_back(candidate);
        }
    }
    std::sort(files.begin(), files.end(),
              [](const fs::path& left, const fs::path& right) {
                  return left.filename().generic_string() <
                         right.filename().generic_string();
              });
    return files;
}

std::string project_file_names(const std::vector<fs::path>& files) {
    std::string names;
    for (std::size_t index = 0; index < files.size(); ++index) {
        if (index != 0) {
            names += ", ";
        }
        names += files[index].filename().generic_string();
    }
    return names;
}

fs::path absolute_portable(const std::string& path, bool& ok) {
    std::error_code code;
    fs::path absolute = fs::absolute(fs::path(path), code);
    ok = !code;
    if (code) {
        absolute = fs::path(path);
    }
    return absolute.lexically_normal();
}

bool path_points_to_same_file(const fs::path& left, const fs::path& right) {
    return path_text_equal(left.lexically_normal().generic_string(),
                           right.lexically_normal().generic_string());
}

// The one save path for both public overloads: extension/target agreement, the
// one-active-project-per-root rule, structural (+ catalog) validation, then the
// write. Nothing is written before every check has passed.
bool save_v2_project_file(const std::string& path, const Project& project,
                          const TargetCatalog* catalog,
                          Diagnostics& diagnostics) {
    bool absolute_ok = false;
    const fs::path absolute = absolute_portable(path, absolute_ok);
    if (!absolute_ok) {
        diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                              "cannot resolve \"" + path + "\"");
        return false;
    }
    const std::string name = absolute.filename().generic_string();
    if (!is_v2_project_file_name(name)) {
        diagnostics.add_error(
            DiagnosticCode::NotAProjectFile, "",
            "\"" + path +
                "\" is not a target project file (.kr32proj, .kr216proj or "
                ".kr232proj); legacy .krproj files are read-only");
        return false;
    }
    const std::string_view extension_target = target_for_project_extension(name);
    if (extension_target != project.target) {
        diagnostics.add_error(
            DiagnosticCode::TargetMismatch, "target",
            "document target \"" + project.target +
                "\" does not match the file extension of \"" + name +
                "\" (extension identifies target \"" +
                std::string(extension_target) + "\")");
        return false;
    }
    const fs::path parent = absolute.parent_path();
    const std::vector<fs::path> existing = project_files_in(parent);
    for (const fs::path& candidate : existing) {
        if (!path_text_equal(candidate.filename().generic_string(), name)) {
            diagnostics.add_error(
                DiagnosticCode::MultipleProjectFiles, "",
                "\"" + parent.generic_string() +
                    "\" already holds the project file \"" +
                    candidate.filename().generic_string() +
                    "\"; a root may hold exactly one active project");
            return false;
        }
    }
    if (catalog != nullptr) {
        // Omitted selections take the catalog defaults on the way out, so a
        // fresh draft (target + sources only) saves as a complete document and
        // the file matches what a reload yields.
        Project normalized = project;
        append_diagnostics(diagnostics,
                           apply_catalog_defaults(normalized, *catalog));
        if (diagnostics.has_errors()) {
            return false;
        }
        append_diagnostics(diagnostics,
                           validate_project(normalized, *catalog,
                                            parent.generic_string()));
        if (diagnostics.has_errors()) {
            return false;
        }
        return write_text_file(absolute.generic_string(),
                               project_to_json(normalized) + "\n", diagnostics);
    }
    append_diagnostics(diagnostics,
                       validate_project(project, parent.generic_string()));
    if (diagnostics.has_errors()) {
        return false;
    }
    return write_text_file(absolute.generic_string(),
                           project_to_json(project) + "\n", diagnostics);
}

// The one save path for both v3 overloads: `.krproj` extension, one active
// project per root, never overwrite a legacy v1 document, structural (+ catalog)
// validation, then the write. Nothing is written before every check has
// passed.
bool save_multi_target_project_file_impl(const std::string& path,
                                         const MultiTargetProject& project,
                                         const TargetCatalogMap* catalogs,
                                         Diagnostics& diagnostics) {
    bool absolute_ok = false;
    const fs::path absolute = absolute_portable(path, absolute_ok);
    if (!absolute_ok) {
        diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                              "cannot resolve \"" + path + "\"");
        return false;
    }
    const std::string name = absolute.filename().generic_string();
    if (!is_multi_target_project_file_name(name)) {
        diagnostics.add_error(
            DiagnosticCode::NotAProjectFile, "",
            "\"" + path +
                "\" is not a multi-target .krproj file; version-3 multi-target "
                "documents use the .krproj extension (target-extension files "
                "are single-target version 2)");
        return false;
    }
    const fs::path parent = absolute.parent_path();
    const std::vector<fs::path> existing = project_files_in(parent);
    for (const fs::path& candidate : existing) {
        if (!path_text_equal(candidate.filename().generic_string(), name)) {
            diagnostics.add_error(
                DiagnosticCode::MultipleProjectFiles, "",
                "\"" + parent.generic_string() +
                    "\" already holds the project file \"" +
                    candidate.filename().generic_string() +
                    "\"; a root may hold exactly one active project");
            return false;
        }
    }
    // A version-1 legacy document is read-only migration input: never
    // overwritten by a v3 save.
    {
        std::error_code code;
        if (fs::is_regular_file(absolute, code) && !code) {
            std::string text;
            std::string error;
            if (read_text_file(absolute.generic_string(), text, error)) {
                const std::optional<std::uint32_t> version =
                    project_document_version(text);
                if (version &&
                    *version == kLegacyProjectFormatVersion) {
                    diagnostics.add_error(
                        DiagnosticCode::LegacyProjectReadOnly, "",
                        "\"" + absolute.generic_string() +
                            "\" is a legacy version-1 document and is "
                            "read-only; convert it instead of overwriting it");
                    return false;
                }
            }
        }
    }
    MultiTargetProject normalized = project;
    if (catalogs != nullptr) {
        append_diagnostics(diagnostics,
                           apply_catalog_defaults(normalized, *catalogs));
        if (diagnostics.has_errors()) {
            return false;
        }
        append_diagnostics(
            diagnostics,
            validate_multi_target_project(normalized, *catalogs,
                                          parent.generic_string()));
    } else {
        append_diagnostics(
            diagnostics,
            validate_multi_target_project(normalized, parent.generic_string()));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    return write_text_file(absolute.generic_string(),
                           multi_target_project_to_json(normalized) + "\n",
                           diagnostics);
}

} // namespace

// ---------------------------------------------------------------------------
// Public: targets, extensions and levels
// ---------------------------------------------------------------------------

const std::vector<std::string>& target_ids() {
    static const std::vector<std::string> ids = {"kr32", "kr216", "kr232"};
    return ids;
}

bool is_target_id(std::string_view id) {
    const std::vector<std::string>& ids = target_ids();
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

std::string target_ids_text() {
    const std::vector<std::string>& ids = target_ids();
    std::string text;
    for (std::size_t index = 0; index < ids.size(); ++index) {
        if (index != 0) {
            text += index + 1 == ids.size() ? " or " : ", ";
        }
        text += ids[index];
    }
    return text;
}

std::string_view project_extension_for(std::string_view target_id) {
    if (target_id == "kr32") {
        return ".kr32proj";
    }
    if (target_id == "kr216") {
        return ".kr216proj";
    }
    if (target_id == "kr232") {
        return ".kr232proj";
    }
    return {};
}

std::string_view target_for_project_extension(std::string_view extension_or_name) {
    for (const std::string& id : target_ids()) {
        const std::string_view extension = project_extension_for(id);
        if (!extension.empty() && ends_with_ignore_case(extension_or_name, extension)) {
            return id;
        }
    }
    return {};
}

bool is_v2_project_file_name(std::string_view file_name) {
    const std::string_view target = target_for_project_extension(file_name);
    if (target.empty()) {
        return false;
    }
    // A file must have a name before the extension (".kr232proj" alone is not a
    // project document).
    return file_name.size() > project_extension_for(target).size();
}

bool is_legacy_project_file_name(std::string_view file_name) {
    return file_name.size() > kLegacyProjectExtension.size() &&
           ends_with_ignore_case(file_name, kLegacyProjectExtension);
}

bool is_multi_target_project_file_name(std::string_view file_name) {
    return file_name.size() > kMultiTargetProjectExtension.size() &&
           ends_with_ignore_case(file_name, kMultiTargetProjectExtension);
}

bool is_project_file_name(std::string_view file_name) {
    return is_v2_project_file_name(file_name) ||
           is_legacy_project_file_name(file_name);
}

std::string project_file_name(std::string_view name, std::string_view target_id) {
    const std::string_view extension = project_extension_for(target_id);
    if (extension.empty()) {
        return {};
    }
    if (name.empty()) {
        name = kDefaultProjectName;
    }
    if (name.size() > extension.size() &&
        ends_with_ignore_case(name, extension)) {
        return std::string(name);
    }
    return std::string(name) + std::string(extension);
}

std::string multi_target_project_file_name(std::string_view name) {
    if (name.empty()) {
        name = kDefaultProjectName;
    }
    if (name.size() > kMultiTargetProjectExtension.size() &&
        ends_with_ignore_case(name, kMultiTargetProjectExtension)) {
        return std::string(name);
    }
    return std::string(name) + std::string(kMultiTargetProjectExtension);
}

std::optional<std::uint32_t> project_document_version(std::string_view json) {
    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error) ||
        root.type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json* version = json_field(root, "version");
    if (version == nullptr || version->type != Json::Type::Integer ||
        version->integer < 0 ||
        version->integer > static_cast<long long>(UINT32_MAX)) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(version->integer);
}

std::string resolve_project_file(std::string_view root, std::string_view name,
                                 std::string_view target_id) {
    const std::string file_name = project_file_name(name, target_id);
    if (file_name.empty()) {
        return {};
    }
    return resolve_relative_path(root, file_name);
}

std::string resolve_project_file(const Project& project, std::string_view root) {
    return resolve_project_file(root, resolve_name(project, root),
                                project.target);
}

const std::vector<std::string>& optimization_levels() {
    static const std::vector<std::string> levels = {"-O0", "-O1", "-O2", "-Os"};
    return levels;
}

bool is_optimization_level(std::string_view level) {
    const std::vector<std::string>& levels = optimization_levels();
    return std::find(levels.begin(), levels.end(), level) != levels.end();
}

// ---------------------------------------------------------------------------
// Public: diagnostics
// ---------------------------------------------------------------------------

std::string_view diagnostic_code_name(DiagnosticCode code) {
    switch (code) {
    case DiagnosticCode::JsonInvalid: return "json_invalid";
    case DiagnosticCode::RootNotObject: return "root_not_object";
    case DiagnosticCode::MissingField: return "missing_field";
    case DiagnosticCode::WrongType: return "wrong_type";
    case DiagnosticCode::UnknownField: return "unknown_field";
    case DiagnosticCode::UnsupportedFormat: return "unsupported_format";
    case DiagnosticCode::UnsupportedVersion: return "unsupported_version";
    case DiagnosticCode::RootNotFound: return "root_not_found";
    case DiagnosticCode::NotAProjectFile: return "not_a_project_file";
    case DiagnosticCode::ProjectFileNotFound: return "project_file_not_found";
    case DiagnosticCode::MultipleProjectFiles: return "multiple_project_files";
    case DiagnosticCode::UnreadableFile: return "unreadable_file";
    case DiagnosticCode::UnwritableFile: return "unwritable_file";
    case DiagnosticCode::FileExists: return "file_exists";
    case DiagnosticCode::NoTargets: return "no_targets";
    case DiagnosticCode::InvalidTarget: return "invalid_target";
    case DiagnosticCode::DuplicateTarget: return "duplicate_target";
    case DiagnosticCode::TargetMismatch: return "target_mismatch";
    case DiagnosticCode::InvalidOptimization: return "invalid_optimization";
    case DiagnosticCode::InvalidValue: return "invalid_value";
    case DiagnosticCode::InvalidDefine: return "invalid_define";
    case DiagnosticCode::InvalidBuildKind: return "invalid_build_kind";
    case DiagnosticCode::InvalidBuildCommand: return "invalid_build_command";
    case DiagnosticCode::UnknownPlaceholder: return "unknown_placeholder";
    case DiagnosticCode::UnknownSelection: return "unknown_selection";
    case DiagnosticCode::MissingSelection: return "missing_selection";
    case DiagnosticCode::SelectionNotAllowed: return "selection_not_allowed";
    case DiagnosticCode::DuplicateSelection: return "duplicate_selection";
    case DiagnosticCode::InvalidSelection: return "invalid_selection";
    case DiagnosticCode::Conflict: return "conflict";
    case DiagnosticCode::ListingsUnsupported: return "listings_unsupported";
    case DiagnosticCode::InvalidPath: return "invalid_path";
    case DiagnosticCode::AbsolutePath: return "absolute_path";
    case DiagnosticCode::PathEscapesRoot: return "path_escapes_root";
    case DiagnosticCode::DuplicatePath: return "duplicate_path";
    case DiagnosticCode::UnsupportedSourceExtension:
        return "unsupported_source_extension";
    case DiagnosticCode::ExternalReasonMissing: return "external_reason_missing";
    case DiagnosticCode::ExternalInsideRoot: return "external_inside_root";
    case DiagnosticCode::ExternalPathUsed: return "external_path_used";
    case DiagnosticCode::LegacyTargetsDropped: return "legacy_targets_dropped";
    case DiagnosticCode::LegacyManualObjects: return "legacy_manual_objects";
    case DiagnosticCode::LegacyProjectReadOnly: return "legacy_project_read_only";
    case DiagnosticCode::RetargetReset: return "retarget_reset";
    }
    return "unknown";
}

std::string format_diagnostic(const Diagnostic& diagnostic) {
    if (diagnostic.field.empty()) {
        return diagnostic.message;
    }
    return diagnostic.field + ": " + diagnostic.message;
}

void Diagnostics::add_error(DiagnosticCode code, std::string field,
                            std::string message) {
    items.push_back(Diagnostic{DiagnosticSeverity::Error, code, std::move(field),
                               std::move(message)});
}

void Diagnostics::add_warning(DiagnosticCode code, std::string field,
                              std::string message) {
    items.push_back(Diagnostic{DiagnosticSeverity::Warning, code,
                               std::move(field), std::move(message)});
}

bool Diagnostics::has_errors() const {
    return std::any_of(items.begin(), items.end(), [](const Diagnostic& item) {
        return item.severity == DiagnosticSeverity::Error;
    });
}

bool Diagnostics::contains(DiagnosticCode code) const {
    return std::any_of(items.begin(), items.end(), [code](const Diagnostic& item) {
        return item.code == code;
    });
}

std::size_t Diagnostics::error_count() const {
    return static_cast<std::size_t>(std::count_if(
        items.begin(), items.end(), [](const Diagnostic& item) {
            return item.severity == DiagnosticSeverity::Error;
        }));
}

std::size_t Diagnostics::warning_count() const {
    return static_cast<std::size_t>(std::count_if(
        items.begin(), items.end(), [](const Diagnostic& item) {
            return item.severity == DiagnosticSeverity::Warning;
        }));
}

// ---------------------------------------------------------------------------
// Public: selections helpers
// ---------------------------------------------------------------------------

bool ProjectSelections::has_group(std::string_view group_id) const {
    return groups.find(std::string(group_id)) != groups.end();
}

std::vector<std::string> ProjectSelections::for_group(
    std::string_view group_id) const {
    const auto found = groups.find(std::string(group_id));
    return found == groups.end() ? std::vector<std::string>{} : found->second;
}

std::string ProjectSelections::single(std::string_view group_id) const {
    const auto found = groups.find(std::string(group_id));
    if (found == groups.end() || found->second.empty()) {
        return {};
    }
    return found->second.front();
}

void ProjectSelections::set(std::string_view group_id,
                            std::vector<std::string> item_ids) {
    groups[std::string(group_id)] = std::move(item_ids);
}

void ProjectSelections::set_single(std::string_view group_id,
                                   std::string_view item_id) {
    groups[std::string(group_id)] = {std::string(item_id)};
}

void ProjectSelections::clear_group(std::string_view group_id) {
    groups.erase(std::string(group_id));
}

// ---------------------------------------------------------------------------
// Public: defaults and artifact resolution
// ---------------------------------------------------------------------------

namespace {

std::string resolve_name_text(std::string_view name, std::string_view root) {
    if (!name.empty()) {
        return std::string(name);
    }
    if (!root.empty()) {
        const std::string leaf =
            fs::path(std::string(root)).filename().generic_string();
        if (!leaf.empty()) {
            return leaf;
        }
    }
    return "project";
}

std::string resolve_build_root_text(std::string_view build_root) {
    if (build_root.empty()) {
        return std::string(kDefaultBuildRoot);
    }
    const std::string normalized = normalize_relative_path(build_root);
    return normalized.empty() ? std::string(kDefaultBuildRoot) : normalized;
}

} // namespace

std::string resolve_name(const Project& project, std::string_view root) {
    return resolve_name_text(project.name, root);
}

std::string resolve_build_root(const Project& project) {
    return resolve_build_root_text(project.build_root);
}

std::string resolve_name(const MultiTargetProject& project,
                         std::string_view root) {
    return resolve_name_text(project.name, root);
}

std::string resolve_build_root(const MultiTargetProject& project) {
    return resolve_build_root_text(project.build_root);
}

std::string resolve_project_file(const MultiTargetProject& project,
                                 std::string_view root) {
    return resolve_relative_path(
        root, multi_target_project_file_name(resolve_name(project, root)));
}

std::string resolve_output(const Project& project, std::string_view root) {
    if (!project.output.empty()) {
        return project.output;
    }
    if (project.target.empty()) {
        return {};
    }
    return resolve_build_root(project) + "/" + project.target + "/debug/" +
           resolve_name(project, root) + "." + project.target;
}

// ---------------------------------------------------------------------------
// Public: path helpers
// ---------------------------------------------------------------------------

bool is_absolute_path(std::string_view path) {
    if (path.empty()) {
        return false;
    }
    if (is_path_separator(path[0])) {
        return true;
    }
    // "C:" and "C:foo" are drive-qualified; project paths are never
    // drive-relative, and rejecting both keeps a document portable.
    if (path.size() >= 2 && path[1] == ':' &&
        ((path[0] >= 'a' && path[0] <= 'z') ||
         (path[0] >= 'A' && path[0] <= 'Z'))) {
        return true;
    }
    return false;
}

std::string normalize_relative_path(std::string_view path) {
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
    for (char ch : path) {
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
    std::string out;
    for (std::size_t index = 0; index < segments.size(); ++index) {
        if (index != 0) {
            out.push_back('/');
        }
        out += segments[index];
    }
    return out;
}

std::string resolve_relative_path(std::string_view root,
                                  std::string_view relative_path) {
    if (is_absolute_path(relative_path)) {
        return fs::path(std::string(relative_path))
            .lexically_normal()
            .generic_string();
    }
    fs::path joined{std::string(root)};
    const std::string normalized = normalize_relative_path(relative_path);
    if (!normalized.empty()) {
        joined /= fs::path(normalized);
    }
    return joined.lexically_normal().generic_string();
}

bool path_is_inside_root(std::string_view root,
                         std::string_view relative_path) {
    if (is_absolute_path(relative_path)) {
        if (root.empty()) {
            return false;
        }
        return path_is_under(fs::path(std::string(root)).lexically_normal(),
                             fs::path(std::string(relative_path))
                                 .lexically_normal());
    }
    const std::string normalized = normalize_relative_path(relative_path);
    if (normalized.empty()) {
        return true;  // the root itself
    }
    return !normalized_escapes_root(normalized);
}

// ---------------------------------------------------------------------------
// Public: catalog defaults, validation and retargeting
// ---------------------------------------------------------------------------

namespace {

void apply_catalog_defaults_to_selections(ProjectSelections& selections,
                                          const TargetCatalog& catalog) {
    // Older kr232 projects selected the user-mode runtime as the exclusive
    // "runtime": "user" item. The runtime is now a separate User runtime option
    // (default on) combined with standard/full; migrate that legacy spelling
    // in memory so existing projects keep building with the same user-mode
    // small runtime.
    if (catalog.target == "kr232" &&
        catalog.find_item("runtime", "user") == nullptr) {
        const auto runtime = selections.groups.find("runtime");
        if (runtime != selections.groups.end() && runtime->second.size() == 1 &&
            runtime->second.front() == "user") {
            runtime->second = {"standard"};
        }
    }
    for (const TargetCatalogGroup& group : catalog.groups) {
        if (group.selection == TargetCatalogSelection::Many) {
            selections.many_groups.insert(group.id);
        } else {
            selections.many_groups.erase(group.id);
        }
        if (selections.groups.find(group.id) != selections.groups.end()) {
            continue;
        }
        std::vector<std::string> ids;
        if (group.selection == TargetCatalogSelection::One) {
            if (const TargetCatalogItem* item = group.default_item()) {
                ids.push_back(item->id);
            }
        } else {
            for (const TargetCatalogItem* item : group.default_items()) {
                ids.push_back(item->id);
            }
        }
        if (!ids.empty()) {
            selections.groups.emplace(group.id, std::move(ids));
        }
    }
}

} // namespace

Diagnostics apply_catalog_defaults(Project& project, const TargetCatalog& catalog) {
    Diagnostics diagnostics;
    if (project.target != catalog.target) {
        diagnostics.add_error(
            DiagnosticCode::TargetMismatch, "target",
            "project target \"" + project.target +
                "\" does not match the supplied catalog, which is for \"" +
                catalog.target + "\"");
        return diagnostics;
    }
    apply_catalog_defaults_to_selections(project.selections, catalog);
    return diagnostics;
}

Diagnostics validate_project(const Project& project, std::string_view root) {
    return validate_v2_structural(project, root);
}

Diagnostics validate_project(const Project& project, const TargetCatalog& catalog,
                             std::string_view root) {
    Diagnostics diagnostics = validate_v2_structural(project, root);
    validate_v2_catalog(project, catalog, diagnostics);
    return diagnostics;
}

Diagnostics retarget_project(Project& project, const TargetCatalog& catalog) {
    Diagnostics diagnostics;
    if (!is_target_id(catalog.target)) {
        diagnostics.add_error(DiagnosticCode::InvalidTarget, "target",
                              "the catalog names unknown target \"" +
                                  catalog.target + "\"");
        return diagnostics;
    }
    if (project.target == catalog.target) {
        append_diagnostics(diagnostics, apply_catalog_defaults(project, catalog));
        append_diagnostics(diagnostics, validate_project(project, catalog, {}));
        return diagnostics;
    }

    const std::string previous_target = project.target;
    project.target = catalog.target;
    project.selections.many_groups.clear();

    if (project.optimization.empty() ||
        !catalog.supports_optimization(project.optimization)) {
        diagnostics.add_warning(
            DiagnosticCode::RetargetReset, "optimization",
            "optimization \"" + project.optimization +
                "\" is not offered by target " + catalog.target +
                "; reset to \"" + catalog.default_optimization + "\"");
        project.optimization = catalog.default_optimization;
    }
    if (project.listings && !catalog.supports_listings) {
        diagnostics.add_warning(DiagnosticCode::RetargetReset, "listings",
                                "target " + catalog.target +
                                    " does not support listings; listings "
                                    "turned off");
        project.listings = false;
    }

    std::map<std::string, std::vector<std::string>> next;
    for (const auto& [group_id, ids] : project.selections.groups) {
        if (catalog.find_group(group_id) == nullptr) {
            diagnostics.add_warning(
                DiagnosticCode::RetargetReset,
                join_field("selections", group_id),
                "selection group \"" + group_id + "\" does not exist for target " +
                    catalog.target + " (" + previous_target +
                    " selection dropped: " + [&ids]() {
                        std::string text;
                        for (const std::string& id : ids) {
                            if (!text.empty()) {
                                text += ", ";
                            }
                            text += id;
                        }
                        return text;
                    }() +
                    ")");
        }
    }
    for (const TargetCatalogGroup& group : catalog.groups) {
        const auto found = project.selections.groups.find(group.id);
        if (found == project.selections.groups.end()) {
            continue;
        }
        std::vector<std::string> kept;
        std::vector<std::string> dropped;
        for (const std::string& id : found->second) {
            if (group.find_item(id) != nullptr) {
                kept.push_back(id);
            } else {
                dropped.push_back(id);
            }
        }
        if (group.selection == TargetCatalogSelection::One && kept.size() > 1) {
            dropped.insert(dropped.end(), kept.begin() + 1, kept.end());
            kept.resize(1);
        }
        if (!dropped.empty()) {
            std::string dropped_text;
            for (const std::string& id : dropped) {
                if (!dropped_text.empty()) {
                    dropped_text += ", ";
                }
                dropped_text += id;
            }
            diagnostics.add_warning(
                DiagnosticCode::RetargetReset,
                join_field("selections", group.id),
                "items not offered by target " + catalog.target + " dropped: " +
                    dropped_text);
        }
        if (!kept.empty()) {
            next[group.id] = std::move(kept);
            continue;
        }
        // The selection is empty (an explicit none, or every item was dropped).
        std::vector<std::string> defaults;
        if (group.selection == TargetCatalogSelection::One) {
            if (const TargetCatalogItem* item = group.default_item()) {
                defaults.push_back(item->id);
            }
        } else {
            for (const TargetCatalogItem* item : group.default_items()) {
                defaults.push_back(item->id);
            }
        }
        if (!found->second.empty() && !defaults.empty()) {
            next[group.id] = std::move(defaults);
            continue;
        }
        if (group.selection == TargetCatalogSelection::Many || group.allow_none) {
            next[group.id] = {};
        } else if (!defaults.empty()) {
            next[group.id] = std::move(defaults);
        }
        // Otherwise the group is left absent; validation reports a required
        // group with no default as MissingSelection.
    }
    project.selections.groups = std::move(next);
    append_diagnostics(diagnostics, apply_catalog_defaults(project, catalog));
    append_diagnostics(diagnostics, validate_project(project, catalog, {}));
    return diagnostics;
}

// ---------------------------------------------------------------------------
// Public: multi-target resolution, defaults and validation
// ---------------------------------------------------------------------------

bool has_target_profile(const MultiTargetProject& project,
                        std::string_view target_id) {
    return project.targets.find(std::string(target_id)) != project.targets.end();
}

std::vector<std::string> target_profile_ids(const MultiTargetProject& project) {
    std::vector<std::string> ids;
    for (const std::string& id : target_ids()) {
        if (project.targets.find(id) != project.targets.end()) {
            ids.push_back(id);
        }
    }
    for (const auto& [id, profile] : project.targets) {
        (void)profile;
        if (!is_target_id(id)) {
            ids.push_back(id);
        }
    }
    return ids;
}

TargetResolutionResult resolve_target_project(const MultiTargetProject& project,
                                              std::string_view target) {
    TargetResolutionResult result;
    if (!is_target_id(target)) {
        result.diagnostics.add_error(
            DiagnosticCode::InvalidTarget, "target",
            "unknown target \"" + std::string(target) +
                "\"; a project target must be " + target_ids_text());
        return result;
    }
    const auto found = project.targets.find(std::string(target));
    if (found == project.targets.end()) {
        std::string profiled;
        for (const std::string& id : target_profile_ids(project)) {
            if (!profiled.empty()) {
                profiled += ", ";
            }
            profiled += id;
        }
        result.diagnostics.add_error(
            DiagnosticCode::InvalidTarget, "target",
            "target \"" + std::string(target) +
                "\" has no profile in this multi-target project (profiled "
                "targets: " +
                (profiled.empty() ? std::string("none") : profiled) + ")");
        return result;
    }
    const TargetProfile& profile = found->second;
    Project resolved;
    resolved.version = kProjectFormatVersion;
    resolved.target = std::string(target);
    resolved.name = project.name;
    resolved.description = project.description;
    resolved.build_root = project.build_root;
    resolved.sources = project.sources;
    resolved.optimization = profile.optimization;
    resolved.listings = profile.listings;
    resolved.selections = profile.selections;
    resolved.custom_objects = profile.custom_objects;
    resolved.output = profile.output;
    resolved.entry = profile.entry;
    resolved.base = profile.base;
    resolved.far_calls = profile.far_calls;
    resolved.include_paths = profile.include_paths;
    resolved.defines = profile.defines;
    resolved.external = project.external;
    resolved.build = project.build;
    result.project = std::move(resolved);
    result.ok = true;
    return result;
}

std::string choose_target_profile(const MultiTargetProject& project,
                                  std::string_view required,
                                  std::string_view preferred,
                                  std::string* error) {
    const std::vector<std::string> available = target_profile_ids(project);
    std::string listed;
    for (const std::string& id : available) {
        if (!listed.empty()) {
            listed += ", ";
        }
        listed += id;
    }
    if (listed.empty()) {
        listed = "none";
    }
    if (!required.empty()) {
        if (!has_target_profile(project, required)) {
            const std::string message =
                "target \"" + std::string(required) +
                "\" has no profile in this multi-target project (profiles: " +
                listed + ")";
            if (error != nullptr) {
                *error = message;
            }
            return {};
        }
        return std::string(required);
    }
    if (!preferred.empty() && has_target_profile(project, preferred)) {
        return std::string(preferred);
    }
    if (available.empty()) {
        if (error != nullptr) {
            *error = "the multi-target project has no target profiles";
        }
        return {};
    }
    return available.front();
}

TargetProfile target_profile_from_project(const Project& project) {
    TargetProfile profile;
    profile.optimization = project.optimization;
    profile.listings = project.listings;
    profile.selections = project.selections;
    profile.output = project.output;
    profile.entry = project.entry;
    profile.base = project.base;
    profile.far_calls = project.far_calls;
    profile.include_paths = project.include_paths;
    profile.defines = project.defines;
    profile.custom_objects = project.custom_objects;
    return profile;
}

MultiTargetProject multi_target_from_project(const Project& project) {
    MultiTargetProject multi;
    multi.version = kMultiTargetProjectFormatVersion;
    multi.name = project.name;
    multi.description = project.description;
    multi.build_root = project.build_root;
    multi.sources = project.sources;
    multi.external = project.external;
    multi.build = project.build;
    if (!project.target.empty()) {
        multi.targets.emplace(project.target,
                              target_profile_from_project(project));
    }
    return multi;
}

Diagnostics apply_catalog_defaults(MultiTargetProject& project,
                                   const TargetCatalogMap& catalogs) {
    Diagnostics diagnostics;
    for (const std::string& id : target_profile_ids(project)) {
        const auto found = catalogs.find(id);
        if (found == catalogs.end() || found->second == nullptr) {
            continue;
        }
        const TargetCatalog& catalog = *found->second;
        if (catalog.target != id) {
            diagnostics.add_error(
                DiagnosticCode::TargetMismatch, join_field("targets", id),
                "the supplied catalog is for target \"" + catalog.target +
                    "\", not the profile for \"" + id + "\"");
            continue;
        }
        apply_catalog_defaults_to_selections(project.targets.at(id).selections,
                                             catalog);
    }
    return diagnostics;
}

Diagnostics validate_multi_target_project(const MultiTargetProject& project,
                                           std::string_view root) {
    return validate_multi_target_structural(project, root);
}

Diagnostics validate_multi_target_project(const MultiTargetProject& project,
                                           const TargetCatalogMap& catalogs,
                                           std::string_view root) {
    Diagnostics diagnostics = validate_multi_target_structural(project, root);
    validate_multi_target_catalog(project, catalogs, diagnostics);
    return diagnostics;
}

// ---------------------------------------------------------------------------
// Public: JSON document
// ---------------------------------------------------------------------------

std::string project_to_json(const Project& project) {
    return v2_project_json(project, nullptr);
}

bool project_from_json(std::string_view json, Project& project,
                       Diagnostics& diagnostics) {
    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error)) {
        diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                              "invalid JSON: " + error);
        return false;
    }
    Project parsed;
    parse_project_document(root, parsed, diagnostics);
    if (!diagnostics.has_errors()) {
        append_diagnostics(diagnostics, validate_project(parsed));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    project = std::move(parsed);
    return true;
}

bool project_from_json(std::string_view json, const TargetCatalog& catalog,
                       Project& project, Diagnostics& diagnostics) {
    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error)) {
        diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                              "invalid JSON: " + error);
        return false;
    }
    Project parsed;
    parse_project_document(root, parsed, diagnostics);
    if (diagnostics.has_errors()) {
        return false;
    }
    append_diagnostics(diagnostics, apply_catalog_defaults(parsed, catalog));
    if (!diagnostics.has_errors()) {
        append_diagnostics(diagnostics, validate_project(parsed, catalog, {}));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    project = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// Public: multi-target JSON document
// ---------------------------------------------------------------------------

std::string multi_target_project_to_json(const MultiTargetProject& project) {
    return multi_target_project_json(project);
}

bool multi_target_project_from_json(std::string_view json,
                                    MultiTargetProject& project,
                                    Diagnostics& diagnostics) {
    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error)) {
        diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                              "invalid JSON: " + error);
        return false;
    }
    MultiTargetProject parsed;
    parse_multi_target_document(root, parsed, diagnostics);
    if (!diagnostics.has_errors()) {
        append_diagnostics(diagnostics, validate_multi_target_project(parsed));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    project = std::move(parsed);
    return true;
}

bool multi_target_project_from_json(std::string_view json,
                                    const TargetCatalogMap& catalogs,
                                    MultiTargetProject& project,
                                    Diagnostics& diagnostics) {
    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error)) {
        diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                              "invalid JSON: " + error);
        return false;
    }
    MultiTargetProject parsed;
    parse_multi_target_document(root, parsed, diagnostics);
    if (diagnostics.has_errors()) {
        return false;
    }
    append_diagnostics(diagnostics, apply_catalog_defaults(parsed, catalogs));
    if (!diagnostics.has_errors()) {
        append_diagnostics(diagnostics,
                           validate_multi_target_project(parsed, catalogs));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    project = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// Public: legacy v1 namespace
// ---------------------------------------------------------------------------

namespace v1 {

bool project_from_json(std::string_view json, Project& project,
                       Diagnostics& diagnostics) {
    Json root;
    std::string error;
    if (!JsonParser(json).parse(root, error)) {
        diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                              "invalid JSON: " + error);
        return false;
    }
    Project parsed;
    parse_v1_document(root, parsed, diagnostics);
    if (!diagnostics.has_errors()) {
        append_diagnostics(diagnostics, validate_v1_project(parsed, {}));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    project = std::move(parsed);
    return true;
}

Diagnostics validate_project(const Project& project, std::string_view root) {
    return validate_v1_project(project, root);
}

} // namespace v1

std::vector<std::string> legacy_target_choices(const v1::Project& legacy) {
    std::vector<std::string> choices;
    for (const std::string& id : target_ids()) {
        if (legacy.targets.find(id) != legacy.targets.end()) {
            choices.push_back(id);
        }
    }
    return choices;
}

LegacyConversionResult convert_legacy_project(const v1::Project& legacy,
                                              const TargetCatalog& catalog,
                                              std::string_view target) {
    LegacyConversionResult result;
    if (!is_target_id(target)) {
        result.diagnostics.add_error(
            DiagnosticCode::InvalidTarget, "target",
            "unknown target \"" + std::string(target) +
                "\"; choose one of " + target_ids_text());
        return result;
    }
    const std::string selected(target);
    const auto profile_it = legacy.targets.find(selected);
    if (profile_it == legacy.targets.end()) {
        std::string enabled;
        for (const std::string& id : legacy_target_choices(legacy)) {
            if (!enabled.empty()) {
                enabled += ", ";
            }
            enabled += id;
        }
        result.diagnostics.add_error(
            DiagnosticCode::InvalidTarget, "target",
            "the legacy project does not enable target \"" + selected +
                "\" (enabled: " + (enabled.empty() ? std::string("none") : enabled) +
                ")");
        return result;
    }
    if (catalog.target != selected) {
        result.diagnostics.add_error(
            DiagnosticCode::TargetMismatch, "target",
            "the supplied catalog is for target \"" + catalog.target +
                "\", not the chosen \"" + selected + "\"");
        return result;
    }
    const v1::TargetProfile& profile = profile_it->second;

    Project converted;
    converted.version = kProjectFormatVersion;
    converted.target = selected;
    converted.name = legacy.name;
    converted.description = legacy.description;
    converted.build_root =
        legacy.build_root.empty() ? std::string(kDefaultBuildRoot)
                                  : legacy.build_root;

    // Flatten sources: shared list minus exclusions, then target additions.
    std::set<std::string> excluded;
    for (const std::string& raw : profile.sources.exclude) {
        const std::string normalized = normalize_relative_path(raw);
        if (!normalized.empty()) {
            excluded.insert(normalized);
        }
    }
    std::set<std::string> seen_sources;
    const auto add_source = [&](const std::string& raw) {
        const std::string normalized = normalize_relative_path(raw);
        if (normalized.empty() || excluded.count(normalized) != 0) {
            return;
        }
        if (!seen_sources.insert(path_key(normalized)).second) {
            return;
        }
        converted.sources.push_back(raw);
    };
    for (const std::string& source : legacy.sources) {
        add_source(source);
    }
    for (const std::string& addition : profile.sources.add) {
        add_source(addition);
    }

    converted.optimization = profile.optimization.empty() ? std::string("-O2")
                                                         : profile.optimization;
    if (!catalog.supports_optimization(converted.optimization)) {
        result.diagnostics.add_warning(
            DiagnosticCode::RetargetReset, "optimization",
            "legacy optimization \"" + converted.optimization +
                "\" is not offered by the " + catalog.target +
                " catalog; using \"" + catalog.default_optimization + "\"");
        converted.optimization = catalog.default_optimization;
    }
    // Converted v1 projects keep the old listing behaviour.
    converted.listings = true;
    converted.output = profile.output;
    converted.entry = profile.entry;
    converted.base = profile.base;
    converted.far_calls = profile.far_calls;
    converted.include_paths = profile.include_paths;
    converted.defines = profile.defines;

    append_diagnostics(result.diagnostics,
                       apply_catalog_defaults(converted, catalog));

    // Manual runtime/library objects are preserved in link order as custom
    // objects, with a warning each: the catalog runtime/libraries defaults are
    // still selected, so the conversion is lossy but never drops the objects.
    const auto append_manual = [&](const std::vector<std::string>& objects,
                                   std::string_view field,
                                   std::string_view what) {
        if (objects.empty()) {
            return;
        }
        std::string names;
        for (const std::string& object : objects) {
            if (!names.empty()) {
                names += ", ";
            }
            names += object;
            converted.custom_objects.push_back(object);
        }
        result.diagnostics.add_warning(
            DiagnosticCode::LegacyManualObjects, std::string(field),
            "manual " + std::string(what) + " objects were preserved as "
            "custom_objects with a warning (the catalog defaults are still "
            "selected): " + names);
    };
    if (profile.runtime == v1::AutoMode::Manual) {
        append_manual(profile.runtime_units,
                      "targets." + selected + ".runtime", "runtime");
    }
    if (profile.libraries == v1::AutoMode::Manual) {
        append_manual(profile.library_objects,
                      "targets." + selected + ".libraries", "library");
    }

    std::vector<std::string> dropped;
    for (const std::string& id : legacy_target_choices(legacy)) {
        if (id != selected) {
            dropped.push_back(id);
        }
    }
    if (!dropped.empty()) {
        std::string names;
        for (const std::string& id : dropped) {
            if (!names.empty()) {
                names += ", ";
            }
            names += id;
        }
        result.diagnostics.add_warning(
            DiagnosticCode::LegacyTargetsDropped, "targets",
            "other targets were dropped in the single-target conversion (" +
                names + "); only \"" + selected + "\" was kept");
    }

    converted.external = legacy.external;
    converted.build = legacy.build;

    append_diagnostics(result.diagnostics,
                       validate_project(converted, catalog, {}));
    if (result.diagnostics.has_errors()) {
        return result;
    }
    result.project = std::move(converted);
    result.ok = true;
    return result;
}

// ---------------------------------------------------------------------------
// Public: discovery, load and save
// ---------------------------------------------------------------------------

DiscoveryResult discover_project(std::string_view root_or_file) {
    DiscoveryResult result;
    if (root_or_file.empty()) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "the project root must not be empty");
        return result;
    }
    bool absolute_ok = false;
    const fs::path absolute =
        absolute_portable(std::string(root_or_file), absolute_ok);
    if (!absolute_ok) {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotFound, "",
            "cannot resolve \"" + std::string(root_or_file) + "\"");
        return result;
    }
    std::error_code code;
    const bool is_file = fs::is_regular_file(absolute, code) && !code;
    code.clear();
    const bool is_directory = fs::is_directory(absolute, code) && !code;

    fs::path root;
    fs::path explicit_file;
    if (is_file) {
        const std::string name = absolute.filename().generic_string();
        if (!is_project_file_name(name)) {
            result.diagnostics.add_error(
                DiagnosticCode::NotAProjectFile, "",
                "\"" + absolute.generic_string() +
                    "\" is not a project file (.kr32proj, .kr216proj, .kr232proj "
                    "or legacy .krproj)");
            return result;
        }
        explicit_file = absolute;
        root = absolute.parent_path();
    } else if (is_directory) {
        root = absolute;
    } else {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotFound, "",
            "\"" + absolute.generic_string() +
                "\" is not an existing directory or project file");
        return result;
    }

    const std::vector<fs::path> files = project_files_in(root);
    std::vector<fs::path> target_files;
    std::vector<fs::path> legacy_files;
    std::vector<fs::path> multi_files;
    const auto sniff_version = [](const fs::path& file) -> std::uint32_t {
        std::string text;
        std::string error;
        if (!read_text_file(file.generic_string(), text, error)) {
            return 0;
        }
        const std::optional<std::uint32_t> version =
            project_document_version(text);
        return version ? *version : 0;
    };
    for (const fs::path& file : files) {
        const std::string name = file.filename().generic_string();
        if (is_v2_project_file_name(name)) {
            target_files.push_back(file);
        } else if (is_multi_target_project_file_name(name)) {
            // `.krproj` is shared by legacy v1 and multi-target v3: the
            // document's version decides which slot it belongs to. Anything
            // else (unreadable, malformed or wrong-version) stays in the
            // legacy slot so the loader can report the precise problem.
            if (sniff_version(file) == kMultiTargetProjectFormatVersion) {
                multi_files.push_back(file);
            } else {
                legacy_files.push_back(file);
            }
        }
    }
    std::vector<fs::path> active_files = target_files;
    active_files.insert(active_files.end(), multi_files.begin(), multi_files.end());
    std::sort(active_files.begin(), active_files.end(),
              [](const fs::path& left, const fs::path& right) {
                  return left.filename().generic_string() <
                         right.filename().generic_string();
              });
    const auto in_files = [](const std::vector<fs::path>& list,
                             const fs::path& file) {
        return std::any_of(list.begin(), list.end(),
                           [&file](const fs::path& candidate) {
                               return path_points_to_same_file(candidate, file);
                           });
    };

    fs::path chosen;
    bool legacy = false;
    bool multi_target = false;
    if (!explicit_file.empty()) {
        const bool chosen_is_active =
            is_v2_project_file_name(explicit_file.filename().generic_string()) ||
            in_files(multi_files, explicit_file);
        if (chosen_is_active) {
            // An active project (v2 target file or v3 `.krproj`) may be opened
            // only while no other active project exists; legacy siblings are
            // left in place (the active project wins).
            std::vector<fs::path> others;
            for (const fs::path& file : active_files) {
                if (!path_points_to_same_file(file, explicit_file)) {
                    others.push_back(file);
                }
            }
            if (!others.empty()) {
                result.diagnostics.add_error(
                    DiagnosticCode::MultipleProjectFiles, "",
                    "\"" + root.generic_string() + "\" also holds " +
                        project_file_names(others) +
                        "; a root may hold exactly one active project");
                return result;
            }
            chosen = explicit_file;
            legacy = false;
            multi_target = in_files(multi_files, explicit_file);
        } else {
            // A legacy `.krproj` may be opened for migration only while no
            // active project exists; two legacy files are ambiguous.
            std::vector<fs::path> others;
            for (const fs::path& file : active_files) {
                others.push_back(file);
            }
            for (const fs::path& file : legacy_files) {
                if (!path_points_to_same_file(file, explicit_file)) {
                    others.push_back(file);
                }
            }
            if (!others.empty()) {
                result.diagnostics.add_error(
                    DiagnosticCode::MultipleProjectFiles, "",
                    "\"" + root.generic_string() + "\" also holds " +
                        project_file_names(others) +
                        "; a root may hold exactly one active project");
                return result;
            }
            chosen = explicit_file;
            legacy = true;
            multi_target = false;
        }
    } else if (!active_files.empty()) {
        if (active_files.size() > 1) {
            result.diagnostics.add_error(
                DiagnosticCode::MultipleProjectFiles, "",
                "\"" + root.generic_string() + "\" holds " +
                    std::to_string(active_files.size()) +
                    " active project files; a root may hold exactly one (" +
                    project_file_names(active_files) + ")");
            return result;
        }
        chosen = active_files.front();
        legacy = false;
        multi_target = in_files(multi_files, chosen);
    } else if (!legacy_files.empty()) {
        if (legacy_files.size() > 1) {
            result.diagnostics.add_error(
                DiagnosticCode::MultipleProjectFiles, "",
                "\"" + root.generic_string() + "\" holds " +
                    std::to_string(legacy_files.size()) +
                    " legacy project files; a root may hold exactly one (" +
                    project_file_names(legacy_files) + ")");
            return result;
        }
        chosen = legacy_files.front();
        legacy = true;
        multi_target = false;
    } else {
        result.diagnostics.add_error(
            DiagnosticCode::ProjectFileNotFound, "",
            "\"" + root.generic_string() + "\" has no project file (" +
                std::string(kLegacyProjectFileName) +
                " or <name>.<target>proj)");
        return result;
    }

    result.location.root = root.generic_string();
    result.location.file = chosen.generic_string();
    result.legacy = legacy;
    result.multi_target = multi_target;
    result.ok = true;
    return result;
}

LoadResult load_project(std::string_view root_or_file,
                        const TargetCatalog* catalog,
                        std::string_view target) {
    LoadResult result;
    DiscoveryResult discovery = discover_project(root_or_file);
    append_diagnostics(result.diagnostics, discovery.diagnostics);
    if (!discovery.ok) {
        return result;
    }
    result.location = discovery.location;
    result.multi_target = discovery.multi_target;

    std::string text;
    std::string error;
    if (!read_text_file(result.location.file, text, error)) {
        result.diagnostics.add_error(DiagnosticCode::UnreadableFile, "",
                                     error);
        return result;
    }
    Json root;
    if (!JsonParser(text).parse(root, error)) {
        result.diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                                     "invalid JSON: " + error);
        return result;
    }
    if (root.type != Json::Type::Object) {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotObject, "",
            std::string("the project document must be a JSON object, not ") +
                json_type_name(root.type));
        return result;
    }

    const Json* version = json_field(root, "version");
    const bool is_legacy_document =
        version != nullptr && version->type == Json::Type::Integer &&
        version->integer ==
            static_cast<long long>(kLegacyProjectFormatVersion);
    const bool is_multi_document =
        version != nullptr && version->type == Json::Type::Integer &&
        version->integer ==
            static_cast<long long>(kMultiTargetProjectFormatVersion);

    if (is_legacy_document) {
        v1::Project legacy;
        parse_v1_document(root, legacy, result.diagnostics);
        if (!result.diagnostics.has_errors()) {
            append_diagnostics(
                result.diagnostics,
                validate_v1_project(legacy, result.location.root));
        }
        if (result.diagnostics.has_errors()) {
            return result;
        }
        result.legacy = true;
        result.legacy_project = std::move(legacy);
        result.ok = true;
        return result;
    }

    const std::string file_name =
        fs::path(result.location.file).filename().generic_string();

    if (is_multi_document) {
        result.multi_target = true;
        if (!discovery.multi_target) {
            result.diagnostics.add_error(
                DiagnosticCode::UnsupportedVersion, "version",
                "project version 3 is a multi-target document and must use the "
                ".krproj extension; \"" +
                    file_name + "\" is a single-target project file");
            return result;
        }
        MultiTargetProject multi;
        parse_multi_target_document(root, multi, result.diagnostics);
        if (result.diagnostics.has_errors()) {
            return result;
        }
        result.multi_project = std::move(multi);
        append_diagnostics(
            result.diagnostics,
            validate_multi_target_project(result.multi_project,
                                          result.location.root));
        if (result.diagnostics.has_errors()) {
            return result;
        }
        if (target.empty()) {
            std::string profiled;
            for (const std::string& id :
                 target_profile_ids(result.multi_project)) {
                if (!profiled.empty()) {
                    profiled += ", ";
                }
                profiled += id;
            }
            result.diagnostics.add_error(
                DiagnosticCode::InvalidTarget, "target",
                "the multi-target project profiles " +
                    (profiled.empty() ? std::string("no targets") : profiled) +
                    "; choose a target to resolve it");
            return result;
        }
        TargetResolutionResult resolved =
            resolve_target_project(result.multi_project, target);
        append_diagnostics(result.diagnostics, resolved.diagnostics);
        if (result.diagnostics.has_errors()) {
            return result;
        }
        if (catalog != nullptr) {
            if (catalog->target != target) {
                result.diagnostics.add_error(
                    DiagnosticCode::TargetMismatch, "target",
                    "the supplied catalog is for target \"" + catalog->target +
                        "\", not the selected \"" + std::string(target) + "\"");
                return result;
            }
            TargetCatalogMap catalogs;
            catalogs.emplace(std::string(target), catalog);
            append_diagnostics(
                result.diagnostics,
                apply_catalog_defaults(result.multi_project, catalogs));
            if (!result.diagnostics.has_errors()) {
                append_diagnostics(
                    result.diagnostics,
                    validate_multi_target_project(result.multi_project, catalogs,
                                                  result.location.root));
            }
            if (result.diagnostics.has_errors()) {
                return result;
            }
            // Resolve again so the single-target view reflects the defaults
            // just applied to the selected profile.
            resolved = resolve_target_project(result.multi_project, target);
            append_diagnostics(result.diagnostics, resolved.diagnostics);
            if (!resolved.ok || result.diagnostics.has_errors()) {
                return result;
            }
        }
        result.project = std::move(resolved.project);
        result.ok = true;
        return result;
    }

    // Single-target version 2. A `.krproj` file that is neither legacy v1 nor
    // multi-target v3 is not a valid single-target document: version 2 requires
    // its target extension.
    if (discovery.legacy && version != nullptr &&
        version->type == Json::Type::Integer &&
        version->integer == static_cast<long long>(kProjectFormatVersion)) {
        result.diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version 2 is a single-target document and requires a "
            "target extension (.kr32proj, .kr216proj or .kr232proj); \"" +
                file_name + "\" is a .krproj file");
        return result;
    }

    Project parsed;
    parse_project_document(root, parsed, result.diagnostics);
    if (result.diagnostics.has_errors()) {
        return result;
    }
    if (!discovery.legacy) {
        const std::string_view extension_target =
            target_for_project_extension(file_name);
        if (extension_target.empty() || extension_target != parsed.target) {
            result.diagnostics.add_error(
                DiagnosticCode::TargetMismatch, "target",
                "document target \"" + parsed.target +
                    "\" does not match the file extension of \"" + file_name +
                    "\" (" +
                    (extension_target.empty()
                         ? std::string("not a target project extension")
                         : "extension identifies target \"" +
                               std::string(extension_target) + "\"") +
                    ")");
            return result;
        }
        if (!target.empty() && target != parsed.target) {
            result.diagnostics.add_error(
                DiagnosticCode::TargetMismatch, "target",
                "requested target \"" + std::string(target) +
                    "\" does not match the document target \"" +
                    parsed.target + "\"");
            return result;
        }
    }
    if (catalog != nullptr) {
        append_diagnostics(result.diagnostics,
                           apply_catalog_defaults(parsed, *catalog));
        if (!result.diagnostics.has_errors()) {
            append_diagnostics(
                result.diagnostics,
                validate_project(parsed, *catalog, result.location.root));
        }
    } else {
        append_diagnostics(
            result.diagnostics, validate_project(parsed, result.location.root));
    }
    if (result.diagnostics.has_errors()) {
        return result;
    }
    result.project = std::move(parsed);
    result.ok = true;
    return result;
}

MultiTargetLoadResult load_multi_target_project(
    std::string_view root_or_file, const TargetCatalogMap& catalogs) {
    MultiTargetLoadResult result;
    DiscoveryResult discovery = discover_project(root_or_file);
    append_diagnostics(result.diagnostics, discovery.diagnostics);
    if (!discovery.ok) {
        return result;
    }
    result.location = discovery.location;

    std::string text;
    std::string error;
    if (!read_text_file(result.location.file, text, error)) {
        result.diagnostics.add_error(DiagnosticCode::UnreadableFile, "",
                                     error);
        return result;
    }
    Json root;
    if (!JsonParser(text).parse(root, error)) {
        result.diagnostics.add_error(DiagnosticCode::JsonInvalid, "",
                                     "invalid JSON: " + error);
        return result;
    }
    if (root.type != Json::Type::Object) {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotObject, "",
            std::string("the project document must be a JSON object, not ") +
                json_type_name(root.type));
        return result;
    }

    MultiTargetProject parsed;
    parse_multi_target_document(root, parsed, result.diagnostics);
    if (result.diagnostics.has_errors()) {
        return result;
    }
    if (!discovery.multi_target) {
        const std::string file_name =
            fs::path(result.location.file).filename().generic_string();
        result.diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "a version-3 multi-target document must use the .krproj "
            "extension; \"" +
                file_name + "\" is not a multi-target project file");
        return result;
    }
    append_diagnostics(result.diagnostics,
                       apply_catalog_defaults(parsed, catalogs));
    if (!result.diagnostics.has_errors()) {
        append_diagnostics(
            result.diagnostics,
            validate_multi_target_project(parsed, catalogs,
                                          result.location.root));
    }
    if (result.diagnostics.has_errors()) {
        return result;
    }
    result.project = std::move(parsed);
    result.ok = true;
    return result;
}

bool save_project_file(const std::string& path, const Project& project,
                       Diagnostics& diagnostics) {
    return save_v2_project_file(path, project, nullptr, diagnostics);
}

bool save_project_file(const std::string& path, const Project& project,
                       const TargetCatalog& catalog, Diagnostics& diagnostics) {
    return save_v2_project_file(path, project, &catalog, diagnostics);
}

bool save_multi_target_project_file(const std::string& path,
                                    const MultiTargetProject& project,
                                    Diagnostics& diagnostics) {
    return save_multi_target_project_file_impl(path, project, nullptr,
                                               diagnostics);
}

bool save_multi_target_project_file(const std::string& path,
                                    const MultiTargetProject& project,
                                    const TargetCatalogMap& catalogs,
                                    Diagnostics& diagnostics) {
    return save_multi_target_project_file_impl(path, project, &catalogs,
                                               diagnostics);
}

std::string legacy_backup_path(std::string_view legacy_file) {
    return std::string(legacy_file) + ".bak";
}

LegacySaveResult save_converted_legacy_project(const std::string& legacy_file,
                                               const std::string& new_path,
                                               const Project& converted,
                                               const TargetCatalog& catalog) {
    LegacySaveResult result;
    bool legacy_ok = false;
    const fs::path legacy_absolute = absolute_portable(legacy_file, legacy_ok);
    if (!legacy_ok) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "cannot resolve \"" + legacy_file + "\"");
        return result;
    }
    bool new_ok = false;
    const fs::path new_absolute = absolute_portable(new_path, new_ok);
    if (!new_ok) {
        result.diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                                     "cannot resolve \"" + new_path + "\"");
        return result;
    }
    const std::string legacy_name =
        legacy_absolute.filename().generic_string();
    if (!is_legacy_project_file_name(legacy_name)) {
        result.diagnostics.add_error(
            DiagnosticCode::NotAProjectFile, "",
            "\"" + legacy_file +
                "\" is not a legacy .krproj project file");
        return result;
    }
    std::error_code code;
    if (!fs::is_regular_file(legacy_absolute, code) || code) {
        result.diagnostics.add_error(
            DiagnosticCode::ProjectFileNotFound, "",
            "legacy project file \"" + legacy_absolute.generic_string() +
                "\" does not exist");
        return result;
    }

    const std::string new_name = new_absolute.filename().generic_string();
    if (!is_v2_project_file_name(new_name)) {
        result.diagnostics.add_error(
            DiagnosticCode::NotAProjectFile, "",
            "\"" + new_path +
                "\" is not a target project file (.kr32proj, .kr216proj or "
                ".kr232proj)");
        return result;
    }
    const std::string_view extension_target =
        target_for_project_extension(new_name);
    if (extension_target != converted.target) {
        result.diagnostics.add_error(
            DiagnosticCode::TargetMismatch, "target",
            "document target \"" + converted.target +
                "\" does not match the file extension of \"" + new_name +
                "\" (extension identifies target \"" +
                std::string(extension_target) + "\")");
        return result;
    }
    const fs::path backup_absolute =
        fs::path(legacy_backup_path(legacy_absolute.generic_string()));
    result.backup_path = backup_absolute.generic_string();

    if (fs::exists(new_absolute, code) && !code) {
        result.diagnostics.add_error(
            DiagnosticCode::FileExists, "",
            "refusing to overwrite the existing project file \"" +
                new_absolute.generic_string() + "\"");
        return result;
    }
    code.clear();
    if (fs::exists(backup_absolute, code) && !code) {
        result.diagnostics.add_error(
            DiagnosticCode::FileExists, "",
            "refusing to overwrite the existing backup \"" +
                backup_absolute.generic_string() +
                "\"; move or remove it before converting");
        return result;
    }

    const fs::path parent = new_absolute.parent_path();
    const auto check_no_other_project = [&result](const fs::path& folder,
                                                  const fs::path& legacy,
                                                  const fs::path& destination) {
        const std::vector<fs::path> existing = project_files_in(folder);
        for (const fs::path& candidate : existing) {
            if (path_points_to_same_file(candidate, legacy) ||
                path_points_to_same_file(candidate, destination)) {
                continue;
            }
            result.diagnostics.add_error(
                DiagnosticCode::MultipleProjectFiles, "",
                "\"" + folder.generic_string() +
                    "\" already holds the project file \"" +
                    candidate.filename().generic_string() +
                    "\"; a root may hold exactly one active project");
            return false;
        }
        return true;
    };
    if (!check_no_other_project(parent, legacy_absolute, new_absolute)) {
        return result;
    }
    const fs::path legacy_parent = legacy_absolute.parent_path();
    if (!legacy_parent.empty() &&
        !path_points_to_same_file(legacy_parent, parent) &&
        !check_no_other_project(legacy_parent, legacy_absolute, new_absolute)) {
        return result;
    }

    Project normalized = converted;
    append_diagnostics(result.diagnostics,
                       apply_catalog_defaults(normalized, catalog));
    if (!result.diagnostics.has_errors()) {
        append_diagnostics(
            result.diagnostics,
            validate_project(normalized, catalog, parent.generic_string()));
    }
    if (result.diagnostics.has_errors()) {
        return result;
    }

    // Write the new v2 document first. Only after it exists does the legacy
    // file move aside, so a failed save leaves the legacy document (and any
    // recents pointing at it) untouched.
    if (!write_text_file(new_absolute.generic_string(),
                         project_to_json(normalized) + "\n",
                         result.diagnostics)) {
        std::error_code cleanup;
        fs::remove(new_absolute, cleanup);
        return result;
    }
    std::error_code rename_error;
    fs::rename(legacy_absolute, backup_absolute, rename_error);
    if (rename_error) {
        std::error_code cleanup;
        fs::remove(new_absolute, cleanup);
        result.diagnostics.add_error(
            DiagnosticCode::UnwritableFile, "",
            "cannot rename \"" + legacy_absolute.generic_string() + "\" to \"" +
                backup_absolute.generic_string() + "\": " +
                rename_error.message() + "; the new project file was removed");
        return result;
    }
    result.location.root = parent.generic_string();
    result.location.file = new_absolute.generic_string();
    result.ok = true;
    return result;
}

// ---------------------------------------------------------------------------
// Public: external build command
// ---------------------------------------------------------------------------

CommandResult expand_build_command(const std::vector<std::string>& command,
                                   const BuildToolchain& toolchain) {
    CommandResult result;
    if (command.empty()) {
        result.diagnostics.add_error(
            DiagnosticCode::InvalidBuildCommand, "build.command",
            "an external build needs a non-empty argv array");
        return result;
    }
    for (std::size_t index = 0; index < command.size(); ++index) {
        const std::string& argument = command[index];
        const std::string field = index_field("build.command", index);
        if (argument.empty()) {
            result.diagnostics.add_error(
                DiagnosticCode::InvalidBuildCommand, field,
                "a command argument must not be empty");
            continue;
        }
        if (has_control_char(argument)) {
            result.diagnostics.add_error(
                DiagnosticCode::InvalidBuildCommand, field,
                "a command argument contains a control character");
            continue;
        }
        std::string expanded;
        bool ok = true;
        for (std::size_t position = 0; position < argument.size();) {
            if (argument[position] != '<') {
                expanded.push_back(argument[position]);
                ++position;
                continue;
            }
            const std::size_t close = argument.find('>', position + 1);
            if (close == std::string::npos) {
                result.diagnostics.add_error(
                    DiagnosticCode::InvalidBuildCommand, field,
                    "unterminated placeholder in \"" + argument + "\"");
                ok = false;
                break;
            }
            const std::string name =
                argument.substr(position + 1, close - position - 1);
            const std::string* value = nullptr;
            if (name == "krc") {
                value = &toolchain.krc;
            } else if (name == "krld") {
                value = &toolchain.krld;
            } else if (name == "sysroot") {
                value = &toolchain.sysroot;
            }
            if (value == nullptr) {
                result.diagnostics.add_error(
                    DiagnosticCode::UnknownPlaceholder, field,
                    "unknown placeholder <" + name + "> in \"" + argument +
                        "\"; expected <krc>, <krld> or <sysroot>");
                ok = false;
                break;
            }
            expanded += *value;
            position = close + 1;
        }
        if (ok) {
            result.argv.push_back(std::move(expanded));
        }
    }
    result.ok = !result.diagnostics.has_errors();
    return result;
}

} // namespace krdbg::project
