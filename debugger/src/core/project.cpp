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

bool has_project_extension(std::string_view file_name) {
    return file_name.size() > kProjectExtension.size() &&
           ends_with_ignore_case(file_name, kProjectExtension);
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

    [[nodiscard]] std::string field_for(const std::string& normalized) const {
        const auto found = entries_.find(path_key(normalized));
        return found == entries_.end() ? std::string() : found->second;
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

void collect_external_paths(const Project& project, const ExternalPaths& base,
                            ExternalPaths& paths, Diagnostics& diagnostics) {
    paths.has_root = base.has_root;
    paths.root = base.root;
    PathRegistry registry;
    for (std::size_t index = 0; index < project.external.size(); ++index) {
        const ExternalEntry& entry = project.external[index];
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
            const fs::path absolute =
                fs::path(entry.path).lexically_normal();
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

bool parse_auto_or_list(const Json& value, AutoMode& mode,
                        std::vector<std::string>& list,
                        const std::string& field, Diagnostics& diagnostics) {
    if (value.type == Json::Type::String) {
        if (value.text == "auto") {
            mode = AutoMode::Auto;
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
        mode = AutoMode::Manual;
        return read_string_list(value, list, field, diagnostics);
    }
    diagnostics.add_error(DiagnosticCode::WrongType, field,
                          "must be \"auto\" or an array of project-relative paths");
    return false;
}

bool parse_target_sources(const Json& value, TargetSources& out,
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

bool parse_target_profile(const Json& value, TargetProfile& out,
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

void parse_external_entries(const Json& value, Project& project,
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
        project.external.push_back(std::move(entry));
    }
}

void parse_external_build(const Json& value, Project& project,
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
    project.build = std::move(build);
}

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
               static_cast<long long>(kProjectFormatVersion)) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(version->integer) +
                " is not supported; this host reads version " +
                std::to_string(kProjectFormatVersion));
    } else {
        project.version = kProjectFormatVersion;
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
        // Case variants name the same target. Detect them up front so the
        // second spelling reports DuplicateTarget, not a confusing InvalidTarget.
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
                parse_target_profile(value, ignored, field, diagnostics);
                continue;
            }
            if (!is_target_id(key)) {
                diagnostics.add_error(
                    DiagnosticCode::InvalidTarget, field,
                    "unknown target \"" + key + "\"; a project target must be " +
                        target_ids_text());
                TargetProfile ignored;
                parse_target_profile(value, ignored, field, diagnostics);
                continue;
            }
            TargetProfile profile = default_target_profile(key);
            parse_target_profile(value, profile, field, diagnostics);
            project.targets.emplace(key, std::move(profile));
        }
    }

    if (const Json* external = json_field(root, "external")) {
        parse_external_entries(*external, project, diagnostics);
    }
    if (const Json* build = json_field(root, "build")) {
        parse_external_build(*build, project, diagnostics);
    }
}

// ---------------------------------------------------------------------------
// Value and path validation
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

void validate_target_profile(const TargetProfile& profile,
                             const std::string& field,
                             const PathRegistry& shared_sources,
                             const ExternalPaths& external,
                             Diagnostics& diagnostics) {
    if (!profile.output.empty()) {
        check_path(profile.output, field + ".output", false, external,
                   diagnostics);
    }
    if (!is_optimization_level(profile.optimization)) {
        diagnostics.add_error(
            DiagnosticCode::InvalidOptimization, field + ".optimization",
            "unsupported optimization \"" + profile.optimization +
                "\"; the project schema accepts -O0, -O1 or -O2");
    }
    if (!profile.entry.empty() &&
        (has_control_char(profile.entry) || has_space(profile.entry))) {
        diagnostics.add_error(DiagnosticCode::InvalidValue, field + ".entry",
                              "entry must be a symbol name without whitespace "
                              "or control characters");
    }
    if (!profile.base.empty()) {
        std::uint64_t address = 0;
        const bool parsed = parse_address(profile.base, address);
        (void)address;
        if (!parsed) {
            diagnostics.add_error(
                DiagnosticCode::InvalidValue, field + ".base",
                "base \"" + profile.base +
                    "\" is not a decimal or 0x hexadecimal address");
        }
    }
    PathRegistry include_paths;
    for (std::size_t index = 0; index < profile.include_paths.size(); ++index) {
        const std::string item_field = index_field(field + ".include_paths", index);
        const std::string normalized = check_path(
            profile.include_paths[index], item_field, true, external, diagnostics);
        if (!normalized.empty()) {
            include_paths.add(normalized, profile.include_paths[index],
                              item_field, diagnostics);
        }
    }
    for (std::size_t index = 0; index < profile.defines.size(); ++index) {
        if (!valid_define(profile.defines[index])) {
            diagnostics.add_error(
                DiagnosticCode::InvalidDefine,
                index_field(field + ".defines", index),
                "invalid define \"" + profile.defines[index] +
                    "\"; expected NAME or NAME=VALUE");
        }
    }
    if (profile.libraries == AutoMode::Manual) {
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
    if (profile.runtime == AutoMode::Manual) {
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

} // namespace

// ---------------------------------------------------------------------------
// Public: targets, levels and diagnostics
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

const std::vector<std::string>& optimization_levels() {
    static const std::vector<std::string> levels = {"-O0", "-O1", "-O2"};
    return levels;
}

bool is_optimization_level(std::string_view level) {
    const std::vector<std::string>& levels = optimization_levels();
    return std::find(levels.begin(), levels.end(), level) != levels.end();
}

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
    case DiagnosticCode::NoTargets: return "no_targets";
    case DiagnosticCode::InvalidTarget: return "invalid_target";
    case DiagnosticCode::DuplicateTarget: return "duplicate_target";
    case DiagnosticCode::InvalidOptimization: return "invalid_optimization";
    case DiagnosticCode::InvalidValue: return "invalid_value";
    case DiagnosticCode::InvalidDefine: return "invalid_define";
    case DiagnosticCode::InvalidBuildKind: return "invalid_build_kind";
    case DiagnosticCode::InvalidBuildCommand: return "invalid_build_command";
    case DiagnosticCode::UnknownPlaceholder: return "unknown_placeholder";
    case DiagnosticCode::InvalidPath: return "invalid_path";
    case DiagnosticCode::AbsolutePath: return "absolute_path";
    case DiagnosticCode::PathEscapesRoot: return "path_escapes_root";
    case DiagnosticCode::DuplicatePath: return "duplicate_path";
    case DiagnosticCode::Conflict: return "conflict";
    case DiagnosticCode::UnsupportedSourceExtension:
        return "unsupported_source_extension";
    case DiagnosticCode::ExternalReasonMissing: return "external_reason_missing";
    case DiagnosticCode::ExternalInsideRoot: return "external_inside_root";
    case DiagnosticCode::ExternalPathUsed: return "external_path_used";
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
    return std::any_of(items.begin(), items.end(),
                       [code](const Diagnostic& item) {
                           return item.code == code;
                       });
}

std::size_t Diagnostics::error_count() const {
    return static_cast<std::size_t>(std::count_if(
        items.begin(), items.end(), [](const Diagnostic& item) {
            return item.severity == DiagnosticSeverity::Error;
        }));
}

// ---------------------------------------------------------------------------
// Public: defaults and artifact resolution
// ---------------------------------------------------------------------------

TargetProfile default_target_profile(std::string_view target_id) {
    // The standard runtime, -O2 and toolchain linker defaults are the same for
    // every machine; a profile only records what the project overrides.
    (void)target_id;
    return {};
}

std::string resolve_name(const Project& project, std::string_view root) {
    if (!project.name.empty()) {
        return project.name;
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

std::string resolve_build_root(const Project& project) {
    if (project.build_root.empty()) {
        return std::string(kDefaultBuildRoot);
    }
    const std::string normalized = normalize_relative_path(project.build_root);
    return normalized.empty() ? std::string(kDefaultBuildRoot) : normalized;
}

std::string resolve_output(const Project& project, std::string_view target_id,
                           std::string_view root) {
    const auto found = project.targets.find(std::string(target_id));
    if (found == project.targets.end()) {
        return {};
    }
    if (!found->second.output.empty()) {
        return found->second.output;
    }
    return resolve_build_root(project) + "/" + std::string(target_id) +
           "/debug/" + resolve_name(project, root) + "." +
           std::string(target_id);
}

std::string resolve_project_file(std::string_view root) {
    fs::path path{std::string(root)};
    path /= std::string(kProjectFileName);
    return path.generic_string();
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
// Public: validation
// ---------------------------------------------------------------------------

Diagnostics validate_project(const Project& project, std::string_view root) {
    Diagnostics diagnostics;
    if (project.version != kProjectFormatVersion) {
        diagnostics.add_error(
            DiagnosticCode::UnsupportedVersion, "version",
            "project version " + std::to_string(project.version) +
                " is not supported; this host reads version " +
                std::to_string(kProjectFormatVersion));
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
    collect_external_paths(project, base, external, diagnostics);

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
        validate_target_profile(profile, field, shared_sources, external,
                                diagnostics);
    }

    if (project.build.has_value()) {
        const ExternalBuild& build = *project.build;
        if (build.kind != "external") {
            diagnostics.add_error(
                DiagnosticCode::InvalidBuildKind, "build.kind",
                "build kind \"" + build.kind +
                    "\" is not supported; the only project build kind is "
                    "\"external\"");
        }
        if (build.command.empty()) {
            diagnostics.add_error(
                DiagnosticCode::InvalidBuildCommand, "build.command",
                "an external build needs a non-empty argv array");
        } else {
            for (std::size_t index = 0; index < build.command.size(); ++index) {
                command_argument_ok(build.command[index],
                                    index_field("build.command", index),
                                    diagnostics);
            }
        }
        check_path(build.image, "build.image", false, external, diagnostics);
    }
    return diagnostics;
}

// ---------------------------------------------------------------------------
// Public: JSON document
// ---------------------------------------------------------------------------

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
        append_diagnostics(diagnostics, validate_project(parsed, {}));
    }
    if (diagnostics.has_errors()) {
        return false;
    }
    project = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------

namespace {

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

std::string auto_or_list_value(AutoMode mode,
                               const std::vector<std::string>& values,
                               int value_level) {
    if (mode == AutoMode::Auto) {
        return "\"auto\"";
    }
    return string_array_value(values, value_level);
}

std::string target_sources_value(const TargetSources& sources,
                                 int value_level) {
    std::vector<std::string> fields;
    if (!sources.add.empty()) {
        fields.push_back(indent(value_level + 1) + "\"add\": " +
                         string_array_value(sources.add, value_level + 1));
    }
    if (!sources.exclude.empty()) {
        fields.push_back(indent(value_level + 1) + "\"exclude\": " +
                         string_array_value(sources.exclude, value_level + 1));
    }
    return join_object(fields, value_level);
}

std::string target_profile_value(const TargetProfile& profile,
                                 int value_level) {
    const int child = value_level + 1;
    std::vector<std::string> fields;
    if (!profile.sources.add.empty() || !profile.sources.exclude.empty()) {
        fields.push_back(indent(child) + "\"sources\": " +
                         target_sources_value(profile.sources, child));
    }
    if (!profile.output.empty()) {
        fields.push_back(indent(child) + "\"output\": " + quote_json(profile.output));
    }
    const std::string optimization =
        profile.optimization.empty() ? std::string("-O2") : profile.optimization;
    fields.push_back(indent(child) + "\"optimization\": " +
                     quote_json(optimization));
    if (!profile.entry.empty()) {
        fields.push_back(indent(child) + "\"entry\": " + quote_json(profile.entry));
    }
    if (!profile.base.empty()) {
        fields.push_back(indent(child) + "\"base\": " + quote_json(profile.base));
    }
    if (profile.far_calls) {
        fields.push_back(indent(child) + "\"far_calls\": true");
    }
    if (!profile.include_paths.empty()) {
        fields.push_back(indent(child) + "\"include_paths\": " +
                         string_array_value(profile.include_paths, child));
    }
    if (!profile.defines.empty()) {
        fields.push_back(indent(child) + "\"defines\": " +
                         string_array_value(profile.defines, child));
    }
    fields.push_back(indent(child) + "\"libraries\": " +
                     auto_or_list_value(profile.libraries,
                                        profile.library_objects, child));
    fields.push_back(indent(child) + "\"runtime\": " +
                     auto_or_list_value(profile.runtime, profile.runtime_units,
                                        child));
    return join_object(fields, value_level);
}

std::string targets_value(const Project& project) {
    std::vector<std::string> ids;
    for (const std::string& id : target_ids()) {
        if (project.targets.find(id) != project.targets.end()) {
            ids.push_back(id);
        }
    }
    for (const auto& [id, profile] : project.targets) {
        (void)profile;
        if (!is_target_id(id)) {
            ids.push_back(id);  // do not silently drop an invalid model entry
        }
    }
    std::vector<std::string> fields;
    for (const std::string& id : ids) {
        const auto found = project.targets.find(id);
        if (found == project.targets.end()) {
            continue;
        }
        fields.push_back(indent(2) + quote_json(id) + ": " +
                         target_profile_value(found->second, 2));
    }
    return join_object(fields, 1);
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

} // namespace

std::string project_to_json(const Project& project) {
    std::vector<std::string> fields;
    fields.push_back(indent(1) + "\"format\": \"krproj\"");
    fields.push_back(indent(1) + "\"version\": " +
                     std::to_string(project.version));
    if (!project.name.empty()) {
        fields.push_back(indent(1) + "\"name\": " + quote_json(project.name));
    }
    if (!project.description.empty()) {
        fields.push_back(indent(1) + "\"description\": " +
                         quote_json(project.description));
    }
    fields.push_back(indent(1) + "\"build_root\": " +
                     quote_json(resolve_build_root(project)));
    fields.push_back(indent(1) + "\"sources\": " +
                     string_array_value(project.sources, 1));
    fields.push_back(indent(1) + "\"targets\": " + targets_value(project));
    fields.push_back(indent(1) + "\"external\": " +
                     external_value(project.external));
    if (project.build.has_value()) {
        fields.push_back(indent(1) + "\"build\": " +
                         build_value(*project.build));
    }
    std::string out = "{\n";
    for (std::size_t index = 0; index < fields.size(); ++index) {
        out += fields[index];
        out += index + 1 == fields.size() ? "\n" : ",\n";
    }
    out += "}";
    return out;
}

// ---------------------------------------------------------------------------
// Public: discovery and file I/O
// ---------------------------------------------------------------------------

namespace {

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
            has_project_extension(candidate.filename().generic_string())) {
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

} // namespace

DiscoveryResult discover_project(std::string_view root_or_file) {
    DiscoveryResult result;
    if (root_or_file.empty()) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "the project root must not be empty");
        return result;
    }
    std::error_code code;
    const fs::path given{std::string(root_or_file)};
    fs::path absolute = fs::absolute(given, code);
    if (code) {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotFound, "",
            "cannot resolve \"" + std::string(root_or_file) + "\"");
        return result;
    }
    absolute = absolute.lexically_normal();
    const bool is_file = fs::is_regular_file(absolute, code) && !code;
    code.clear();
    const bool is_directory = fs::is_directory(absolute, code) && !code;

    fs::path root;
    if (is_file) {
        if (!absolute.has_filename() ||
            !has_project_extension(absolute.filename().generic_string())) {
            result.diagnostics.add_error(
                DiagnosticCode::NotAProjectFile, "",
                "\"" + absolute.generic_string() +
                    "\" is not a .krproj project file");
            return result;
        }
        root = absolute.parent_path();
    } else if (is_directory) {
        root = absolute;
    } else {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotFound, "",
            "\"" + absolute.generic_string() +
                "\" is not an existing directory or .krproj project file");
        return result;
    }

    const std::vector<fs::path> files = project_files_in(root);
    if (files.empty()) {
        result.diagnostics.add_error(
            DiagnosticCode::ProjectFileNotFound,
            "",
            "\"" + root.generic_string() + "\" has no project file (" +
                std::string(kProjectFileName) + ")");
        return result;
    }
    if (files.size() > 1) {
        result.diagnostics.add_error(
            DiagnosticCode::MultipleProjectFiles, "",
            "\"" + root.generic_string() + "\" holds " +
                std::to_string(files.size()) +
                " project files; a root may hold exactly one (" +
                project_file_names(files) + ")");
        return result;
    }
    result.location.root = root.generic_string();
    result.location.file = files.front().generic_string();
    result.ok = true;
    return result;
}

LoadResult load_project(std::string_view root_or_file) {
    LoadResult result;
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
    Project parsed;
    parse_project_document(root, parsed, result.diagnostics);
    if (!result.diagnostics.has_errors()) {
        append_diagnostics(
            result.diagnostics,
            validate_project(parsed, result.location.root));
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
    const fs::path file(path);
    if (!file.has_filename() ||
        !has_project_extension(file.filename().generic_string())) {
        diagnostics.add_error(
            DiagnosticCode::NotAProjectFile, "",
            "\"" + path + "\" is not a .krproj project file");
        return false;
    }
    std::error_code code;
    fs::path absolute = fs::absolute(file, code);
    if (code) {
        diagnostics.add_error(DiagnosticCode::UnwritableFile, "",
                              "cannot resolve \"" + path + "\"");
        return false;
    }
    absolute = absolute.lexically_normal();
    const fs::path parent = absolute.parent_path();

    // One project per root: saving must not create a second project document
    // beside an existing one (the same rule discovery enforces when opening).
    const std::vector<fs::path> existing = project_files_in(parent);
    for (const fs::path& candidate : existing) {
        if (!path_text_equal(candidate.filename().generic_string(),
                             absolute.filename().generic_string())) {
            diagnostics.add_error(
                DiagnosticCode::MultipleProjectFiles, "",
                "\"" + parent.generic_string() +
                    "\" already holds the project file \"" +
                    candidate.filename().generic_string() +
                    "\"; a root may hold exactly one");
            return false;
        }
    }

    append_diagnostics(diagnostics,
                       validate_project(project, parent.generic_string()));
    if (diagnostics.has_errors()) {
        return false;
    }
    return write_text_file(absolute.generic_string(),
                           project_to_json(project) + "\n", diagnostics);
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
