#include "display_session.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>

#include "krcm/display/text_display.h"
#include "krcm/presenter/content.h"
#include "krcm/presenter/presenter.h"
#include "krcm/presenter/text_window.h"

namespace kr216 {
namespace {

// Printable input arrives as a code point. The display ABI's cells are 8-bit ASCII today
// (kr216-display.md section 10 defers UTF-8), so a wider code has no cell to reach and is
// dropped rather than split into bytes.
constexpr std::uint32_t kFirstPrintable = 0x20;
constexpr std::uint32_t kLastPrintable = 0x7E;

}  // namespace

class DisplaySession::Impl {
public:
    Impl(krcm::display::TextDisplay& display, krcm::presenter::Backend backend,
         const std::string& title, int font_scale)
        : display_(display) {
        krcm::presenter::PresenterConfig config;
        config.backend = backend;
        config.window.title = title;
        // The window opens at the grid's natural size at the shipped font scale, so every
        // cell is one display cell and the font scale is visible instead of fitted away.
        config.font_scale = font_scale;
        const krcm::presenter::TextCellMetrics cells =
            krcm::presenter::text_cell_metrics(krcm::presenter::embedded_glyphs(), font_scale);
        config.window.width = static_cast<int>(display.cols()) *
                              static_cast<int>(cells.width);
        config.window.height = static_cast<int>(display.rows()) *
                               static_cast<int>(cells.height);
        config.window.resizable = true;
        config.window.fit = true;
        config.fit = true;
        config.show_cursor = true;
        presenter_ = std::make_unique<krcm::presenter::Presenter>(config);
        if (presenter_->valid()) {
            presenter_->set_content(krcm::presenter::Content::of_text(display_));
            window_policy_ =
                std::make_unique<krcm::presenter::TextWindowPolicy>(*presenter_, display_);
            window_policy_->set_text(true);
            window_policy_->apply();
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
        // A guest set_grid() between pumps changed the natural size; follow it. This
        // also snaps back a resize a locked grid refused.
        window_policy_->set_text(true);
        window_policy_->apply();
        return true;
    }

    void post_event(const krcm::presenter::Event& event) { presenter_->post_event(event); }

    [[nodiscard]] krcm::presenter::Backend backend() const noexcept {
        return presenter_->backend();
    }
    [[nodiscard]] int window_width() const noexcept { return presenter_->window_width(); }
    [[nodiscard]] int window_height() const noexcept { return presenter_->window_height(); }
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
    // click, and focus/wheel/quit have no display queue. KeyUp is ignored because the display
    // is a polled character device, not a key-state device. A resize is a host-side grid
    // request, not a guest input.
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
            case krcm::presenter::EventType::Resize:
                window_policy_->on_resize(event);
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
        std::uint16_t row = 0;
        std::uint16_t column = 0;
        if (!presenter_->text_cell_at(event.x, event.y, display_.cols(), display_.rows(),
                                      row, column)) {
            return;  // a click in the letterbox is not on a cell
        }
        const std::uint16_t buttons = krcm::presenter::display_button_mask(event.button);
        if (buttons == 0) {
            return;
        }
        display_.push_click(row, column, buttons);
    }

    krcm::display::TextDisplay& display_;
    std::unique_ptr<krcm::presenter::Presenter> presenter_;
    std::unique_ptr<krcm::presenter::TextWindowPolicy> window_policy_;
};

DisplaySession::DisplaySession(krcm::display::TextDisplay& display,
                               krcm::presenter::Backend backend, const std::string& title,
                               int font_scale)
    : impl_(std::make_unique<Impl>(display, backend, title, font_scale)) {}

DisplaySession::~DisplaySession() = default;

bool DisplaySession::valid() const noexcept { return impl_->valid(); }

bool DisplaySession::pump() { return impl_->pump(); }

void DisplaySession::post_event(const krcm::presenter::Event& event) {
    impl_->post_event(event);
}

krcm::presenter::Backend DisplaySession::backend() const noexcept { return impl_->backend(); }

int DisplaySession::window_width() const noexcept { return impl_->window_width(); }

int DisplaySession::window_height() const noexcept { return impl_->window_height(); }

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
