#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "krcm/presenter/content.h"
#include "krcm/presenter/event.h"
#include "krcm/presenter/frame.h"
#include "krcm/presenter/window.h"

// The presenter: a neutral event loop over one window, rendering either a VM's
// committed frame or a krcm::display::TextDisplay. It owns the font (through
// content.h), the dirty-cell diff, aspect fit and the frame-number gate; a VM
// owns its device and its machine loop and pumps the presenter between steps
// (ADR 0074).
//
// Presenter::pump() is the whole interface an embedder needs: it drains the
// window's events, then paints and presents the content if it changed. Nothing
// sleeps or depends on wall-clock time, so a headless run with Backend::Null is
// deterministic and can be compared byte for byte.

namespace krcm::presenter {

struct PresenterConfig {
    // Auto selects the compiled platform backend; Null runs headless and is
    // always available (that is what tests and the screenshot golden use).
    Backend backend = Backend::Auto;
    WindowConfig window;
    // Letterbox the content to its own aspect instead of stretching it.
    bool fit = true;
    // Draw the TextDisplay cursor as an inverse block. A consumer that renders
    // its own cursor, or wants a screenshot without one, turns this off.
    bool show_cursor = true;
};

// Counters an embedder or a test can read. They are cumulative for the
// presenter's life; a present is one image handed to the backend.
struct PresenterStats {
    std::uint64_t pumps = 0;
    std::uint64_t presents = 0;
    // Committed frames observed by the frame-number gate.
    std::uint64_t frame_changes = 0;
    // Text cells repainted (changed cells plus the old and new cursor cells).
    std::uint64_t cells_repainted = 0;
    // Full text repaints, one drawing pass over the whole grid.
    std::uint64_t full_repaints = 0;
};

struct RunOptions {
    // Stop after this many pumps; 0 runs until a quit event arrives.
    std::uint64_t max_pumps = 0;
    // Stop after this many consecutive pumps without a present; 0 disables the
    // idle limit.
    std::uint64_t max_idle_pumps = 0;
};

class Presenter {
public:
    // Opens the window for config.backend (Auto resolves to the compiled
    // backend). A backend that was not compiled, or a config with a
    // non-positive window size, throws std::invalid_argument; a platform window
    // that simply cannot be created leaves valid() false.
    explicit Presenter(const PresenterConfig& config = {});
    ~Presenter();

    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;
    Presenter(Presenter&&) = delete;
    Presenter& operator=(Presenter&&) = delete;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] Backend backend() const noexcept;
    [[nodiscard]] const PresenterStats& stats() const noexcept;

    // The client size in pixels the backend window reported.
    [[nodiscard]] int window_width() const noexcept;
    [[nodiscard]] int window_height() const noexcept;

    // Selects what to render. The referenced device must outlive the use of the
    // presenter; passing the same kind and address again keeps the current
    // snapshot, so a caller may set content every machine step.
    void set_content(Content content);

    // Runs one loop iteration: drains the backend's events (a quit stops the
    // presenter), delivers posted events, then paints and presents changed
    // content. Returns false once the presenter has stopped; every later call
    // returns false.
    [[nodiscard]] bool pump();

    // Calls pump() until it stops or an option limit is reached, and returns the
    // number of pump() calls that ran.
    std::uint64_t run(const RunOptions& options = {});

    // Pops the next queued neutral event. The quit event is not queued: pump()
    // stops on it and returns false.
    [[nodiscard]] bool poll_event(Event& event);

    // Queues an event as if the backend had produced it. Used by a host that
    // drives input itself and by headless tests; a Quit posted here stops the
    // presenter on the next pump().
    void post_event(const Event& event);

    void set_title(std::string_view title);

    // The last presented image: its native size (not the window's) and a
    // deterministic hash of its geometry and pixels. Zero until a frame has been
    // presented. For Frame content the image is the VM's frame storage, so the
    // accessor must still be alive to read it.
    [[nodiscard]] std::uint32_t presentation_width() const noexcept;
    [[nodiscard]] std::uint32_t presentation_height() const noexcept;
    [[nodiscard]] std::uint64_t presentation_hash() const noexcept;

    // Writes the last presented image as a binary P6 PPM at its native size:
    // header "P6", width, height, 255, then RGB triples. Returns false when
    // nothing has been presented or the file cannot be written.
    [[nodiscard]] bool screenshot_ppm(const std::string& path) const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace krcm::presenter
