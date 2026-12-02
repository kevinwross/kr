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
    const DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&bounds, style, FALSE);
    hwnd_ = CreateWindowExW(0, kWindowClass, title_.c_str(), style, CW_USEDEFAULT,
                            CW_USEDEFAULT, bounds.right - bounds.left,
                            bounds.bottom - bounds.top, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) return false;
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
        const Rect destination =
            fit_rect(image_width_, image_height_, client_width, client_height);
        if (!destination.empty()) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = image_width_;
            info.bmiHeader.biHeight = -image_height_;  // top-down
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(memory_dc_, COLORONCOLOR);
            StretchDIBits(memory_dc_, destination.x, destination.y, destination.width,
                          destination.height, 0, 0, image_width_, image_height_,
                          pixels_.data(), &info, DIB_RGB_COLORS, SRCCOPY);
        }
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
        // Control characters arrive as the matching KeyDown; only printable
        // characters become neutral TextInput, and the display ABI's cells are
        // 16-bit code points.
        const std::uint32_t codepoint = static_cast<std::uint32_t>(wparam);
        if (codepoint >= 32 && codepoint < 0xD800) {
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

std::unique_ptr<Window> create_win32_window() {
    auto window = std::make_unique<Win32Window>();
    return window;
}

}  // namespace krcm::presenter::detail
