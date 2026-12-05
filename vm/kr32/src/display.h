#pragma once

#include "kr32/core/devices.h"

#include <cstdint>
#include <memory>
#include <string>

// kr32's own host display (ADR 0074, migrated to the family shape for gaps
// G-002): it opens a window and presents the machine's committed framebuffer
// through `krcm::presenter` without a debugger. The machine keeps its device model
// and its loop; this class only selects the content, pumps the presenter between
// steps, forwards window input to the keyboard device, and writes a screenshot on
// request.
//
// The common display device (SYS 60, docs/display-abi.md) is host state owned by
// the vm::Host. `--display-source auto` presents the framebuffer once the guest
// has committed a frame and the common display's text grid before that, so a
// program that only writes text through display_* is visible without a FLIP; the
// grid is rendered with the presenter's font. Window keys and clicks are
// forwarded to the common display's line editor / key / click queues as well as
// to the MMIO keyboard device.
//
// The presenter is optional at configure time (`KR32_WITH_PRESENTER`, default ON).
// A build without it throws from the constructor and names the option, so the CLI
// can report one sentence instead of failing to link.
namespace krcm::display {
class TextDisplay;
}

namespace kr32 {

enum class DisplayBackend : std::uint8_t {
    // The platform backend the presenter package was built with; Null in a
    // null-only presenter build.
    Auto,
    // A real window, and the default: presentation is on unless headless
    // automation asks otherwise. A host error when the package carries no window
    // backend.
    Window,
    // The presenter's null backend: no window, deterministic, screenshot-capable.
    // `--display null` selects it, and so does `--screenshot` without `--display`.
    Headless,
};

enum class DisplaySource : std::uint8_t {
    // The committed framebuffer once the guest has flipped, the common display's
    // text grid before that. A program that never flips but writes through
    // display_* shows its text; kr32OS flips, so it keeps presenting pixels.
    Auto = 0,
    // Only the committed framebuffer; nothing is presented before the first FLIP.
    Framebuffer,
    // Only the common display's text grid. Auto selects this before a frame is
    // committed; the CLI does not expose it as a separate value.
    Text,
};

struct DisplayOptions {
    DisplayBackend backend = DisplayBackend::Window;
    DisplaySource source = DisplaySource::Auto;
    // Text-display font scale in percent. 130 is krcm::presenter's shipped default
    // (the krdbg DISPLAY default); a frame (framebuffer) is never scaled.
    int font_scale = 130;
    // A binary P6 PPM path, empty for no screenshot.
    std::string screenshot;
};

// One presenter's life. The referenced DeviceBus and the common display device
// must outlive the host; the host is pumped between machine steps by `tick` and
// closed once by `finish`. `text` may be null in a build that only ever presents
// the framebuffer; a run that resolves to the text grid then keeps presenting the
// frame.
class DisplayHost {
public:
    // Opens the window. `title` is the window title. Throws std::runtime_error /
    // std::invalid_argument when the requested backend is unavailable or the
    // window cannot be created, and names the problem for the caller's diagnostic.
    DisplayHost(const DisplayOptions& options, const core::DeviceBus& devices,
                std::string title, krcm::display::TextDisplay* text = nullptr);
    ~DisplayHost();

    DisplayHost(const DisplayHost&) = delete;
    DisplayHost& operator=(const DisplayHost&) = delete;
    DisplayHost(DisplayHost&&) = delete;
    DisplayHost& operator=(DisplayHost&&) = delete;

    // True when a real platform window is being pumped.
    [[nodiscard]] bool interactive() const noexcept;

    // Presents the content when it changed, or at the periodic input cadence, and
    // forwards the window's events to the keyboard queue. Returns false once the
    // window closed; the caller stops the run then.
    //
    // `steps` is the machine's completed step count, used only for the cadence.
    [[nodiscard]] bool tick(core::DeviceBus& devices, std::uint64_t steps);

    // Presents the final state and writes the requested screenshot. Returns false
    // with a one-sentence `error` when the screenshot cannot be written or there
    // is no presented image to write.
    [[nodiscard]] bool finish(core::DeviceBus& devices, std::string& error);

    // The line the CLI prints after the run: the source that was rendered, the
    // native image size and the presenter's deterministic hash, or empty when
    // nothing was presented. Fixed width hash so two runs compare as strings.
    [[nodiscard]] std::string summary() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

// FNV-1a 64 over the committed frame's pixels in row-major order, `width * 4`
// bytes per row. The stride only decides where a row starts, so padding does not
// enter the hash: two frames with the same visible pixels hash the same whatever
// their stride (the family convention, vm/kr232/src/frame.h).
[[nodiscard]] std::uint64_t frame_hash(const core::DeviceBus& devices);

// The hash as sixteen lowercase hex digits, fixed width so a comparison of two
// printed hashes is a string comparison.
[[nodiscard]] std::string frame_hash_text(std::uint64_t hash);

}  // namespace kr32
