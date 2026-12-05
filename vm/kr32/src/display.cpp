#include "display.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#if defined(KR32_HAS_PRESENTER)

#include <krcm/presenter/content.h>
#include <krcm/presenter/event.h>
#include <krcm/presenter/frame.h>
#include <krcm/presenter/presenter.h>
#include <krcm/presenter/window.h>

#include <krcm/display/text_display.h>

namespace kr32 {
namespace {

// How often a run with no frame commit still pumps the presenter, so a windowed
// run drains its input. A frame commit pumps immediately; this cadence is below a
// frame time on every host this runs on.
constexpr std::uint64_t kPumpIntervalSteps = 1024;

// The committed frame as the presenter's FrameAccessor contract wants it
// (docs/devices.md: XRGB8888 little-endian words). The view is the aperture's own
// pixels: no copy and no device-model change, and a frame that has never been
// committed reports no pixels, so nothing is presented before the first FLIP.
class DevicesFrameAccessor final : public krcm::presenter::FrameAccessor {
public:
    explicit DevicesFrameAccessor(const core::DeviceBus& devices) noexcept
        : devices_(devices) {}

    [[nodiscard]] std::uint32_t frame_width() const noexcept override {
        return devices_.framebuffer().frame().width;
    }
    [[nodiscard]] std::uint32_t frame_height() const noexcept override {
        return devices_.framebuffer().frame().height;
    }
    // The contract's stride is in pixels; the device register is in bytes and a
    // successful FLIP guarantees a multiple of four.
    [[nodiscard]] std::uint32_t frame_stride() const noexcept override {
        return devices_.framebuffer().frame().stride / 4u;
    }
    [[nodiscard]] const std::uint32_t* frame_pixels() const noexcept override {
        const core::FramebufferDevice& framebuffer = devices_.framebuffer();
        const core::FramebufferDevice::CommittedFrame frame = framebuffer.frame();
        const std::span<const std::uint8_t> bytes = framebuffer.frame_pixels();
        if (frame.number == 0 || bytes.empty() || (frame.offset % 4u) != 0) {
            return nullptr;
        }
        return reinterpret_cast<const std::uint32_t*>(bytes.data());
    }
    [[nodiscard]] std::uint64_t frame_number() const noexcept override {
        return devices_.framebuffer().frame().number;
    }

private:
    const core::DeviceBus& devices_;
};

[[nodiscard]] krcm::presenter::Backend backend_for(DisplayBackend requested) {
    switch (requested) {
        case DisplayBackend::Window:
            // Auto resolves to the backend compiled into the package; a null-only
            // package would run headless silently, which is not what "window" asks
            // for, so that case is a host error the CLI reports.
            if (krcm::presenter::compiled_backend() == krcm::presenter::Backend::Null) {
                throw std::runtime_error(
                    "this build of krc-presenter has no window backend; "
                    "use --display null");
            }
            return krcm::presenter::Backend::Auto;
        case DisplayBackend::Auto:
            return krcm::presenter::Backend::Auto;
        case DisplayBackend::Headless:
            return krcm::presenter::Backend::Null;
    }
    return krcm::presenter::Backend::Null;
}

// The pixel size a window opens at: the committed content once the guest has
// flipped, the text grid while the common display is the source, and the device's
// default surface before either (kr32OS opens at its 800x600 text grid, which is
// the same size).
[[nodiscard]] bool has_committed_frame(const core::DeviceBus& devices) {
    const core::FramebufferDevice& framebuffer = devices.framebuffer();
    return framebuffer.frame().number != 0 && !framebuffer.frame_pixels().empty();
}

[[nodiscard]] int window_width_for(const core::DeviceBus& devices,
                                   const krcm::display::TextDisplay* text,
                                   DisplaySource source) {
    const core::FramebufferDevice& framebuffer = devices.framebuffer();
    if (source == DisplaySource::Framebuffer) {
        return static_cast<int>(framebuffer.frame().number == 0 ? framebuffer.width()
                                                                : framebuffer.frame().width);
    }
    if (text != nullptr && (source == DisplaySource::Text ||
                            (source == DisplaySource::Auto && !has_committed_frame(devices)))) {
        return static_cast<int>(text->cols()) *
               static_cast<int>(krcm::presenter::EmbeddedGlyphSource::kCellWidth);
    }
    return static_cast<int>(framebuffer.frame().number == 0 ? framebuffer.width()
                                                            : framebuffer.frame().width);
}

[[nodiscard]] int window_height_for(const core::DeviceBus& devices,
                                    const krcm::display::TextDisplay* text,
                                    DisplaySource source) {
    const core::FramebufferDevice& framebuffer = devices.framebuffer();
    if (source == DisplaySource::Framebuffer) {
        return static_cast<int>(framebuffer.frame().number == 0 ? framebuffer.height()
                                                                : framebuffer.frame().height);
    }
    if (text != nullptr && (source == DisplaySource::Text ||
                            (source == DisplaySource::Auto && !has_committed_frame(devices)))) {
        return static_cast<int>(text->rows()) *
               static_cast<int>(krcm::presenter::EmbeddedGlyphSource::kCellHeight);
    }
    return static_cast<int>(framebuffer.frame().number == 0 ? framebuffer.height()
                                                            : framebuffer.frame().height);
}

// The keyboard page's packed event word (docs/devices.md: ASCII 0..7, modifiers
// 8..15, scancode 16..23, type 24..31 with 0 down and 1 up).
[[nodiscard]] std::uint32_t keyboard_event(std::uint8_t ascii,
                                           const krcm::presenter::Modifiers& modifiers,
                                           bool released) noexcept {
    std::uint32_t mods = 0;
    if (modifiers.shift) mods |= 1u;
    if (modifiers.control) mods |= 2u;
    if (modifiers.alt) mods |= 4u;
    return core::KeyboardDevice::pack_event(ascii, static_cast<std::uint8_t>(mods), 0,
                                            released ? 1 : 0);
}

// The ASCII byte of a non-text key: a key that produces no character carries 0.
[[nodiscard]] std::uint8_t key_ascii(const krcm::presenter::Event& event) noexcept {
    if (event.codepoint != 0 && event.codepoint <= 0xFFu) {
        return static_cast<std::uint8_t>(event.codepoint);
    }
    switch (event.key) {
        case krcm::presenter::Key::Backspace: return 8;
        case krcm::presenter::Key::Tab: return 9;
        case krcm::presenter::Key::Enter: return 13;
        case krcm::presenter::Key::Escape: return 27;
        default: return 0;
    }
}

}  // namespace

class DisplayHost::Impl {
public:
    Impl(const DisplayOptions& options, const core::DeviceBus& devices,
         krcm::display::TextDisplay* text, std::string title)
        : options_(options), accessor_(devices), text_(text) {
        krcm::presenter::PresenterConfig config;
        config.backend = backend_for(options_.backend);
        config.window.title = std::move(title);
        config.window.width = window_width_for(devices, text_, options_.source);
        config.window.height = window_height_for(devices, text_, options_.source);
        config.fit = true;
        config.show_cursor = true;
        presenter_ = std::make_unique<krcm::presenter::Presenter>(config);
        if (!presenter_->valid()) {
            throw std::runtime_error("the display window could not be created");
        }
    }

    [[nodiscard]] bool interactive() const noexcept {
        return presenter_->backend() != krcm::presenter::Backend::Null;
    }

    [[nodiscard]] bool tick(core::DeviceBus& devices, std::uint64_t steps) {
        if (closed_) {
            return false;
        }
        const std::uint64_t number = devices.framebuffer().frame().number;
        // The text grid has no frame counter, so it is presented on the step
        // cadence; the presenter's own cell diff keeps that cheap.
        const bool due = steps == 0 || number != last_frame_number_ ||
                         (steps % kPumpIntervalSteps) == 0;
        if (!due) {
            return true;
        }
        last_frame_number_ = number;
        select_content(devices);
        if (!presenter_->pump()) {
            closed_ = true;
            return false;
        }
        forward_events(devices);
        return true;
    }

    [[nodiscard]] bool finish(core::DeviceBus& devices, std::string& error) {
        // The machine loop's last step precedes this call and the window may have
        // closed, in which case the last presented image is the one to keep.
        if (!closed_) {
            select_content(devices);
            (void)presenter_->pump();
        }
        if (options_.screenshot.empty()) {
            return true;
        }
        if (presenter_->presentation_width() == 0 || presenter_->presentation_height() == 0) {
            error = "no content was presented, so there is nothing to screenshot";
            return false;
        }
        if (!presenter_->screenshot_ppm(options_.screenshot)) {
            error = "cannot write screenshot '" + options_.screenshot + "'";
            return false;
        }
        return true;
    }

    [[nodiscard]] std::string summary() const {
        const std::uint32_t width = presenter_->presentation_width();
        const std::uint32_t height = presenter_->presentation_height();
        if (width == 0 || height == 0) {
            return {};
        }
        std::string line = text_presented_ ? "display: text " : "display: framebuffer ";
        line += std::to_string(width);
        line += 'x';
        line += std::to_string(height);
        line += " hash ";
        line += frame_hash_text(presenter_->presentation_hash());
        return line;
    }

private:
    // `auto` is the framebuffer once the guest has committed a frame and the
    // common display's text grid before that. A guest that only calls display_*
    // never flips, so its screen is the grid with no special option.
    [[nodiscard]] bool resolve_text(const core::DeviceBus& devices) const {
        if (text_ == nullptr) {
            return false;
        }
        if (options_.source == DisplaySource::Framebuffer) {
            return false;
        }
        return !has_committed_frame(devices);
    }

    void select_content(core::DeviceBus& devices) {
        text_presented_ = resolve_text(devices);
        if (text_presented_) {
            presenter_->set_content(krcm::presenter::Content::of_text(*text_));
        } else {
            presenter_->set_content(krcm::presenter::Content::of_frame(accessor_));
        }
    }

    void forward_events(core::DeviceBus& devices) {
        krcm::presenter::Event event;
        while (presenter_->poll_event(event)) {
            switch (event.type) {
                case krcm::presenter::EventType::TextInput: {
                    if (event.codepoint == 0) {
                        break;
                    }
                    if (text_ != nullptr &&
                        event.codepoint <= krcm::display::kMaximumKeyCode) {
                        text_->push_key(static_cast<std::uint16_t>(event.codepoint));
                    }
                    if (event.codepoint <= 0xFFu) {
                        (void)devices.keyboard().push_event(keyboard_event(
                            static_cast<std::uint8_t>(event.codepoint), event.modifiers,
                            false));
                    }
                    break;
                }
                case krcm::presenter::EventType::KeyDown: {
                    if (text_ != nullptr) {
                        const std::uint16_t code =
                            krcm::presenter::display_key_code(event.key);
                        if (code != 0) {
                            text_->push_key(code);
                        }
                    }
                    (void)devices.keyboard().push_event(
                        keyboard_event(key_ascii(event), event.modifiers, false));
                    break;
                }
                case krcm::presenter::EventType::KeyUp:
                    (void)devices.keyboard().push_event(
                        keyboard_event(key_ascii(event), event.modifiers, true));
                    break;
                case krcm::presenter::EventType::MouseDown:
                case krcm::presenter::EventType::MouseUp: {
                    // Clicks are cell coordinates on the content the front end
                    // draws, so only the text grid has a guest destination; the
                    // MMIO pointer page is still reserved (docs/devices.md).
                    if (text_ == nullptr || !text_presented_) {
                        break;
                    }
                    std::uint16_t row = 0;
                    std::uint16_t column = 0;
                    if (!cell_for(event, row, column)) {
                        break;
                    }
                    const std::uint16_t buttons =
                        event.type == krcm::presenter::EventType::MouseDown
                            ? krcm::presenter::display_button_mask(event.button)
                            : 0;
                    text_->push_click(row, column, buttons);
                    break;
                }
                case krcm::presenter::EventType::None:
                case krcm::presenter::EventType::Quit:
                case krcm::presenter::EventType::Resize:
                case krcm::presenter::EventType::MouseMove:
                case krcm::presenter::EventType::MouseWheel:
                case krcm::presenter::EventType::FocusIn:
                case krcm::presenter::EventType::FocusOut:
                    break;
            }
        }
    }

    // Maps a client-area pixel to a text cell through the presenter's aspect fit.
    // The window is resizable, so the mapping is recomputed for every click.
    [[nodiscard]] bool cell_for(const krcm::presenter::Event& event, std::uint16_t& row,
                                std::uint16_t& column) const {
        const int image_width = static_cast<int>(presenter_->presentation_width());
        const int image_height = static_cast<int>(presenter_->presentation_height());
        const int client_width = presenter_->window_width();
        const int client_height = presenter_->window_height();
        const krcm::presenter::Rect rect =
            krcm::presenter::fit_rect(image_width, image_height, client_width, client_height);
        if (rect.empty() || event.x < rect.x || event.y < rect.y ||
            event.x >= rect.x + rect.width || event.y >= rect.y + rect.height) {
            return false;
        }
        const int image_x = (event.x - rect.x) * image_width / rect.width;
        const int image_y = (event.y - rect.y) * image_height / rect.height;
        const auto cell_width = static_cast<int>(
            krcm::presenter::EmbeddedGlyphSource::kCellWidth);
        const auto cell_height = static_cast<int>(
            krcm::presenter::EmbeddedGlyphSource::kCellHeight);
        const int cell_column = image_x / cell_width;
        const int cell_row = image_y / cell_height;
        if (cell_column < 0 || cell_row < 0 ||
            cell_column >= static_cast<int>(text_->cols()) ||
            cell_row >= static_cast<int>(text_->rows())) {
            return false;
        }
        column = static_cast<std::uint16_t>(cell_column);
        row = static_cast<std::uint16_t>(cell_row);
        return true;
    }

    DisplayOptions options_;
    DevicesFrameAccessor accessor_;
    krcm::display::TextDisplay* text_ = nullptr;
    std::unique_ptr<krcm::presenter::Presenter> presenter_;
    std::uint64_t last_frame_number_ = 0;
    bool text_presented_ = false;
    bool closed_ = false;
};

DisplayHost::DisplayHost(const DisplayOptions& options, const core::DeviceBus& devices,
                         std::string title, krcm::display::TextDisplay* text)
    : impl_(std::make_unique<Impl>(options, devices, text, std::move(title))) {}

DisplayHost::~DisplayHost() = default;

bool DisplayHost::interactive() const noexcept { return impl_->interactive(); }

bool DisplayHost::tick(core::DeviceBus& devices, std::uint64_t steps) {
    return impl_->tick(devices, steps);
}

bool DisplayHost::finish(core::DeviceBus& devices, std::string& error) {
    return impl_->finish(devices, error);
}

std::string DisplayHost::summary() const { return impl_->summary(); }

}  // namespace kr32

#else  // !KR32_HAS_PRESENTER

namespace kr32 {

class DisplayHost::Impl {};

DisplayHost::DisplayHost(const DisplayOptions&, const core::DeviceBus&, std::string,
                         krcm::display::TextDisplay*) {
    throw std::runtime_error(
        "this kr32 build was configured with -DKR32_WITH_PRESENTER=OFF, so it "
        "has no host display; presentation is on by default, so reconfigure with "
        "the krc-presenter package to run a guest (or to use --screenshot)");
}

DisplayHost::~DisplayHost() = default;

bool DisplayHost::interactive() const noexcept { return false; }

bool DisplayHost::tick(core::DeviceBus&, std::uint64_t) { return false; }

bool DisplayHost::finish(core::DeviceBus&, std::string&) { return false; }

std::string DisplayHost::summary() const { return {}; }

}  // namespace kr32

#endif  // KR32_HAS_PRESENTER

// The frame hash does not need the presenter: --dump frame-hash is a headless
// observation of the device model, exactly as it is on kr232.
namespace kr32 {
namespace {

constexpr std::uint64_t kFnvOffset = 0xCBF29CE484222325ull;
constexpr std::uint64_t kFnvPrime = 0x00000100000001B3ull;

}  // namespace

std::uint64_t frame_hash(const core::DeviceBus& devices) {
    std::uint64_t hash = kFnvOffset;
    const core::FramebufferDevice& framebuffer = devices.framebuffer();
    const core::FramebufferDevice::CommittedFrame frame = framebuffer.frame();
    const std::span<const std::uint8_t> pixels = framebuffer.frame_pixels();
    if (frame.number == 0 || pixels.empty()) {
        return hash;  // nothing has been committed yet: a stable empty hash
    }
    const std::size_t row_bytes = static_cast<std::size_t>(frame.width) * 4u;
    for (std::uint64_t y = 0; y < frame.height; ++y) {
        const std::size_t row = static_cast<std::size_t>(frame.stride) * y;
        for (std::size_t i = 0; i < row_bytes && row + i < pixels.size(); ++i) {
            hash ^= pixels[row + i];
            hash *= kFnvPrime;
        }
    }
    return hash;
}

std::string frame_hash_text(std::uint64_t hash) {
    static const char* digits = "0123456789abcdef";
    std::string text(16, '0');
    for (unsigned i = 0; i < 16; ++i) {
        text[15 - i] = digits[(hash >> (4 * i)) & 0xFu];
    }
    return text;
}

}  // namespace kr32
