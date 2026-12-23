#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// The presenter's neutral input model (ADR 0074). A backend translates the
// platform's own messages into these events and the embedder reads them with
// Presenter::poll_event; nothing here names a platform or a VM. The shared
// display ABI (krcm::display::kKey*, kButton*) is a consumer of this model: the
// helpers below give the display codes where the ABI defines one, so a VM can
// forward a key or a click to TextDisplay without a second translation table.

namespace krcm::presenter {

// A non-text key. Printable input arrives as EventType::TextInput with a code
// point instead, so Key names only the keys that have no character. Left and
// Right reuse the display ABI's key codes; the rest continue above them.
enum class Key : std::uint16_t {
    None = 0,
    Backspace = 8,
    Tab = 9,
    Enter = 13,
    Escape = 27,
    Left = 0x0102,
    Right = 0x0103,
    Up = 0x0104,
    Down = 0x0105,
    Home = 0x0106,
    End = 0x0107,
    PageUp = 0x0108,
    PageDown = 0x0109,
    Insert = 0x010A,
    Delete = 0x010B,
    F1 = 0x0110,
    F2 = 0x0111,
    F3 = 0x0112,
    F4 = 0x0113,
    F5 = 0x0114,
    F6 = 0x0115,
    F7 = 0x0116,
    F8 = 0x0117,
    F9 = 0x0118,
    F10 = 0x0119,
    F11 = 0x011A,
    F12 = 0x011B,
};

struct Modifiers {
    bool shift = false;
    bool control = false;
    bool alt = false;
    // The Windows key or the Super/Meta key. The presenter reports it; no
    // display ABI meaning is assigned to it.
    bool meta = false;

    friend bool operator==(const Modifiers&, const Modifiers&) = default;
};

enum class MouseButton : std::uint8_t {
    None = 0,
    Left = 1,
    Right = 2,
    Middle = 3,
};

enum class EventType : std::uint8_t {
    None = 0,
    // The window is going away. Presenter::pump() stops after it queues the
    // event; it is not delivered through poll_event().
    Quit,
    // The client area changed size; width and height hold the new pixel size.
    Resize,
    KeyDown,
    KeyUp,
    // Text input: codepoint holds one printable BMP code point (see
    // kFirstTextCodepoint..kLastTextCodepoint); non-BMP input is dropped by both
    // backends rather than emitted partially.
    TextInput,
    MouseMove,
    MouseDown,
    MouseUp,
    // Wheel: wheel holds detent counts, positive away from the user.
    MouseWheel,
    FocusIn,
    FocusOut,
};

struct Event {
    EventType type = EventType::None;
    // KeyDown/KeyUp only. Key::None means the event carries text instead.
    Key key = Key::None;
    Modifiers modifiers{};
    // TextInput: one printable BMP code point in kFirstTextCodepoint..kLastTextCodepoint,
    // 0 when the input is absent, malformed, or outside that range.
    // KeyDown/KeyUp: for a printable key that produced no TextInput (a chord such
    // as Ctrl+C), the key's ASCII value, else 0.
    std::uint32_t codepoint = 0;
    // Mouse events: client-area pixels. TextInput/Key* events leave them 0.
    std::int32_t x = 0;
    std::int32_t y = 0;
    // MouseDown/MouseUp only.
    MouseButton button = MouseButton::None;
    // MouseWheel only.
    std::int32_t wheel = 0;
    // Resize only: the new client size in pixels.
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    [[nodiscard]] bool is_key() const noexcept {
        return type == EventType::KeyDown || type == EventType::KeyUp;
    }
};

// The TextInput model is one printable BMP code point in this range on every backend.
// SDL2 delivers UTF-8 and Win32 delivers UTF-16 code units from WM_CHAR, where a non-BMP
// character arrives as two surrogate halves; both backends drop what lies outside this
// range explicitly instead of emitting a partial code point. A TextInput is character
// (cell) input, so it follows the display ABI's 16-bit cell model; a guest-visible key is
// narrower (0x0000-0x7FFE, because the negative range reports "no key"), and
// TextDisplay::push_key ignores codes above it. The embedded font covers ASCII only, so
// codes above that still draw as blank rather than a substitute glyph.
inline constexpr std::uint32_t kFirstTextCodepoint = 0x20u;
inline constexpr std::uint32_t kLastTextCodepoint = 0xD7FFu;

// The TextInput code point for a Win32 WM_CHAR code unit, or 0 when the unit is a
// control character or a surrogate half (and so not a single printable BMP code point).
[[nodiscard]] inline std::uint32_t text_codepoint_from_win32(std::uint32_t unit) noexcept {
    return unit >= kFirstTextCodepoint && unit <= kLastTextCodepoint ? unit : 0u;
}

// The TextInput code point for the first UTF-8 sequence of an SDL_TEXTINPUT payload,
// or 0 when the payload is empty, malformed, a 4-byte (non-BMP) sequence, or outside
// kFirstTextCodepoint..kLastTextCodepoint. The whole first sequence is decoded: a
// 4-byte sequence is rejected rather than reported as its lead byte.
[[nodiscard]] inline std::uint32_t text_codepoint_from_utf8(std::string_view text) noexcept {
    if (text.empty()) return 0u;
    const auto byte = [&text](std::size_t index) noexcept -> std::uint32_t {
        return static_cast<unsigned char>(text[index]);
    };
    const std::uint32_t lead = byte(0);
    std::uint32_t codepoint = 0u;
    if (lead < 0x80u) {
        codepoint = lead;
    } else if ((lead & 0xE0u) == 0xC0u) {
        if (text.size() < 2 || (byte(1) & 0xC0u) != 0x80u) return 0u;
        codepoint = ((lead & 0x1Fu) << 6) | (byte(1) & 0x3Fu);
        if (codepoint < 0x80u) return 0u;  // overlong encoding
    } else if ((lead & 0xF0u) == 0xE0u) {
        if (text.size() < 3 || (byte(1) & 0xC0u) != 0x80u ||
            (byte(2) & 0xC0u) != 0x80u) {
            return 0u;
        }
        codepoint = ((lead & 0x0Fu) << 12) | ((byte(1) & 0x3Fu) << 6) |
                    (byte(2) & 0x3Fu);
        if (codepoint < 0x800u) return 0u;  // overlong encoding
    } else {
        return 0u;  // a 4-byte (non-BMP) sequence or an invalid lead byte
    }
    return codepoint >= kFirstTextCodepoint && codepoint <= kLastTextCodepoint
               ? codepoint
               : 0u;
}

// Maps a Win32 virtual-key code (VK_*) to the neutral key. A key that produces
// text is Key::None, because the backend delivers its character as TextInput
// from WM_CHAR instead. The function takes the raw number rather than a windows.h
// type so the mapping is testable on every host.
[[nodiscard]] inline Key key_from_win32_virtual(std::uint32_t virtual_key) noexcept {
    switch (virtual_key) {
    case 0x08: return Key::Backspace;  // VK_BACK
    case 0x09: return Key::Tab;        // VK_TAB
    case 0x0D: return Key::Enter;      // VK_RETURN
    case 0x1B: return Key::Escape;     // VK_ESCAPE
    case 0x21: return Key::PageUp;     // VK_PRIOR
    case 0x22: return Key::PageDown;   // VK_NEXT
    case 0x23: return Key::End;        // VK_END
    case 0x24: return Key::Home;       // VK_HOME
    case 0x25: return Key::Left;       // VK_LEFT
    case 0x26: return Key::Up;         // VK_UP
    case 0x27: return Key::Right;      // VK_RIGHT
    case 0x28: return Key::Down;       // VK_DOWN
    case 0x2D: return Key::Insert;     // VK_INSERT
    case 0x2E: return Key::Delete;     // VK_DELETE
    case 0x70: return Key::F1;
    case 0x71: return Key::F2;
    case 0x72: return Key::F3;
    case 0x73: return Key::F4;
    case 0x74: return Key::F5;
    case 0x75: return Key::F6;
    case 0x76: return Key::F7;
    case 0x77: return Key::F8;
    case 0x78: return Key::F9;
    case 0x79: return Key::F10;
    case 0x7A: return Key::F11;
    case 0x7B: return Key::F12;
    default: return Key::None;
    }
}

// Maps an SDL2 keycode (SDLK_*) to the neutral key. As with Win32, printable
// keys are Key::None because SDL delivers their characters as SDL_TEXTINPUT.
// The literal values are SDL2's frozen keycode numbers; including SDL.h here
// would make the neutral header depend on a backend.
[[nodiscard]] inline Key key_from_sdl_keycode(std::int32_t keycode) noexcept {
    switch (keycode) {
    case 8: return Key::Backspace;           // SDLK_BACKSPACE
    case 9: return Key::Tab;                 // SDLK_TAB
    case 13: return Key::Enter;              // SDLK_RETURN
    case 27: return Key::Escape;             // SDLK_ESCAPE
    case 0x40000049: return Key::Insert;     // SDLK_INSERT
    case 0x4000004A: return Key::Home;       // SDLK_HOME
    case 0x4000004B: return Key::PageUp;     // SDLK_PAGEUP
    case 0x4000004C: return Key::Delete;     // SDLK_DELETE
    case 0x4000004D: return Key::End;        // SDLK_END
    case 0x4000004E: return Key::PageDown;   // SDLK_PAGEDOWN
    case 0x4000004F: return Key::Right;      // SDLK_RIGHT
    case 0x40000050: return Key::Left;       // SDLK_LEFT
    case 0x40000051: return Key::Down;       // SDLK_DOWN
    case 0x40000052: return Key::Up;         // SDLK_UP
    case 0x4000003A: return Key::F1;
    case 0x4000003B: return Key::F2;
    case 0x4000003C: return Key::F3;
    case 0x4000003D: return Key::F4;
    case 0x4000003E: return Key::F5;
    case 0x4000003F: return Key::F6;
    case 0x40000040: return Key::F7;
    case 0x40000041: return Key::F8;
    case 0x40000042: return Key::F9;
    case 0x40000043: return Key::F10;
    case 0x40000044: return Key::F11;
    case 0x40000045: return Key::F12;
    default: return Key::None;
    }
}

// The shared display ABI's key code for a neutral key, or 0 when the ABI has
// none. The caller uses it to forward the key through
// krcm::display::TextDisplay::push_key.
[[nodiscard]] inline std::uint16_t display_key_code(Key key) noexcept {
    switch (key) {
    case Key::Backspace: return 8;
    case Key::Tab: return 9;
    case Key::Enter: return 13;
    case Key::Escape: return 27;
    case Key::Left: return 0x0102;
    case Key::Right: return 0x0103;
    default: return 0;
    }
}

// The shared display ABI's click mask for a neutral button, or 0 for None.
[[nodiscard]] inline std::uint16_t display_button_mask(MouseButton button) noexcept {
    switch (button) {
    case MouseButton::Left: return 1;
    case MouseButton::Right: return 2;
    case MouseButton::Middle: return 4;
    case MouseButton::None: return 0;
    }
    return 0;
}

[[nodiscard]] inline std::string_view key_name(Key key) noexcept {
    switch (key) {
    case Key::None: return "none";
    case Key::Backspace: return "backspace";
    case Key::Tab: return "tab";
    case Key::Enter: return "enter";
    case Key::Escape: return "escape";
    case Key::Left: return "left";
    case Key::Right: return "right";
    case Key::Up: return "up";
    case Key::Down: return "down";
    case Key::Home: return "home";
    case Key::End: return "end";
    case Key::PageUp: return "page-up";
    case Key::PageDown: return "page-down";
    case Key::Insert: return "insert";
    case Key::Delete: return "delete";
    case Key::F1: return "f1";
    case Key::F2: return "f2";
    case Key::F3: return "f3";
    case Key::F4: return "f4";
    case Key::F5: return "f5";
    case Key::F6: return "f6";
    case Key::F7: return "f7";
    case Key::F8: return "f8";
    case Key::F9: return "f9";
    case Key::F10: return "f10";
    case Key::F11: return "f11";
    case Key::F12: return "f12";
    }
    return "none";
}

}  // namespace krcm::presenter
