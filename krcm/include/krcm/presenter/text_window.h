#pragma once

#include <cstdint>

#include "krcm/presenter/event.h"

// The host-side window policy for a text display presented through a Presenter
// (family presentation parity): the window is the grid's natural size at the
// presentation font scale, an unlocked grid follows a user drag in whole cells, a
// guest-locked grid disables user resizing and snaps back to the locked natural
// size, and a guest set_grid() moves the window instead of stretching the new grid
// into the old client. Framebuffer presentation is unaffected: a host that is
// showing a frame calls set_text(false) so the platform keeps a free resize and the
// presenter letterboxes the frame.

namespace krcm::display {
class TextDisplay;
}

namespace krcm::presenter {

class Presenter;

class TextWindowPolicy {
public:
    // Both references must outlive the policy.
    TextWindowPolicy(Presenter& presenter, krcm::display::TextDisplay& display) noexcept;

    // Selects whether the text grid or a frame is the presented content. A host
    // calls this every pump with the content it resolved.
    void set_text(bool text) noexcept;

    // Handles a backend Resize event: an unlocked text grid takes the new
    // whole-cell geometry (rounded, validated by text_grid_for_client_size) and a
    // guest-locked one keeps its geometry. Either way the window is snapped to the
    // resulting natural size; a frame's resize is left to the platform.
    void on_resize(const Event& event);

    // Applies the window policy and snaps a text window to its natural size. Cheap
    // when nothing changed; call once per pump after painting and after the
    // backend's events have been delivered.
    void apply();

    [[nodiscard]] bool text() const noexcept { return text_; }

private:
    void snap_to_natural_size();

    Presenter& presenter_;
    krcm::display::TextDisplay& display_;
    bool text_ = false;
    bool applied_ = false;
    bool last_text_ = false;
    bool locked_ = false;
    int resize_unit_width_ = 0;
    int resize_unit_height_ = 0;
};

}  // namespace krcm::presenter
