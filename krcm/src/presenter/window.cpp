#include "krcm/presenter/window.h"

#include <algorithm>
#include <cmath>

#include "window_internal.h"

namespace krcm::presenter {

Backend compiled_backend() noexcept {
#if defined(KRC_PRESENTER_HAS_WIN32)
    return Backend::Win32;
#elif defined(KRC_PRESENTER_HAS_SDL2)
    return Backend::Sdl2;
#else
    return Backend::Null;
#endif
}

bool backend_available(Backend backend) noexcept {
    switch (backend) {
    case Backend::Auto:
    case Backend::Null:
        return true;
    case Backend::Win32:
    case Backend::Sdl2:
        return backend == compiled_backend();
    }
    return false;
}

std::string_view backend_name(Backend backend) noexcept {
    switch (backend) {
    case Backend::Auto: return "auto";
    case Backend::Null: return "null";
    case Backend::Win32: return "win32";
    case Backend::Sdl2: return "sdl2";
    }
    return "auto";
}

Rect fit_rect(int source_width, int source_height, int destination_width,
              int destination_height) noexcept {
    if (source_width <= 0 || source_height <= 0 || destination_width <= 0 ||
        destination_height <= 0) {
        return {};
    }
    const double scale = std::min(
        static_cast<double>(destination_width) / static_cast<double>(source_width),
        static_cast<double>(destination_height) / static_cast<double>(source_height));
    const int width = std::max(1, static_cast<int>(std::lround(source_width * scale)));
    const int height = std::max(1, static_cast<int>(std::lround(source_height * scale)));
    return Rect{(destination_width - width) / 2, (destination_height - height) / 2,
                width, height};
}

Rect present_rect(int image_width, int image_height, int client_width, int client_height,
                  bool fit) noexcept {
    if (image_width <= 0 || image_height <= 0 || client_width <= 0 ||
        client_height <= 0) {
        return {};
    }
    if (fit) {
        return fit_rect(image_width, image_height, client_width, client_height);
    }
    return Rect{0, 0, client_width, client_height};
}

std::unique_ptr<Window> create_window(Backend backend) {
    if (backend == Backend::Auto) {
        backend = compiled_backend();
    }
    switch (backend) {
    case Backend::Null: return detail::create_null_window();
#if defined(KRC_PRESENTER_HAS_WIN32)
    case Backend::Win32: return detail::create_win32_window();
#endif
#if defined(KRC_PRESENTER_HAS_SDL2)
    case Backend::Sdl2: return detail::create_sdl2_window();
#endif
    default: return nullptr;
    }
}

}  // namespace krcm::presenter
