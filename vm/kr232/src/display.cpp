#include "display.h"

#include <kr232/devices.h>
#include <kr232/frame.h>
#include <kr232/machine.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

// The display host is the only part of kr232 that needs a window, a font or
// platform input, so the presenter stays out of the core and out of this file
// when a headless build configures it off. `KR232_WITH_PRESENTER` is always
// defined by CMake; the off branch is a stub that names the configure option.
#if KR232_HAS_PRESENTER

#include <krcm/presenter/content.h>
#include <krcm/presenter/event.h>
#include <krcm/presenter/frame.h>
#include <krcm/presenter/presenter.h>
#include <krcm/presenter/window.h>

#include <algorithm>

namespace kr232 {
namespace {

// How often a run with no frame commit still pumps the presenter, so a windowed
// run drains its input and a text-mode screen keeps up. A frame commit pumps
// immediately; 1024 instructions is below a frame time on every host this runs
// on and costs one text snapshot of the grid, not one per step.
constexpr std::uint64_t kPumpIntervalSteps = 1024;

// The committed frame as the presenter's FrameAccessor contract wants it
// (kr232-devices.md §5). The view is the aperture's own pixels: no copy and no
// device-model change, and a frame that has never been committed reports no
// pixels, so nothing is presented before the first FLIP.
class DevicesFrameAccessor final : public krcm::presenter::FrameAccessor {
public:
    explicit DevicesFrameAccessor(const Devices& devices) noexcept : devices_(devices) {}

    [[nodiscard]] std::uint32_t frame_width() const noexcept override {
        return devices_.committed_frame().width;
    }
    [[nodiscard]] std::uint32_t frame_height() const noexcept override {
        return devices_.committed_frame().height;
    }
    // The contract's stride is in pixels; the device register is in bytes and a
    // successful FLIP guarantees a multiple of four.
    [[nodiscard]] std::uint32_t frame_stride() const noexcept override {
        return devices_.committed_frame().stride / 4u;
    }
    [[nodiscard]] const std::uint32_t* frame_pixels() const noexcept override {
        const Devices::Frame frame = devices_.committed_frame();
        const std::uint8_t* bytes = devices_.frame_bytes();
        if (frame.number == 0 || bytes == nullptr || (frame.offset % 4u) != 0) {
            return nullptr;
        }
        // The aperture keeps the little-endian XRGB8888 word the guest wrote, which
        // is the presenter's pixel word on every host this machine targets.
        return reinterpret_cast<const std::uint32_t*>(bytes + frame.offset);
    }
    [[nodiscard]] std::uint64_t frame_number() const noexcept override {
        return devices_.committed_frame().number;
    }

private:
    const Devices& devices_;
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
                    "use --display=headless");
            }
            return krcm::presenter::Backend::Auto;
        case DisplayBackend::Auto:
            return krcm::presenter::Backend::Auto;
        case DisplayBackend::Headless:
            return krcm::presenter::Backend::Null;
    }
    return krcm::presenter::Backend::Null;
}

// The pixel size a window opens at: the content it will render, so the default
// 800x600 frame and the 80x30 text grid both fit without an aspect change.
[[nodiscard]] int window_width_for(const Machine& machine, DisplaySource source) {
    const std::uint32_t text = static_cast<std::uint32_t>(machine.display().cols()) *
                               krcm::presenter::EmbeddedGlyphSource::kCellWidth;
    const std::uint32_t frame = machine.devices().committed_frame().width;
    switch (source) {
        case DisplaySource::Framebuffer: return static_cast<int>(frame);
        case DisplaySource::Text: return static_cast<int>(text);
        case DisplaySource::Auto: break;
    }
    return static_cast<int>(std::max(frame, text));
}

[[nodiscard]] int window_height_for(const Machine& machine, DisplaySource source) {
    const std::uint32_t text = static_cast<std::uint32_t>(machine.display().rows()) *
                               krcm::presenter::EmbeddedGlyphSource::kCellHeight;
    const std::uint32_t frame = machine.devices().committed_frame().height;
    switch (source) {
        case DisplaySource::Framebuffer: return static_cast<int>(frame);
        case DisplaySource::Text: return static_cast<int>(text);
        case DisplaySource::Auto: break;
    }
    return static_cast<int>(std::max(frame, text));
}

// The keyboard page's packed event word (kr232-devices.md §6). There is no
// scancode table yet, so the byte stays 0 and a guest uses the ASCII byte and the
// modifiers, which the device contract calls stable.
[[nodiscard]] std::uint32_t keyboard_event(std::uint8_t ascii,
                                           const krcm::presenter::Modifiers& modifiers,
                                           bool released) noexcept {
    std::uint32_t word = static_cast<std::uint32_t>(ascii);
    std::uint32_t mods = 0;
    if (modifiers.shift) mods |= 1u;
    if (modifiers.control) mods |= 2u;
    if (modifiers.alt) mods |= 4u;
    word |= mods << 8;
    if (released) word |= 0x01000000u;  // bits 24-31: 1 = key up
    return word;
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
    Impl(const DisplayOptions& options, const Machine& machine, std::string title)
        : options_(options), accessor_(machine.devices()) {
        krcm::presenter::PresenterConfig config;
        config.backend = backend_for(options_.backend);
        config.window.title = std::move(title);
        config.window.width = window_width_for(machine, options_.source);
        config.window.height = window_height_for(machine, options_.source);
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

    [[nodiscard]] bool tick(Machine& machine, std::uint64_t steps) {
        if (closed_) {
            return false;
        }
        const std::uint64_t number = machine.devices().committed_frame().number;
        const bool due = steps == 0 || number != last_frame_number_ ||
                         (steps % kPumpIntervalSteps) == 0;
        if (!due) {
            return true;
        }
        last_frame_number_ = number;
        select_content(machine);
        if (!presenter_->pump()) {
            closed_ = true;
            return false;
        }
        forward_events(machine);
        return true;
    }

    [[nodiscard]] bool finish(Machine& machine, std::string& error) {
        // The machine loop's last step precedes this call and the window may have
        // closed, in which case the last presented image is the one to keep.
        if (!closed_) {
            select_content(machine);
            (void)presenter_->pump();
        }
        if (options_.screenshot.empty()) {
            return true;
        }
        if (presenter_->presentation_width() == 0 || presenter_->presentation_height() == 0) {
            error = "no frame was presented, so there is nothing to screenshot";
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
        std::string line = "display: ";
        line += last_source_ == DisplaySource::Text ? "text" : "framebuffer";
        line += ' ';
        line += std::to_string(width);
        line += 'x';
        line += std::to_string(height);
        line += " hash ";
        line += frame_hash_text(presenter_->presentation_hash());
        return line;
    }

private:
    // Auto uses the committed frame once anything has flipped and the text display
    // before that: a program that only writes text needs no FLIP to be visible,
    // and a program that draws and flips shows the pixels it committed. The frame
    // enable bit is not part of FrameView, so a disabled commit still presents,
    // exactly as --kr232.frame-hash hashes it.
    [[nodiscard]] DisplaySource resolved_source(const Machine& machine) const {
        if (options_.source != DisplaySource::Auto) {
            return options_.source;
        }
        const Devices::Frame frame = machine.devices().committed_frame();
        const bool committed = frame.number != 0 && machine.devices().frame_bytes() != nullptr;
        return committed ? DisplaySource::Framebuffer : DisplaySource::Text;
    }

    void select_content(Machine& machine) {
        const DisplaySource source = resolved_source(machine);
        if (source == DisplaySource::Text) {
            // The device replaces its TextDisplay when a committed mode changes the
            // grid, so the address is re-read every pump; passing the same address
            // again keeps the presenter's snapshot.
            presenter_->set_content(krcm::presenter::Content::of_text(machine.display()));
        } else {
            presenter_->set_content(krcm::presenter::Content::of_frame(accessor_));
        }
        last_source_ = source;
    }

    void forward_events(Machine& machine) {
        krcm::display::TextDisplay& display = machine.display();
        krcm::presenter::Event event;
        while (presenter_->poll_event(event)) {
            switch (event.type) {
                case krcm::presenter::EventType::TextInput: {
                    if (event.codepoint == 0) {
                        break;
                    }
                    if (event.codepoint <= krcm::display::kMaximumKeyCode) {
                        display.push_key(static_cast<std::uint16_t>(event.codepoint));
                    }
                    const auto ascii = static_cast<std::uint8_t>(
                        event.codepoint <= 0xFFu ? event.codepoint : 0u);
                    if (ascii != 0) {
                        (void)machine.devices().keyboard_push_event(
                            keyboard_event(ascii, event.modifiers, false));
                    }
                    break;
                }
                case krcm::presenter::EventType::KeyDown: {
                    const std::uint16_t code = krcm::presenter::display_key_code(event.key);
                    if (code != 0) {
                        display.push_key(code);
                    }
                    (void)machine.devices().keyboard_push_event(
                        keyboard_event(key_ascii(event), event.modifiers, false));
                    break;
                }
                case krcm::presenter::EventType::KeyUp:
                    (void)machine.devices().keyboard_push_event(
                        keyboard_event(key_ascii(event), event.modifiers, true));
                    break;
                case krcm::presenter::EventType::MouseDown:
                case krcm::presenter::EventType::MouseUp: {
                    // Clicks are cell coordinates: they only map onto the text
                    // content, which is the surface the front end draws the grid on.
                    if (last_source_ != DisplaySource::Text) {
                        break;
                    }
                    std::uint16_t row = 0;
                    std::uint16_t column = 0;
                    if (!cell_for(machine, event, row, column)) {
                        break;
                    }
                    const std::uint16_t buttons =
                        event.type == krcm::presenter::EventType::MouseDown
                            ? krcm::presenter::display_button_mask(event.button)
                            : 0;
                    display.push_click(row, column, buttons);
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
    [[nodiscard]] bool cell_for(const Machine& machine, const krcm::presenter::Event& event,
                                std::uint16_t& row, std::uint16_t& column) const {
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
            cell_column >= static_cast<int>(machine.display().cols()) ||
            cell_row >= static_cast<int>(machine.display().rows())) {
            return false;
        }
        column = static_cast<std::uint16_t>(cell_column);
        row = static_cast<std::uint16_t>(cell_row);
        return true;
    }

    DisplayOptions options_;
    DevicesFrameAccessor accessor_;
    std::unique_ptr<krcm::presenter::Presenter> presenter_;
    std::uint64_t last_frame_number_ = 0;
    DisplaySource last_source_ = DisplaySource::Text;
    bool closed_ = false;
};

DisplayHost::DisplayHost(const DisplayOptions& options, const Machine& machine,
                         std::string title)
    : impl_(std::make_unique<Impl>(options, machine, std::move(title))) {}

DisplayHost::~DisplayHost() = default;

bool DisplayHost::interactive() const noexcept { return impl_->interactive(); }

bool DisplayHost::tick(Machine& machine, std::uint64_t steps) {
    return impl_->tick(machine, steps);
}

bool DisplayHost::finish(Machine& machine, std::string& error) {
    return impl_->finish(machine, error);
}

std::string DisplayHost::summary() const { return impl_->summary(); }

}  // namespace kr232

#else  // !KR232_HAS_PRESENTER

namespace kr232 {

class DisplayHost::Impl {};

DisplayHost::DisplayHost(const DisplayOptions&, const Machine&, std::string) {
    throw std::runtime_error(
        "this kr232 build was configured with -DKR232_WITH_PRESENTER=OFF, so it "
        "has no host display; presentation is on by default, so reconfigure with "
        "the krc-presenter package to run a guest (or to use --screenshot)");
}

DisplayHost::~DisplayHost() = default;

bool DisplayHost::interactive() const noexcept { return false; }

bool DisplayHost::tick(Machine&, std::uint64_t) { return false; }

bool DisplayHost::finish(Machine&, std::string&) { return false; }

std::string DisplayHost::summary() const { return {}; }

}  // namespace kr232

#endif  // KR232_HAS_PRESENTER
