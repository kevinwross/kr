#pragma once

#include <memory>
#include <cstdint>

#include "krcm/presenter/window.h"

// The platform window factories. Exactly one of the platform declarations below
// has a definition in a given build: window_win32.cpp on Windows and
// window_sdl2.cpp on a Linux build with SDL2. window.cpp only calls the one its
// compile definition names.
namespace krcm::presenter::detail {

[[nodiscard]] std::unique_ptr<Window> create_null_window();
[[nodiscard]] std::unique_ptr<Window> create_win32_window();
[[nodiscard]] std::unique_ptr<Window> create_sdl2_window();

// Paints one presented XRGB8888 image into a Win32 memory DC (`memory_dc` is an HDC)
// of the given client size, using the fit policy's destination rectangle. Defined by
// the Win32 backend; declared here so the Win32 paint test can check the real GDI
// destination with a DIB section without opening an OS window.
void paint_frame_win32(void* memory_dc, int client_width, int client_height,
                       int image_width, int image_height, const std::uint32_t* pixels,
                       bool fit);

}  // namespace krcm::presenter::detail
