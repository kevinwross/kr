#include "dap_json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace krdbg::dap {
namespace {

// Appends one UTF-8 encoded code point. The DAP payloads are ASCII in practice,
// but a source path or a client name may carry a non-ASCII character, and the
// parser accepts `\u` escapes, so the encoder has to preserve them.
void append_utf8(std::string& out, unsigned code) {
    if (code <= 0x7F) {
        out.push_back(static_cast<char>(code));
    } else if (code <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

unsigned hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') {
        return static_cast<unsigned>(ch - '0');
    }
    if (ch >= 'a' && ch <= 'f') {
        return static_cast<unsigned>(ch - 'a' + 10);
    }
    if (ch >= 'A' && ch <= 'F') {
        return static_cast<unsigned>(ch - 'A' + 10);
    }
    return 16;
}

class Parser {
public:
    Parser(std::string_view text, std::string& error) : text_(text), error_(error) {}

    bool parse(Json& out) {
        skip_whitespace();
        if (!parse_value(out)) {
            return false;
        }
        skip_whitespace();
        if (position_ != text_.size()) {
            return fail("trailing characters");
        }
        return true;
    }

private:
    bool fail(const char* message) {
        error_ = std::string(message) + " at byte " + std::to_string(position_);
        return false;
    }

    void skip_whitespace() {
        while (position_ < text_.size()) {
            const char ch = text_[position_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                ++position_;
            } else {
                break;
            }
        }
    }

    bool consume(char expected) {
        if (position_ >= text_.size() || text_[position_] != expected) {
            return fail("unexpected character");
        }
        ++position_;
        return true;
    }

    bool parse_value(Json& out) {
        if (position_ >= text_.size()) {
            return fail("unexpected end of input");
        }
        const char ch = text_[position_];
        switch (ch) {
        case '{':
            return parse_object(out);
        case '[':
            return parse_array(out);
        case '"': {
            std::string text;
            if (!parse_string(text)) {
                return false;
            }
            out = Json::string(std::move(text));
            return true;
        }
        case 't':
            if (!consume_literal("true")) {
                return false;
            }
            out = Json::boolean(true);
            return true;
        case 'f':
            if (!consume_literal("false")) {
                return false;
            }
            out = Json::boolean(false);
            return true;
        case 'n':
            if (!consume_literal("null")) {
                return false;
            }
            out = Json::null();
            return true;
        default:
            return parse_number(out);
        }
    }

    bool consume_literal(std::string_view literal) {
        if (text_.substr(position_, literal.size()) != literal) {
            return fail("invalid literal");
        }
        position_ += literal.size();
        return true;
    }

    bool parse_object(Json& out) {
        out = Json::object();
        if (!consume('{')) {
            return false;
        }
        skip_whitespace();
        if (position_ < text_.size() && text_[position_] == '}') {
            ++position_;
            return true;
        }
        for (;;) {
            skip_whitespace();
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_whitespace();
            if (!consume(':')) {
                return false;
            }
            skip_whitespace();
            Json value;
            if (!parse_value(value)) {
                return false;
            }
            out.set(std::move(key), std::move(value));
            skip_whitespace();
            if (position_ < text_.size() && text_[position_] == ',') {
                ++position_;
                continue;
            }
            if (position_ < text_.size() && text_[position_] == '}') {
                ++position_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    bool parse_array(Json& out) {
        out = Json::array();
        if (!consume('[')) {
            return false;
        }
        skip_whitespace();
        if (position_ < text_.size() && text_[position_] == ']') {
            ++position_;
            return true;
        }
        for (;;) {
            skip_whitespace();
            Json value;
            if (!parse_value(value)) {
                return false;
            }
            out.push(std::move(value));
            skip_whitespace();
            if (position_ < text_.size() && text_[position_] == ',') {
                ++position_;
                continue;
            }
            if (position_ < text_.size() && text_[position_] == ']') {
                ++position_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool parse_string(std::string& out) {
        if (!consume('"')) {
            return false;
        }
        out.clear();
        while (position_ < text_.size()) {
            const char ch = text_[position_++];
            if (ch == '"') {
                return true;
            }
            if (ch == '\\') {
                if (position_ >= text_.size()) {
                    return fail("unterminated escape");
                }
                const char escape = text_[position_++];
                switch (escape) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    unsigned code = 0;
                    if (!parse_hex4(code)) {
                        return false;
                    }
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        // A surrogate pair: \uD800-\uDBFF followed by
                        // \uDC00-\uDFFF encodes one code point.
                        if (position_ + 1 < text_.size() &&
                            text_[position_] == '\\' &&
                            text_[position_ + 1] == 'u') {
                            position_ += 2;
                            unsigned low = 0;
                            if (!parse_hex4(low)) {
                                return false;
                            }
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                code = 0x10000 + ((code - 0xD800) << 10) +
                                       (low - 0xDC00);
                            } else {
                                return fail("invalid low surrogate");
                            }
                        } else {
                            return fail("unpaired high surrogate");
                        }
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        return fail("invalid low surrogate");
                    }
                    append_utf8(out, code);
                    break;
                }
                default:
                    return fail("invalid escape character");
                }
                continue;
            }
            // Raw bytes pass through, including UTF-8 continuation bytes.
            out.push_back(ch);
        }
        return fail("unterminated string");
    }

    bool parse_hex4(unsigned& value) {
        if (position_ + 4 > text_.size()) {
            return fail("truncated \\u escape");
        }
        unsigned result = 0;
        for (int index = 0; index < 4; ++index) {
            const unsigned digit = hex_digit(text_[position_ + static_cast<std::size_t>(index)]);
            if (digit > 15) {
                return fail("invalid \\u escape");
            }
            result = (result << 4) | digit;
        }
        position_ += 4;
        value = result;
        return true;
    }

    bool parse_number(Json& out) {
        const std::size_t start = position_;
        if (position_ < text_.size() && text_[position_] == '-') {
            ++position_;
        }
        bool digits = false;
        while (position_ < text_.size()) {
            const char ch = text_[position_];
            if (ch >= '0' && ch <= '9') {
                digits = true;
                ++position_;
            } else {
                break;
            }
        }
        if (!digits) {
            return fail("invalid number");
        }
        bool integral = true;
        if (position_ < text_.size() && text_[position_] == '.') {
            integral = false;
            ++position_;
            bool fraction = false;
            while (position_ < text_.size()) {
                const char ch = text_[position_];
                if (ch >= '0' && ch <= '9') {
                    fraction = true;
                    ++position_;
                } else {
                    break;
                }
            }
            if (!fraction) {
                return fail("invalid number");
            }
        }
        if (position_ < text_.size() &&
            (text_[position_] == 'e' || text_[position_] == 'E')) {
            integral = false;
            ++position_;
            if (position_ < text_.size() &&
                (text_[position_] == '+' || text_[position_] == '-')) {
                ++position_;
            }
            bool exponent = false;
            while (position_ < text_.size()) {
                const char ch = text_[position_];
                if (ch >= '0' && ch <= '9') {
                    exponent = true;
                    ++position_;
                } else {
                    break;
                }
            }
            if (!exponent) {
                return fail("invalid number");
            }
        }
        const std::string text(text_.substr(start, position_ - start));
        if (integral) {
            char* end = nullptr;
            const long long value = std::strtoll(text.c_str(), &end, 10);
            if (end != nullptr && *end == '\0') {
                out = Json::integer(value);
                return true;
            }
        }
        char* end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        if (end == nullptr || *end != '\0' ||
            !std::isfinite(value)) {
            return fail("invalid number");
        }
        out = Json::number(value);
        return true;
    }

    std::string_view text_;
    std::string& error_;
    std::size_t position_ = 0;
};

} // namespace

Json Json::null() { return Json(); }

Json Json::boolean(bool value) {
    Json result;
    result.type_ = Type::Bool;
    result.bool_ = value;
    return result;
}

Json Json::integer(long long value) {
    Json result;
    result.type_ = Type::Int;
    result.int_ = value;
    return result;
}

Json Json::number(double value) {
    Json result;
    result.type_ = Type::Double;
    result.double_ = value;
    return result;
}

Json Json::string(std::string value) {
    Json result;
    result.type_ = Type::String;
    result.string_ = std::move(value);
    return result;
}

Json Json::array() {
    Json result;
    result.type_ = Type::Array;
    return result;
}

Json Json::object() {
    Json result;
    result.type_ = Type::Object;
    return result;
}

bool Json::as_bool(bool fallback) const {
    return type_ == Type::Bool ? bool_ : fallback;
}

long long Json::as_int(long long fallback) const {
    if (type_ == Type::Int) {
        return int_;
    }
    if (type_ == Type::Double) {
        return static_cast<long long>(double_);
    }
    return fallback;
}

double Json::as_double(double fallback) const {
    if (type_ == Type::Double) {
        return double_;
    }
    if (type_ == Type::Int) {
        return static_cast<double>(int_);
    }
    return fallback;
}

std::string Json::as_string(std::string fallback) const {
    return type_ == Type::String ? string_ : std::move(fallback);
}

Json& Json::set(std::string key, Json value) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
    }
    for (auto& [existing, current] : object_) {
        if (existing == key) {
            current = std::move(value);
            return *this;
        }
    }
    object_.emplace_back(std::move(key), std::move(value));
    return *this;
}

const Json* Json::find(std::string_view key) const {
    if (type_ != Type::Object) {
        return nullptr;
    }
    for (const auto& [existing, value] : object_) {
        if (existing == key) {
            return &value;
        }
    }
    return nullptr;
}

std::string Json::string_field(std::string_view key, std::string fallback) const {
    const Json* value = find(key);
    return value != nullptr ? value->as_string(std::move(fallback))
                            : std::move(fallback);
}

long long Json::int_field(std::string_view key, long long fallback) const {
    const Json* value = find(key);
    return value != nullptr ? value->as_int(fallback) : fallback;
}

bool Json::bool_field(std::string_view key, bool fallback) const {
    const Json* value = find(key);
    return value != nullptr ? value->as_bool(fallback) : fallback;
}

Json& Json::push(Json value) {
    if (type_ != Type::Array) {
        type_ = Type::Array;
    }
    array_.push_back(std::move(value));
    return *this;
}

std::size_t Json::size() const {
    if (type_ == Type::Array) {
        return array_.size();
    }
    if (type_ == Type::Object) {
        return object_.size();
    }
    return 0;
}

std::string Json::dump() const {
    std::string out;
    dump_to(out);
    return out;
}

void Json::dump_to(std::string& out) const {
    switch (type_) {
    case Type::Null:
        out += "null";
        return;
    case Type::Bool:
        out += bool_ ? "true" : "false";
        return;
    case Type::Int: {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%lld", int_);
        out += buffer;
        return;
    }
    case Type::Double: {
        // %.17g round-trips an IEEE double exactly and never emits a
        // locale-dependent decimal separator.
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.17g", double_);
        out += buffer;
        return;
    }
    case Type::String:
        out.push_back('"');
        for (const char ch : string_) {
            switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                                  static_cast<unsigned>(
                                      static_cast<unsigned char>(ch)));
                    out += buffer;
                } else {
                    out.push_back(ch);
                }
                break;
            }
        }
        out.push_back('"');
        return;
    case Type::Array:
        out.push_back('[');
        for (std::size_t index = 0; index < array_.size(); ++index) {
            if (index != 0) {
                out.push_back(',');
            }
            array_[index].dump_to(out);
        }
        out.push_back(']');
        return;
    case Type::Object:
        out.push_back('{');
        for (std::size_t index = 0; index < object_.size(); ++index) {
            if (index != 0) {
                out.push_back(',');
            }
            Json key = Json::string(object_[index].first);
            key.dump_to(out);
            out.push_back(':');
            object_[index].second.dump_to(out);
        }
        out.push_back('}');
        return;
    }
}

bool Json::parse(std::string_view text, Json& out, std::string& error) {
    error.clear();
    Parser parser(text, error);
    return parser.parse(out);
}

} // namespace krdbg::dap
