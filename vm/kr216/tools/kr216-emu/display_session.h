#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "krcm/presenter/event.h"
#include "krcm/presenter/window.h"

namespace krcm::display {
class TextDisplay;
}

namespace kr216 {

// The emulator's presentation of the machine's text display (ADR 0074): a krcm::presenter over
// `Machine::display()` with a platform window or the null backend, and the neutral input events
// forwarded into the display's line editor, key queue and click queue exactly as the scripted
// input (--display-input) queues its text.
//
// The display is borrowed and must outlive the session. The constructor throws
// std::invalid_argument when the requested backend is not compiled into the linked presenter
// package; valid() is false when the platform window itself cannot be opened.
class DisplaySession {
public:
    // `backend` is an already-resolved backend (never krcm::presenter::Backend::Auto unless the
    // caller wants the compiled one selected). `title` is the platform window title.
    DisplaySession(krcm::display::TextDisplay& display, krcm::presenter::Backend backend,
                   const std::string& title);
    ~DisplaySession();

    DisplaySession(const DisplaySession&) = delete;
    DisplaySession& operator=(const DisplaySession&) = delete;
    DisplaySession(DisplaySession&&) = delete;
    DisplaySession& operator=(DisplaySession&&) = delete;

    [[nodiscard]] bool valid() const noexcept;

    // One presenter pump: drain the window's events into the display, then paint and present
    // changed content. Returns false once the window has gone away (closed or quit).
    [[nodiscard]] bool pump();

    // Queues an event as if the backend had produced it. The host test uses it to drive a
    // headless session; the emulator drains real events through pump().
    void post_event(const krcm::presenter::Event& event);

    [[nodiscard]] krcm::presenter::Backend backend() const noexcept;
    // Images handed to the backend so far.
    [[nodiscard]] std::uint64_t presentations() const noexcept;

    // The last presented image: its native pixel size, its deterministic hash and a P6 PPM
    // writer. Zero or false until a frame has been presented.
    [[nodiscard]] std::uint32_t presentation_width() const noexcept;
    [[nodiscard]] std::uint32_t presentation_height() const noexcept;
    [[nodiscard]] std::uint64_t presentation_hash() const noexcept;
    [[nodiscard]] bool screenshot_ppm(const std::string& path) const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace kr216
