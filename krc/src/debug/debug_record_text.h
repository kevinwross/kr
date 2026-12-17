#pragma once

#include <istream>
#include <string>
#include <string_view>

// Display names in the debug bridge text are whitespace-separated fields, but a
// source name such as `S::operator bool` contains a space. A name with only
// token-safe bytes is written as itself, so every ordinary record keeps its
// historical spelling and byte layout. A name with whitespace (or a quote or a
// backslash) is double-quoted, with `\"` and `\\` escapes; the readers below and
// the emitters in the backends, assembler and linker agree on that spelling.
namespace krc::debug {

inline bool debug_name_needs_quoting(std::string_view name) {
    if (name.empty()) {
        return true;
    }
    for (const char character : name) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte <= 0x20 || byte == 0x7F || character == '"' || character == '\\') {
            return true;
        }
    }
    return false;
}

inline std::string encode_debug_name(std::string_view name) {
    if (!debug_name_needs_quoting(name)) {
        return std::string(name);
    }
    std::string encoded = "\"";
    for (const char character : name) {
        if (character == '"' || character == '\\') {
            encoded.push_back('\\');
        }
        encoded.push_back(character);
    }
    encoded.push_back('"');
    return encoded;
}

// Reads one name field from a record stream: a bare token or a double-quoted
// token. Returns false when the field is missing or the quote is unterminated;
// the caller's own validation then reports the malformed record.
inline bool read_debug_name(std::istream& stream, std::string& name) {
    name.clear();
    stream >> std::ws;
    if (!stream.good()) {
        return false;
    }
    if (stream.peek() == '"') {
        static_cast<void>(stream.get());
        std::string decoded;
        while (true) {
            const int character = stream.get();
            if (character == std::char_traits<char>::eof()) {
                return false;
            }
            if (character == '"') {
                break;
            }
            if (character == '\\') {
                const int escaped = stream.get();
                if (escaped == std::char_traits<char>::eof()) {
                    return false;
                }
                decoded.push_back(static_cast<char>(escaped));
            } else {
                decoded.push_back(static_cast<char>(character));
            }
        }
        name = decoded;
        return true;
    }
    return static_cast<bool>(stream >> name);
}

}  // namespace krc::debug
