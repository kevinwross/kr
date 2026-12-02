#pragma once

#include <memory>

#include "krcm/presenter/window.h"

// The platform window factories. Exactly one of the platform declarations below
// has a definition in a given build: window_win32.cpp on Windows and
// window_sdl2.cpp on a Linux build with SDL2. window.cpp only calls the one its
// compile definition names.
namespace krcm::presenter::detail {

[[nodiscard]] std::unique_ptr<Window> create_null_window();
[[nodiscard]] std::unique_ptr<Window> create_win32_window();
[[nodiscard]] std::unique_ptr<Window> create_sdl2_window();

}  // namespace krcm::presenter::detail
