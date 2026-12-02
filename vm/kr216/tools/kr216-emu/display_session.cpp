#include "display_session.h"

#include <memory>
#include <string>

#include "krcm/display/text_display.h"
#include "krcm/presenter/content.h"
#include "krcm/presenter/presenter.h"

namespace kr216 {
namespace {

// The default 80x30 grid at the presenter's 8x16 font cell is 640x480: the window opens at the
// image's native size, so every cell is one pixel-scale unit until the user resizes.
constexpr int kInitialWidth = 640;
constexpr int kInitialHeight = 480;

// Printable input arrives as a code point. The display ABI's cells are 8-bit ASCII today
// (kr216-display.md section 10 defers UTF-8), so a wider code has no cell to reach and is
// dropped rather than split into bytes.
constexpr std::uint32_t kFirstPrintable = 0x20;
constexpr std::uint32_t kLastPrintable = 0x7E;

}  // namespace

class DisplaySession::Impl {
public:
    Impl(krcm::display::TextDisplay& display, krcm::presenter::Backend backend,
         const std::string& title)
        : display_(display) {
        krcm::presenter::PresenterConfig config;
        config.backend = backend;
        config.window.title = title;
        config.window.width = kInitialWidth;
        config.window.height = kInitialHeight;
        config.window.resizable = true;
        config.window.fit = true;
        config.fit = true;
        config.show_cursor = true;
        presenter_ = std::make_unique<krcm::presenter::Presenter>(config);
        if (presenter_->valid()) {
            presenter_->set_content(krcm::presenter::Content::of_text(display_));
        }
    }

    [[nodiscard]] bool valid() const noexcept {
        return presenter_ != nullptr && presenter_->valid();
    }

    [[nodiscard]] bool pump() {
        if (!valid()) {
            return false;
        }
        if (!presenter_->pump()) {
            return false;
        }
        krcm::presenter::Event event;
        while (presenter_->poll_event(event)) {
            forward(event);
        }
        return true;
    }

    void post_event(const krcm::presenter::Event& event) { presenter_->post_event(event); }

    [[nodiscard]] krcm::presenter::Backend backend() const noexcept {
        return presenter_->backend();
    }
    [[nodiscard]] std::uint64_t presentations() const noexcept {
        return presenter_->stats().presents;
    }
    [[nodiscard]] std::uint32_t presentation_width() const noexcept {
        return presenter_->presentation_width();
    }
    [[nodiscard]] std::uint32_t presentation_height() const noexcept {
        return presenter_->presentation_height();
    }
    [[nodiscard]] std::uint64_t presentation_hash() const noexcept {
        return presenter_->presentation_hash();
    }
    [[nodiscard]] bool screenshot_ppm(const std::string& path) const {
        return presenter_->screenshot_ppm(path);
    }

private:
    // Forwards one neutral event into the display device. Only the events the display ABI has a
    // meaning for are forwarded: printable text and the editor keys go through the same
    // push_text/push_key entry points the scripted input uses, a mouse button becomes a cell
    // click, and resize/focus/wheel/quit have no display queue. KeyUp is ignored because the
    // display is a polled character device, not a key-state device.
    void forward(const krcm::presenter::Event& event) {
        switch (event.type) {
            case krcm::presenter::EventType::TextInput:
                forward_text(event);
                return;
            case krcm::presenter::EventType::KeyDown: {
                const std::uint16_t code = krcm::presenter::display_key_code(event.key);
                if (code != 0) {
                    display_.push_key(code);
                }
                return;
            }
            case krcm::presenter::EventType::MouseDown:
                forward_click(event);
                return;
            default:
                return;
        }
    }

    void forward_text(const krcm::presenter::Event& event) {
        if (event.codepoint < kFirstPrintable || event.codepoint > kLastPrintable) {
            return;
        }
        display_.push_text(std::string(1, static_cast<char>(event.codepoint)));
    }

    void forward_click(const krcm::presenter::Event& event) {
        const auto image_width = static_cast<int>(presenter_->presentation_width());
        const auto image_height = static_cast<int>(presenter_->presentation_height());
        const krcm::presenter::Rect fitted = krcm::presenter::fit_rect(
            image_width, image_height, presenter_->window_width(),
            presenter_->window_height());
        if (fitted.empty() || event.x < fitted.x || event.y < fitted.y ||
            event.x >= fitted.x + fitted.width || event.y >= fitted.y + fitted.height) {
            return;  // a click in the letterbox is not on a cell
        }
        const int columns = static_cast<int>(display_.cols());
        const int rows = static_cast<int>(display_.rows());
        int column = (event.x - fitted.x) * columns / fitted.width;
        int row = (event.y - fitted.y) * rows / fitted.height;
        // fit_rect's rounding can put the far border one cell past the end; the host is trusted
        // to queue in-bounds coordinates, so clamp a border click instead of dropping it.
        if (column >= columns) column = columns - 1;
        if (row >= rows) row = rows - 1;
        const std::uint16_t buttons = krcm::presenter::display_button_mask(event.button);
        if (buttons == 0) {
            return;
        }
        display_.push_click(static_cast<std::uint16_t>(row),
                            static_cast<std::uint16_t>(column), buttons);
    }

    krcm::display::TextDisplay& display_;
    std::unique_ptr<krcm::presenter::Presenter> presenter_;
};

DisplaySession::DisplaySession(krcm::display::TextDisplay& display,
                               krcm::presenter::Backend backend, const std::string& title)
    : impl_(std::make_unique<Impl>(display, backend, title)) {}

DisplaySession::~DisplaySession() = default;

bool DisplaySession::valid() const noexcept { return impl_->valid(); }

bool DisplaySession::pump() { return impl_->pump(); }

void DisplaySession::post_event(const krcm::presenter::Event& event) {
    impl_->post_event(event);
}

krcm::presenter::Backend DisplaySession::backend() const noexcept { return impl_->backend(); }

std::uint64_t DisplaySession::presentations() const noexcept { return impl_->presentations(); }

std::uint32_t DisplaySession::presentation_width() const noexcept {
    return impl_->presentation_width();
}

std::uint32_t DisplaySession::presentation_height() const noexcept {
    return impl_->presentation_height();
}

std::uint64_t DisplaySession::presentation_hash() const noexcept {
    return impl_->presentation_hash();
}

bool DisplaySession::screenshot_ppm(const std::string& path) const {
    return impl_->screenshot_ppm(path);
}

}  // namespace kr216
