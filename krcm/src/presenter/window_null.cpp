#include <string>
#include <utility>

#include "window_internal.h"

namespace krcm::presenter::detail {
namespace {

// The headless window: it accepts a present and keeps nothing. Event production
// is the caller's job through Presenter::post_event, which is what makes a
// null-backend run deterministic.
class NullWindow final : public Window {
public:
    bool open(const WindowConfig& config) override {
        if (config.width <= 0 || config.height <= 0) return false;
        config_ = config;
        opened_ = true;
        return true;
    }

    void close() noexcept override { opened_ = false; }

    [[nodiscard]] bool valid() const noexcept override { return opened_; }
    [[nodiscard]] int width() const noexcept override { return config_.width; }
    [[nodiscard]] int height() const noexcept override { return config_.height; }

    void set_title(std::string_view title) override {
        config_.title = std::string(title);
    }

    // The null window records a requested client size so a headless test observes
    // the same host policy the platform backends apply: a grid change or a locked
    // snap is visible through Presenter::window_width()/window_height().
    void resize_client(int width, int height) override {
        if (width > 0 && height > 0) {
            config_.width = width;
            config_.height = height;
        }
    }

    void set_resize_unit(int width, int height) override {
        (void)width;
        (void)height;
    }

    void set_resizable(bool resizable) override { (void)resizable; }

    bool poll(Event& event) override {
        (void)event;
        return false;
    }

    void present(const FrameView& image) override {
        if (!opened_ || !image.valid()) return;
    }

private:
    WindowConfig config_;
    bool opened_ = false;
};

}  // namespace

std::unique_ptr<Window> create_null_window() {
    return std::make_unique<NullWindow>();
}

}  // namespace krcm::presenter::detail
