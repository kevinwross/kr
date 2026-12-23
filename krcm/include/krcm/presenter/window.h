#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "krcm/presenter/event.h"
#include "krcm/presenter/frame.h"

// The presenter's window abstraction and aspect-fit maths. Exactly one platform
// window backend is compiled into the package — Win32 on Windows, SDL2 on Linux —
// and the null window is always available, so a host can run the presentation
// loop headlessly (tests, fixtures, PPM screenshots). A window owns its event
// queue and no process-global state beyond what the platform backend itself keeps.

namespace krcm::presenter {

enum class Backend : std::uint8_t {
    // Presenter/Window default: the backend compiled into this package.
    Auto = 0,
    // No OS window: accepts presents, produces no input and no quit. Always
    // compiled.
    Null,
    Win32,
    Sdl2,
};

// The platform window backend this build carries. Null for a build with no
// window backend (a headless-only configuration).
[[nodiscard]] Backend compiled_backend() noexcept;

// Whether `backend` can be created. Backend::Auto resolves to compiled_backend();
// Null is always available.
[[nodiscard]] bool backend_available(Backend backend) noexcept;

// "auto", "null", "win32" or "sdl2".
[[nodiscard]] std::string_view backend_name(Backend backend) noexcept;

// The aspect-preserving fit of a source image inside a destination rectangle,
// centred, never stretched. The result's aspect matches the source within one
// pixel. Invalid (non-positive) inputs return an empty rectangle.
struct Rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool empty() const noexcept { return width <= 0 || height <= 0; }
};

[[nodiscard]] Rect fit_rect(int source_width, int source_height, int destination_width,
                            int destination_height) noexcept;

// The destination rectangle a backend draws a presented image into: the aspect-fit
// rectangle when `fit` is true, otherwise the whole destination area, which stretches
// the image to it. Invalid (non-positive) inputs return an empty rectangle either way.
[[nodiscard]] Rect present_rect(int image_width, int image_height, int client_width,
                                int client_height, bool fit) noexcept;

struct WindowConfig {
    std::string title = "krc presenter";
    // Client size in pixels requested at open.
    int width = 640;
    int height = 480;
    bool resizable = true;
    // Create the window without showing it. Used by a host that wants the event
    // loop but no visible surface; the null backend ignores it.
    bool hidden = false;
    // Letterbox the presented image to preserve its aspect. When false, the image
    // is stretched to the client area. This is the only fit setting; a presenter
    // carries it through PresenterConfig::window.
    bool fit = true;
};

class Window {
public:
    virtual ~Window() = default;

    // Opens the platform window. A rejected size or a platform failure returns
    // false and leaves the window invalid.
    virtual bool open(const WindowConfig& config) = 0;
    virtual void close() noexcept = 0;
    [[nodiscard]] virtual bool valid() const noexcept = 0;

    // The client size in pixels.
    [[nodiscard]] virtual int width() const noexcept = 0;
    [[nodiscard]] virtual int height() const noexcept = 0;

    virtual void set_title(std::string_view title) = 0;

    // Requests a client area, keeping the platform's frame decoration. A host
    // uses this to open and keep a text-display window at its grid's natural
    // size. The null backend records the request.
    virtual void resize_client(int width, int height) = 0;

    // The manual-resize step: a user drag is snapped to whole multiples of this
    // pair, so a text window resizes in display cells. A zero pair (the default
    // policy) disables snapping; a framebuffer window keeps the platform's own
    // free resize and letterboxes what it presents.
    virtual void set_resize_unit(int width, int height) = 0;

    // Locks or unlocks the user's resize affordance. A guest-locked text grid
    // disables it; the host also snaps the client back to the grid's natural size
    // when it receives a resize it did not ask for.
    virtual void set_resizable(bool resizable) = 0;

    // Pops the next queued neutral event; returns false when the queue is empty.
    // A queued quit is delivered as EventType::Quit and the backend then reports
    // no further events.
    virtual bool poll(Event& event) = 0;

    // Presents one committed image. The pixels are valid only for the duration of
    // the call; a backend that retains the frame for WM_PAINT or for a resize
    // copies it. Aspect fit and letterboxing are the backend's responsibility.
    virtual void present(const FrameView& image) = 0;
};

// Creates the window for `backend`; Backend::Auto resolves to compiled_backend().
// Returns nullptr for a backend that was not compiled into this package, or when
// the platform window cannot be created. The caller owns the returned window.
[[nodiscard]] std::unique_ptr<Window> create_window(Backend backend = Backend::Auto);

}  // namespace krcm::presenter
