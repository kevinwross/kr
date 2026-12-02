#pragma once

// Host text to the kr32 keyboard device (surface-2 decision F, gaps.md G-008/G-020).
//
// The convention is the family one, imported from vm/kr232/src/input_encoding.h
// unchanged in behaviour:
//
// - One character produces one key-down event word at type 0.
// - The ASCII field is the character; the scancode is 0.
// - The modifiers field carries SHIFT for an uppercase letter and for the
//   characters a US layout reaches with Shift; an uppercase letter's ASCII field
//   is the unshifted lowercase key, which is what the modifier field means.
// - '\n' and '\t' keep their control codes and carry no modifiers.
// - A character outside 0x20..0x7E (other than those two controls) is skipped:
//   the convention has no key for it, and inventing a scancode would be a second,
//   undocumented contract.
//
// The word layout is kr32's own: KeyboardDevice::pack_event (ascii | modifiers << 8 |
// scancode << 16 | type << 24). The digits are identical to kr232's device, so the
// convention and the encoded words match across the family.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr32 {

inline constexpr std::uint32_t kKeyboardShift = 1u << 8;  // modifier bit 0

[[nodiscard]] std::vector<std::uint32_t> encode_keyboard_text(std::string_view text);

}  // namespace kr32
