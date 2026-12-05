#pragma once

// A minimal JSON value for the Debug Adapter Protocol wire format.
//
// The DAP payloads are small and the debugger owns both ends of the
// conversation, so this is deliberately not a general-purpose JSON library: it
// parses the request object a client sends (objects, arrays, strings with
// escapes, integers, doubles, booleans and null) and dumps the response objects
// this code builds. It rejects malformed input with a diagnostic instead of
// guessing, because a framing/parse failure is a protocol error the server
// reports rather than a request it silently drops.
//
// The neutral settings parser in src/core has its own private JSON reader; it is
// not reachable from here and does not carry the number/escape handling a wire
// protocol needs (a line number is not a settings value).

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace krdbg::dap {

class Json {
public:
    enum class Type { Null, Bool, Int, Double, String, Array, Object };

    Json() = default;

    static Json null();
    static Json boolean(bool value);
    static Json integer(long long value);
    static Json number(double value);
    static Json string(std::string value);
    static Json array();
    static Json object();

    [[nodiscard]] Type type() const { return type_; }
    [[nodiscard]] bool is_null() const { return type_ == Type::Null; }
    [[nodiscard]] bool is_object() const { return type_ == Type::Object; }
    [[nodiscard]] bool is_array() const { return type_ == Type::Array; }
    [[nodiscard]] bool is_string() const { return type_ == Type::String; }
    [[nodiscard]] bool is_number() const {
        return type_ == Type::Int || type_ == Type::Double;
    }

    // Typed accessors. A missing field and a wrong-typed field both yield the
    // fallback, which is what the request handlers want for optional arguments.
    [[nodiscard]] bool as_bool(bool fallback = false) const;
    [[nodiscard]] long long as_int(long long fallback = 0) const;
    [[nodiscard]] double as_double(double fallback = 0.0) const;
    [[nodiscard]] std::string as_string(std::string fallback = {}) const;

    // Object helpers. set() is the only mutator an object needs; find() returns
    // nullptr when the field is absent.
    Json& set(std::string key, Json value);
    [[nodiscard]] const Json* find(std::string_view key) const;
    [[nodiscard]] std::string string_field(std::string_view key,
                                           std::string fallback = {}) const;
    [[nodiscard]] long long int_field(std::string_view key,
                                      long long fallback = 0) const;
    [[nodiscard]] bool bool_field(std::string_view key,
                                  bool fallback = false) const;

    // Array helpers.
    Json& push(Json value);
    [[nodiscard]] const std::vector<Json>& elements() const { return array_; }
    [[nodiscard]] std::size_t size() const;

    // Single-line wire form. The object preserves insertion order so a test can
    // assert a whole message shape; strings escape quotes, backslashes and
    // control characters, never raw UTF-8 bytes.
    [[nodiscard]] std::string dump() const;

    // Parses one complete JSON value. `error` names the byte offset on failure.
    static bool parse(std::string_view text, Json& out, std::string& error);

private:
    void dump_to(std::string& out) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    long long int_ = 0;
    double double_ = 0.0;
    std::string string_;
    std::vector<Json> array_;
    std::vector<std::pair<std::string, Json>> object_;
};

} // namespace krdbg::dap
