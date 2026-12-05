// The SDL2 presenter window. A Linux build always carries it; the installed
// krc-presenter package requires libsdl2-dev to configure (ADR 0074). No debugger
// UI, file picker or host tool is taken from the debugger tree — only the
// window/presenter pattern.

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>

#include "window_internal.h"

namespace krcm::presenter::detail {
namespace {

constexpr int kMinimumWidth = 160;
constexpr int kMinimumHeight = 120;

// The first Unicode code point of an SDL_TEXTINPUT payload, 0 when empty.
[[nodiscard]] std::uint32_t first_codepoint(const char* text) {
    if (text == nullptr || text[0] == '\0') return 0;
    const auto lead = static_cast<unsigned char>(text[0]);
    if (lead < 0x80U) return lead;
    if ((lead & 0xE0U) == 0xC0U && text[1] != '\0') {
        return ((lead & 0x1FU) << 6) |
               (static_cast<unsigned char>(text[1]) & 0x3FU);
    }
    if ((lead & 0xF0U) == 0xE0U && text[1] != '\0' && text[2] != '\0') {
        return ((lead & 0x0FU) << 12) |
               ((static_cast<unsigned char>(text[1]) & 0x3FU) << 6) |
               (static_cast<unsigned char>(text[2]) & 0x3FU);
    }
    return lead;
}

[[nodiscard]] Modifiers current_modifiers(Uint16 modifiers) {
    Modifiers result;
    result.shift = (modifiers & KMOD_SHIFT) != 0;
    result.control = (modifiers & KMOD_CTRL) != 0;
    result.alt = (modifiers & KMOD_ALT) != 0;
    result.meta = (modifiers & KMOD_GUI) != 0;
    return result;
}

// A chord such as Ctrl+C produces no SDL_TEXTINPUT, so the key's printable
// value is recovered from the keycode for the neutral KeyDown event.
[[nodiscard]] std::uint32_t chord_letter(SDL_Keycode keycode, Uint16 modifiers) {
    const bool chord = (modifiers & (KMOD_CTRL | KMOD_ALT | KMOD_GUI)) != 0;
    if (!chord || keycode < 0x20 || keycode >= 0x7F) return 0;
    return static_cast<std::uint32_t>(keycode);
}

class Sdl2Window final : public Window {
public:
    ~Sdl2Window() override { close(); }

    bool open(const WindowConfig& config) override;
    void close() noexcept override;
    [[nodiscard]] bool valid() const noexcept override { return window_ != nullptr; }
    [[nodiscard]] int width() const noexcept override { return width_; }
    [[nodiscard]] int height() const noexcept override { return height_; }

    void set_title(std::string_view title) override;
    bool poll(Event& event) override;
    void present(const FrameView& image) override;
    void resize_client(int width, int height) override;
    void set_resize_unit(int width, int height) override;
    void set_resizable(bool resizable) override;

private:
    void map(const SDL_Event& source, Event& event);
    void recreate_texture(std::uint32_t width, std::uint32_t height);
    void render_last();
    // Rounds the current client size to whole resize units. Called when SDL reports
    // a user-driven size change, so a dragged text window changes its grid in
    // cells; returns true when it asked SDL for a different size.
    bool snap_to_resize_unit();
    void push(Event event) { events_.push_back(std::move(event)); }

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    std::uint32_t texture_width_ = 0;
    std::uint32_t texture_height_ = 0;
    std::uint32_t image_width_ = 0;
    std::uint32_t image_height_ = 0;
    int width_ = 0;
    int height_ = 0;
    int resize_unit_width_ = 0;
    int resize_unit_height_ = 0;
    bool fit_ = true;
    bool quit_pending_ = false;
    // Set while snap_to_resize_unit() applies its own SDL_SetWindowSize, so the
    // resulting SIZE_CHANGED event is absorbed instead of delivered to the host.
    bool snapping_ = false;
    std::deque<Event> events_;
};

bool Sdl2Window::open(const WindowConfig& config) {
    if (config.width <= 0 || config.height <= 0) return false;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return false;
    const std::string title(config.title);
    Uint32 flags = SDL_WINDOW_SHOWN;
    if (config.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    flags |= config.hidden ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN;
    window_ = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED,
                               SDL_WINDOWPOS_CENTERED, config.width, config.height,
                               flags);
    if (window_ == nullptr) {
        SDL_Quit();
        return false;
    }
    SDL_SetWindowMinimumSize(window_, kMinimumWidth, kMinimumHeight);
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
    if (renderer_ == nullptr) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (renderer_ == nullptr) {
        close();
        return false;
    }
    fit_ = config.fit;
    SDL_GetWindowSize(window_, &width_, &height_);
    SDL_StartTextInput();
    return true;
}

void Sdl2Window::close() noexcept {
    if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
    }
    if (renderer_ != nullptr) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_ != nullptr) {
        SDL_StopTextInput();
        SDL_DestroyWindow(window_);
        window_ = nullptr;
        SDL_Quit();
    }
    events_.clear();
}

void Sdl2Window::set_title(std::string_view title) {
    if (window_ != nullptr) {
        SDL_SetWindowTitle(window_, std::string(title).c_str());
    }
}

void Sdl2Window::resize_client(int width, int height) {
    if (window_ == nullptr || width <= 0 || height <= 0) return;
    SDL_SetWindowSize(window_, width, height);
    width_ = width;
    height_ = height;
    render_last();
}

void Sdl2Window::set_resize_unit(int width, int height) {
    resize_unit_width_ = std::max(0, width);
    resize_unit_height_ = std::max(0, height);
}

void Sdl2Window::set_resizable(bool resizable) {
    if (window_ != nullptr) {
        SDL_SetWindowResizable(window_, resizable ? SDL_TRUE : SDL_FALSE);
    }
}

bool Sdl2Window::snap_to_resize_unit() {
    if (window_ == nullptr || resize_unit_width_ <= 0 || resize_unit_height_ <= 0) {
        return false;
    }
    const auto snap = [](int extent, int unit) noexcept {
        return std::max(unit, (extent + unit / 2) / unit * unit);
    };
    const int snapped_width = snap(width_, resize_unit_width_);
    const int snapped_height = snap(height_, resize_unit_height_);
    if (snapped_width == width_ && snapped_height == height_) {
        return false;
    }
    snapping_ = true;
    SDL_SetWindowSize(window_, snapped_width, snapped_height);
    snapping_ = false;
    width_ = snapped_width;
    height_ = snapped_height;
    return true;
}

void Sdl2Window::map(const SDL_Event& source, Event& event) {
    event = Event{};
    switch (source.type) {
    case SDL_QUIT:
        event.type = EventType::Quit;
        break;
    case SDL_WINDOWEVENT:
        switch (source.window.event) {
        case SDL_WINDOWEVENT_CLOSE:
            event.type = EventType::Quit;
            break;
        case SDL_WINDOWEVENT_SIZE_CHANGED:
        case SDL_WINDOWEVENT_RESIZED:
            width_ = source.window.data1;
            height_ = source.window.data2;
            if (snapping_) {
                // This size change came from our own cell snap; the host asked
                // for the snapped size, so it is not a user request to report.
                event.type = EventType::None;
                break;
            }
            event.type = EventType::Resize;
            event.width = static_cast<std::uint32_t>(std::max(0, width_));
            event.height = static_cast<std::uint32_t>(std::max(0, height_));
            break;
        case SDL_WINDOWEVENT_FOCUS_GAINED:
            event.type = EventType::FocusIn;
            break;
        case SDL_WINDOWEVENT_FOCUS_LOST:
            event.type = EventType::FocusOut;
            break;
        default:
            break;
        }
        break;
    case SDL_KEYDOWN: {
        const Key key = key_from_sdl_keycode(source.key.keysym.sym);
        event.type = EventType::KeyDown;
        event.key = key;
        event.modifiers = current_modifiers(source.key.keysym.mod);
        event.codepoint =
            key == Key::None
                ? chord_letter(source.key.keysym.sym, source.key.keysym.mod)
                : 0;
        if (key == Key::None && event.codepoint == 0) {
            event.type = EventType::None;
        }
        break;
    }
    case SDL_KEYUP: {
        const Key key = key_from_sdl_keycode(source.key.keysym.sym);
        event.type = EventType::KeyUp;
        event.key = key;
        event.modifiers = current_modifiers(source.key.keysym.mod);
        if (key == Key::None) {
            event.type = EventType::None;
        }
        break;
    }
    case SDL_TEXTINPUT:
        event.type = EventType::TextInput;
        event.codepoint = first_codepoint(source.text.text);
        if (event.codepoint == 0) {
            event.type = EventType::None;
        }
        break;
    case SDL_MOUSEMOTION:
        event.type = EventType::MouseMove;
        event.x = source.motion.x;
        event.y = source.motion.y;
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        event.type = source.type == SDL_MOUSEBUTTONDOWN ? EventType::MouseDown
                                                        : EventType::MouseUp;
        event.x = source.button.x;
        event.y = source.button.y;
        event.button = source.button.button == SDL_BUTTON_LEFT
                           ? MouseButton::Left
                           : (source.button.button == SDL_BUTTON_RIGHT
                                  ? MouseButton::Right
                                  : MouseButton::Middle);
        break;
    case SDL_MOUSEWHEEL:
        event.type = EventType::MouseWheel;
        {
            int x = 0;
            int y = 0;
            SDL_GetMouseState(&x, &y);
            event.x = x;
            event.y = y;
        }
        event.wheel = source.wheel.y;
        break;
    default:
        break;
    }
}

bool Sdl2Window::poll(Event& event) {
    if (window_ != nullptr) {
        SDL_Event source{};
        while (SDL_PollEvent(&source) != 0) {
            Event mapped;
            map(source, mapped);
            if (mapped.type == EventType::Quit) {
                quit_pending_ = true;
                continue;
            }
            if (mapped.type == EventType::Resize) {
                if (snap_to_resize_unit()) {
                    mapped.width = static_cast<std::uint32_t>(width_);
                    mapped.height = static_cast<std::uint32_t>(height_);
                }
                push(mapped);
                render_last();
                continue;
            }
            if (mapped.type != EventType::None) {
                push(std::move(mapped));
            }
        }
    }
    if (!events_.empty()) {
        event = std::move(events_.front());
        events_.pop_front();
        return true;
    }
    if (quit_pending_) {
        quit_pending_ = false;
        event = Event{};
        event.type = EventType::Quit;
        return true;
    }
    return false;
}

void Sdl2Window::recreate_texture(std::uint32_t width, std::uint32_t height) {
    if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
    }
    if (renderer_ == nullptr || width == 0 || height == 0) return;
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888,
                                 SDL_TEXTUREACCESS_STREAMING,
                                 static_cast<int>(width), static_cast<int>(height));
    if (texture_ != nullptr) {
        // The display ABI's high byte is not interpreted, so the texture must not
        // treat it as alpha.
        SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_NONE);
    }
    texture_width_ = width;
    texture_height_ = height;
}

void Sdl2Window::present(const FrameView& image) {
    if (!image.valid() || renderer_ == nullptr) return;
    image_width_ = image.width();
    image_height_ = image.height();
    if (texture_ == nullptr || texture_width_ != image_width_ ||
        texture_height_ != image_height_) {
        recreate_texture(image_width_, image_height_);
    }
    if (texture_ == nullptr) return;
    const int pitch = static_cast<int>(image.stride() * sizeof(std::uint32_t));
    SDL_UpdateTexture(texture_, nullptr, image.pixels(), pitch);
    render_last();
}

void Sdl2Window::render_last() {
    if (renderer_ == nullptr || texture_ == nullptr || image_width_ == 0 ||
        image_height_ == 0) {
        return;
    }
    int output_width = 0;
    int output_height = 0;
    SDL_GetRendererOutputSize(renderer_, &output_width, &output_height);
    SDL_Rect destination{0, 0, static_cast<int>(image_width_),
                         static_cast<int>(image_height_)};
    if (fit_) {
        const Rect fitted = fit_rect(static_cast<int>(image_width_),
                                     static_cast<int>(image_height_), output_width,
                                     output_height);
        destination = SDL_Rect{fitted.x, fitted.y, fitted.width, fitted.height};
    }
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, &destination);
    SDL_RenderPresent(renderer_);
}

}  // namespace

std::unique_ptr<Window> create_sdl2_window() {
    return std::make_unique<Sdl2Window>();
}

}  // namespace krcm::presenter::detail
