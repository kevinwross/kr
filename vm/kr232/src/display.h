#pragma once

#include <cstdint>
#include <memory>
#include <string>

// kr232's own host display (ADR 0074): it opens a window and presents the
// machine's devices through `krcm::presenter` without a debugger. The machine
// keeps its device model and its loop; this class only selects the content, pumps
// the presenter between steps, forwards input to the display and keyboard queues,
// and writes a screenshot on request.
//
// The presenter is optional at configure time (`KR232_WITH_PRESENTER`, default
// ON). A build without it throws from the constructor and names the option, so the
// CLI can report one sentence instead of failing to link. Presentation is on by
// default, so such a build can build the machine but cannot run a guest: the null
// backend is part of the presenter package too.
namespace kr232 {

class Machine;

enum class DisplayBackend : std::uint8_t {
    // The platform backend the presenter package was built with; Null in a
    // null-only presenter build.
    Auto,
    // A real window, and the default: presentation is on unless headless
    // automation asks otherwise. A host error when the package carries no window
    // backend.
    Window,
    // The presenter's null backend: no window, deterministic, screenshot-capable.
    // `--display=null` selects it, and so does `--screenshot` without
    // `--display`.
    Headless,
};

enum class DisplaySource : std::uint8_t {
    // The committed frame once the guest has flipped, the text display before
    // that. A program that never flips but writes text shows its text.
    Auto = 0,
    // Only the committed framebuffer; nothing is presented before the first flip.
    Framebuffer,
    // Only the terminal's TextDisplay, rendered with the presenter's font.
    Text,
};

struct DisplayOptions {
    DisplayBackend backend = DisplayBackend::Window;
    DisplaySource source = DisplaySource::Auto;
    // Text-display font scale in percent. 130 is krcm::presenter's shipped default
    // (the krdbg DISPLAY default); a committed frame is never scaled.
    int font_scale = 130;
    // A binary P6 PPM path, empty for no screenshot.
    std::string screenshot;
};

// The host error text when a window is requested from a presenter package with
// no window backend. Only the valid CLI spelling for the null backend is named.
[[nodiscard]] const char* window_backend_unavailable_message() noexcept;

// One presenter's life. The referenced Machine must outlive the host; the host is
// pumped between machine steps by `tick` and closed once by `finish`.
class DisplayHost {
public:
    // Opens the window. `title` is the window title. Throws std::runtime_error /
    // std::invalid_argument when the requested backend is unavailable or the
    // window cannot be created, and names the problem for the caller's diagnostic.
    DisplayHost(const DisplayOptions& options, Machine& machine, std::string title);
    ~DisplayHost();

    DisplayHost(const DisplayHost&) = delete;
    DisplayHost& operator=(const DisplayHost&) = delete;
    DisplayHost(DisplayHost&&) = delete;
    DisplayHost& operator=(DisplayHost&&) = delete;

    // True when a real platform window is being pumped, so the machine loop keeps
    // the display input open for the window's keys instead of reporting end of
    // input after the scripted source.
    [[nodiscard]] bool interactive() const noexcept;

    // Presents the content when it changed, or at the periodic input cadence, and
    // forwards the window's events to the display and keyboard queues. Returns
    // false once the window closed; the caller stops the run then.
    //
    // `steps` is the machine's completed step count, used only for the cadence.
    [[nodiscard]] bool tick(Machine& machine, std::uint64_t steps);

    // Presents the final state and writes the requested screenshot. Returns false
    // with a one-sentence `error` when the screenshot cannot be written or there
    // is no presented image to write.
    [[nodiscard]] bool finish(Machine& machine, std::string& error);

    // The line the CLI prints after the run: the source that was rendered, the
    // native image size and the presenter's deterministic hash, or empty when
    // nothing was presented. Fixed width hash so two runs compare as strings.
    [[nodiscard]] std::string summary() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace kr232
