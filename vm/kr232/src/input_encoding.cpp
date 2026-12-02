#include "input_encoding.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace kr232 {
namespace {

bool needs_shift(unsigned char c) {
    switch (c) {
    case '!':
    case '@':
    case '#':
    case '$':
    case '%':
    case '^':
    case '&':
    case '*':
    case '(':
    case ')':
    case '_':
    case '+':
    case '{':
    case '}':
    case '|':
    case ':':
    case '"':
    case '<':
    case '>':
    case '?':
    case '~':
        return true;
    default:
        return false;
    }
}

}  // namespace

std::vector<std::uint32_t> encode_keyboard_text(std::string_view text) {
    std::vector<std::uint32_t> events;
    events.reserve(text.size());
    for (const char raw : text) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c == '\n' || c == '\t') {
            events.push_back(static_cast<std::uint32_t>(c));  // type down, no modifiers
            continue;
        }
        if (c < 0x20 || c > 0x7E) {
            continue;
        }
        std::uint32_t event = static_cast<std::uint32_t>(c);
        const bool upper = c >= 'A' && c <= 'Z';
        if (upper || needs_shift(c)) {
            event |= kKeyboardShift;
        }
        if (upper) {
            // The event's ASCII field is the unshifted key with SHIFT set, which is
            // what the device document's modifier field means.
            event = static_cast<std::uint32_t>(c - 'A' + 'a') | kKeyboardShift;
        }
        events.push_back(event);
    }
    return events;
}

std::vector<std::uint8_t> console_bytes(std::string_view text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

}  // namespace kr232
