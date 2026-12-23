// The Win32 presenter window (ADR 0074). Windows builds carry this backend and
// no SDL2 DLL: the presenter binds to user32/gdi32 directly.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "window_internal.h"

namespace krcm::presenter::detail {
namespace {

constexpr wchar_t kWindowClass[] = L"KrcPresenterWin32Window";
constexpr int kMinimumWidth = 160;
constexpr int kMinimumHeight = 120;

[[nodiscard]] std::wstring widen(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                         static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                        result.data(), size);
    return result;
}

[[nodiscard]] Modifiers current_modifiers() {
    Modifiers modifiers;
    modifiers.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    modifiers.control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    modifiers.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    modifiers.meta = (GetKeyState(VK_LWIN) & 0x8000) != 0 ||
                     (GetKeyState(VK_RWIN) & 0x8000) != 0;
    return modifiers;
}

class Win32Window final : public Window {
public:
    ~Win32Window() override { close(); }

    bool open(const WindowConfig& config) override;
    void close() noexcept override;
    [[nodiscard]] bool valid() const noexcept override { return hwnd_ != nullptr; }
    [[nodiscard]] int width() const noexcept override { return client_width_; }
    [[nodiscard]] int height() const noexcept override { return client_height_; }

    void set_title(std::string_view title) override;
    bool poll(Event& event) override;
    void present(const FrameView& image) override;
    void resize_client(int width, int height) override;
    void set_resize_unit(int width, int height) override;
    void set_resizable(bool resizable) override;

private:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam);
    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);
    void paint();
    void release_back_buffer() noexcept;
    void ensure_back_buffer(HDC reference, int width, int height);
    void push(Event event) { events_.push_back(std::move(event)); }

    HWND hwnd_ = nullptr;
    std::wstring title_;
    int client_width_ = 0;
    int client_height_ = 0;
    // The non-client border of the current style, so a client size can be
    // converted to a window rectangle when snapping a drag.
    int border_x_ = 0;
    int border_y_ = 0;
    int resize_unit_width_ = 0;
    int resize_unit_height_ = 0;
    bool fit_ = true;
    bool quit_pending_ = false;
    std::deque<Event> events_;
    std::vector<std::uint32_t> pixels_;
    int image_width_ = 0;
    int image_height_ = 0;
    HDC memory_dc_ = nullptr;
    HBITMAP memory_bitmap_ = nullptr;
    HGDIOBJ previous_bitmap_ = nullptr;
    int buffer_width_ = 0;
    int buffer_height_ = 0;
};

bool Win32Window::open(const WindowConfig& config) {
    if (config.width <= 0 || config.height <= 0) return false;
    title_ = widen(config.title);
    fit_ = config.fit;
    client_width_ = config.width;
    client_height_ = config.height;

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &Win32Window::window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kWindowClass;
    if (RegisterClassExW(&window_class) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    RECT bounds{0, 0, config.width, config.height};
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!config.resizable) {
        // A locked text grid disables the user's resize affordance from the start.
        style &= ~static_cast<DWORD>(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    AdjustWindowRect(&bounds, style, FALSE);
    hwnd_ = CreateWindowExW(0, kWindowClass, title_.c_str(), style, CW_USEDEFAULT,
                            CW_USEDEFAULT, bounds.right - bounds.left,
                            bounds.bottom - bounds.top, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) return false;
    // The border is what separates the client size from the window rectangle; a
    // snapped drag computes one from the other.
    RECT window_rect{};
    RECT client_rect{};
    if (GetWindowRect(hwnd_, &window_rect) != FALSE &&
        GetClientRect(hwnd_, &client_rect) != FALSE) {
        border_x_ = (window_rect.right - window_rect.left) -
                    (client_rect.right - client_rect.left);
        border_y_ = (window_rect.bottom - window_rect.top) -
                    (client_rect.bottom - client_rect.top);
    }
    if (!config.hidden) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }
    return true;
}

void Win32Window::close() noexcept {
    release_back_buffer();
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    events_.clear();
}

void Win32Window::set_title(std::string_view title) {
    title_ = widen(title);
    if (hwnd_ != nullptr) {
        SetWindowTextW(hwnd_, title_.c_str());
    }
}

void Win32Window::resize_client(int width, int height) {
    if (hwnd_ == nullptr || width <= 0 || height <= 0) return;
    RECT frame{0, 0, width, height};
    AdjustWindowRect(&frame, static_cast<DWORD>(GetWindowLongW(hwnd_, GWL_STYLE)), FALSE);
    SetWindowPos(hwnd_, nullptr, 0, 0, frame.right - frame.left,
                 frame.bottom - frame.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Win32Window::set_resize_unit(int width, int height) {
    resize_unit_width_ = std::max(0, width);
    resize_unit_height_ = std::max(0, height);
}

void Win32Window::set_resizable(bool resizable) {
    if (hwnd_ == nullptr) return;
    LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
    if (resizable) {
        style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    } else {
        style &= ~static_cast<LONG_PTR>(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    SetWindowLongPtrW(hwnd_, GWL_STYLE, style);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                     SWP_FRAMECHANGED);
    // Removing or adding a border changes the client/window offset.
    RECT window_rect{};
    RECT client_rect{};
    if (GetWindowRect(hwnd_, &window_rect) != FALSE &&
        GetClientRect(hwnd_, &client_rect) != FALSE) {
        border_x_ = (window_rect.right - window_rect.left) -
                    (client_rect.right - client_rect.left);
        border_y_ = (window_rect.bottom - window_rect.top) -
                    (client_rect.bottom - client_rect.top);
        client_width_ = client_rect.right - client_rect.left;
        client_height_ = client_rect.bottom - client_rect.top;
    }
}

bool Win32Window::poll(Event& event) {
    if (hwnd_ != nullptr) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
            if (message.message == WM_QUIT) {
                quit_pending_ = true;
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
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

void Win32Window::present(const FrameView& image) {
    if (!image.valid()) return;
    image_width_ = static_cast<int>(image.width());
    image_height_ = static_cast<int>(image.height());
    pixels_.resize(static_cast<std::size_t>(image_width_) *
                   static_cast<std::size_t>(image_height_));
    for (int row = 0; row < image_height_; ++row) {
        const std::uint32_t* line =
            image.pixels() + static_cast<std::size_t>(row) * image.stride();
        std::copy(line, line + image_width_,
                  pixels_.begin() + static_cast<std::size_t>(row) * image_width_);
    }
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void Win32Window::release_back_buffer() noexcept {
    if (memory_dc_ == nullptr) return;
    if (previous_bitmap_ != nullptr) {
        SelectObject(memory_dc_, previous_bitmap_);
        previous_bitmap_ = nullptr;
    }
    if (memory_bitmap_ != nullptr) {
        DeleteObject(memory_bitmap_);
        memory_bitmap_ = nullptr;
    }
    DeleteDC(memory_dc_);
    memory_dc_ = nullptr;
    buffer_width_ = 0;
    buffer_height_ = 0;
}

void Win32Window::ensure_back_buffer(HDC reference, int width, int height) {
    if (memory_dc_ != nullptr && buffer_width_ == width && buffer_height_ == height) {
        return;
    }
    release_back_buffer();
    memory_dc_ = CreateCompatibleDC(reference);
    if (memory_dc_ == nullptr) return;
    memory_bitmap_ = CreateCompatibleBitmap(reference, width, height);
    if (memory_bitmap_ == nullptr) {
        DeleteDC(memory_dc_);
        memory_dc_ = nullptr;
        return;
    }
    previous_bitmap_ = SelectObject(memory_dc_, memory_bitmap_);
    buffer_width_ = width;
    buffer_height_ = height;
}

void Win32Window::paint() {
    if (hwnd_ == nullptr) return;
    PAINTSTRUCT paint_struct{};
    HDC dc = BeginPaint(hwnd_, &paint_struct);
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int client_width = client.right - client.left;
    const int client_height = client.bottom - client.top;
    if (client_width <= 0 || client_height <= 0) {
        EndPaint(hwnd_, &paint_struct);
        return;
    }
    ensure_back_buffer(dc, client_width, client_height);
    if (memory_dc_ == nullptr) {
        EndPaint(hwnd_, &paint_struct);
        return;
    }
    // The back buffer is painted whole and blitted once: the window never shows a
    // black frame between clearing and drawing.
    const auto background = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RECT full{0, 0, client_width, client_height};
    FillRect(memory_dc_, &full, background);
    if (image_width_ > 0 && image_height_ > 0 && !pixels_.empty()) {
        paint_frame_win32(memory_dc_, client_width, client_height, image_width_,
                          image_height_, pixels_.data(), fit_);
    }
    BitBlt(dc, 0, 0, client_width, client_height, memory_dc_, 0, 0, SRCCOPY);
    EndPaint(hwnd_, &paint_struct);
}

LRESULT CALLBACK Win32Window::window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                          LPARAM lparam) {
    Win32Window* window = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        window = static_cast<Win32Window*>(create->lpCreateParams);
        window->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    } else {
        window = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (window != nullptr) {
        return window->handle(message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT Win32Window::handle(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize.x = kMinimumWidth;
        info->ptMinTrackSize.y = kMinimumHeight;
        return 0;
    }
    case WM_SIZING: {
        // Snap a user drag to whole resize units (one text cell, when the host
        // set them) so a text window changes its grid in cells, not pixels.
        if (resize_unit_width_ <= 0 || resize_unit_height_ <= 0) {
            return TRUE;
        }
        auto* rect = reinterpret_cast<RECT*>(lparam);
        const LONG outer_width = rect->right - rect->left;
        const LONG outer_height = rect->bottom - rect->top;
        if (outer_width <= 0 || outer_height <= 0) {
            return TRUE;
        }
        const int client_width =
            std::max(1, static_cast<int>(outer_width) - border_x_);
        const int client_height =
            std::max(1, static_cast<int>(outer_height) - border_y_);
        const auto snap = [](int extent, int unit) noexcept {
            const int rounded = (extent + unit / 2) / unit * unit;
            return std::max(unit, rounded);
        };
        const int snapped_width = snap(client_width, resize_unit_width_);
        const int snapped_height = snap(client_height, resize_unit_height_);
        if (snapped_width == client_width && snapped_height == client_height) {
            return TRUE;
        }
        const int window_width = snapped_width + border_x_;
        const int window_height = snapped_height + border_y_;
        const bool moves_left =
            wparam == WMSZ_LEFT || wparam == WMSZ_TOPLEFT || wparam == WMSZ_BOTTOMLEFT;
        const bool moves_top =
            wparam == WMSZ_TOP || wparam == WMSZ_TOPLEFT || wparam == WMSZ_TOPRIGHT;
        if (moves_left) {
            rect->left = rect->right - window_width;
        } else {
            rect->right = rect->left + window_width;
        }
        if (moves_top) {
            rect->top = rect->bottom - window_height;
        } else {
            rect->bottom = rect->top + window_height;
        }
        return TRUE;
    }
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) {
            client_width_ = static_cast<int>(LOWORD(lparam));
            client_height_ = static_cast<int>(HIWORD(lparam));
            Event event;
            event.type = EventType::Resize;
            event.width = static_cast<std::uint32_t>(std::max(0, client_width_));
            event.height = static_cast<std::uint32_t>(std::max(0, client_height_));
            push(event);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint();
        return 0;
    case WM_SETFOCUS: {
        Event event;
        event.type = EventType::FocusIn;
        push(event);
        return 0;
    }
    case WM_KILLFOCUS: {
        Event event;
        event.type = EventType::FocusOut;
        push(event);
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN: {
        Event event;
        event.type = EventType::MouseDown;
        event.x = GET_X_LPARAM(lparam);
        event.y = GET_Y_LPARAM(lparam);
        event.button = message == WM_LBUTTONDOWN
                           ? MouseButton::Left
                           : (message == WM_RBUTTONDOWN ? MouseButton::Right
                                                        : MouseButton::Middle);
        event.modifiers = current_modifiers();
        push(event);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP: {
        Event event;
        event.type = EventType::MouseUp;
        event.x = GET_X_LPARAM(lparam);
        event.y = GET_Y_LPARAM(lparam);
        event.button = message == WM_LBUTTONUP
                           ? MouseButton::Left
                           : (message == WM_RBUTTONUP ? MouseButton::Right
                                                      : MouseButton::Middle);
        event.modifiers = current_modifiers();
        push(event);
        return 0;
    }
    case WM_MOUSEMOVE: {
        Event event;
        event.type = EventType::MouseMove;
        event.x = GET_X_LPARAM(lparam);
        event.y = GET_Y_LPARAM(lparam);
        event.modifiers = current_modifiers();
        push(event);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(hwnd_, &point);
        Event event;
        event.type = EventType::MouseWheel;
        event.x = point.x;
        event.y = point.y;
        event.wheel = GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
        event.modifiers = current_modifiers();
        push(event);
        return 0;
    }
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN: {
        const Key key = key_from_win32_virtual(static_cast<std::uint32_t>(wparam));
        if (key != Key::None) {
            Event event;
            event.type = EventType::KeyDown;
            event.key = key;
            event.modifiers = current_modifiers();
            push(event);
        }
        // A system key keeps its default meaning (Alt+F4 closes, the window menu
        // opens) as well as being reported.
        if (message == WM_SYSKEYDOWN) {
            return DefWindowProcW(hwnd_, message, wparam, lparam);
        }
        return 0;
    }
    case WM_SYSKEYUP:
    case WM_KEYUP: {
        const Key key = key_from_win32_virtual(static_cast<std::uint32_t>(wparam));
        if (key != Key::None) {
            Event event;
            event.type = EventType::KeyUp;
            event.key = key;
            event.modifiers = current_modifiers();
            push(event);
        }
        if (message == WM_SYSKEYUP) {
            return DefWindowProcW(hwnd_, message, wparam, lparam);
        }
        return 0;
    }
    case WM_CHAR: {
        // Control characters arrive as the matching KeyDown; only one printable BMP
        // code point (event.h) becomes neutral TextInput. WM_CHAR delivers UTF-16
        // code units, so the surrogate halves of a non-BMP character are dropped
        // explicitly here rather than paired or emitted as partial code points.
        const std::uint32_t codepoint =
            krcm::presenter::text_codepoint_from_win32(static_cast<std::uint32_t>(wparam));
        if (codepoint != 0) {
            Event event;
            event.type = EventType::TextInput;
            event.codepoint = codepoint;
            push(event);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd_);
        return 0;
    case WM_DESTROY:
        quit_pending_ = true;
        hwnd_ = nullptr;
        return 0;
    default:
        return DefWindowProcW(hwnd_, message, wparam, lparam);
    }
}

}  // namespace

void paint_frame_win32(void* memory_dc, int client_width, int client_height,
                       int image_width, int image_height, const std::uint32_t* pixels,
                       bool fit) {
    if (memory_dc == nullptr || pixels == nullptr || image_width <= 0 ||
        image_height <= 0) {
        return;
    }
    const Rect destination =
        present_rect(image_width, image_height, client_width, client_height, fit);
    if (destination.empty()) return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = image_width;
    info.bmiHeader.biHeight = -image_height;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC dc = static_cast<HDC>(memory_dc);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, destination.x, destination.y, destination.width,
                  destination.height, 0, 0, image_width, image_height, pixels, &info,
                  DIB_RGB_COLORS, SRCCOPY);
}

std::unique_ptr<Window> create_win32_window() {
    auto window = std::make_unique<Win32Window>();
    return window;
}

}  // namespace krcm::presenter::detail
