#pragma once

// Host text to the kr232 input devices (surface-2 decision F, gaps.md G-008).
//
// The convention is deliberately small and documented rather than clever:
//
// - Console input is bytes, verbatim: the console device is a byte queue and the
//   guest reads it through the console page. A trailing newline is just a byte.
// - Keyboard input is ASCII text turned into key-down event words. One character
//   produces one event at the type "key down"; the ASCII code is the character,
//   the scancode is 0, and the modifiers carry SHIFT for an uppercase letter and
//   for the characters a US layout reaches with Shift. '\\n' and '\\t' keep their
//   control codes. A character outside 0x20..0x7E (other than the two controls) is
//   skipped: this convention has no key for it, and inventing a scancode would be
//   a second, undocumented contract.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr232 {

inline constexpr std::uint32_t kKeyboardShift = 1u << 8;  // modifier bit 0, per §6

[[nodiscard]] std::vector<std::uint32_t> encode_keyboard_text(std::string_view text);

// The console side is the identity; it exists so the application layer has one
// named conversion per device.
[[nodiscard]] std::vector<std::uint8_t> console_bytes(std::string_view text);

}  // namespace kr232
