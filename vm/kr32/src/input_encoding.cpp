#include "input_encoding.h"

#include <cstdint>
#include <string_view>
#include <vector>

#include "kr32/core/devices.h"

namespace kr32 {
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
            // Type 0 (key down), no modifiers: the control code is the ASCII field.
            events.push_back(core::KeyboardDevice::pack_event(c, 0, 0, 0));
            continue;
        }
        if (c < 0x20 || c > 0x7E) {
            continue;
        }
        unsigned char ascii = c;
        unsigned char modifiers = 0;
        const bool upper = c >= 'A' && c <= 'Z';
        if (upper) {
            // The event's ASCII field is the unshifted key with SHIFT set.
            ascii = static_cast<unsigned char>(c - 'A' + 'a');
            modifiers = 1;
        } else if (needs_shift(c)) {
            modifiers = 1;
        }
        events.push_back(core::KeyboardDevice::pack_event(ascii, modifiers, 0, 0));
    }
    return events;
}

}  // namespace kr32
