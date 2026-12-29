#pragma once

// One shared ITextDisplay over the family's common host text terminal.
//
// All three machines expose the same guest display device: a
// `krcm::display::TextDisplay` owned by the machine (the shared display ABI,
// docs/display-abi.md). The debugger's DISPLAY tab only knows ITextDisplay, so
// each adapter used to carry its own copy of the same frame/input forwarding.
// Those copies had already drifted: one validated the key and click ranges and
// two truncated them, and only one had a machine-specific second input model.
// This class is the single implementation of that bridge. An adapter binds the
// live device (which stays in its machine) and overrides `key_observed()` only
// when its machine has input the terminal queue does not reach.
//
// This header is adapter plumbing, not neutral debugger core: it names a krcm
// device and is included only by vm/<machine>/src/adapter/**. It is header-only
// so adding an adapter never needs a build-graph change.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include <krcm/display/text_display.h>

#include "krdbg/target.h"

namespace krdbg {

class GuestTextDisplay : public ITextDisplay {
public:
    // Resolves the live device for one call. Binding a reference at construction
    // would be unsafe for a machine that replaces its display object while the
    // debugger holds this wrapper: kr232 installs a new TextDisplay when a
    // committed mode changes the grid, so its adapter re-resolves per call.
    using DeviceAccessor = krcm::display::TextDisplay& (*)(void* context);

    // For an adapter whose device object is stable for the wrapper's lifetime.
    explicit GuestTextDisplay(krcm::display::TextDisplay& display) noexcept
        : context_(&display), accessor_(&stable_device) {}

    // For an adapter whose machine owns and may replace its display object; the
    // context is the machine and `accessor` must return its current device.
    GuestTextDisplay(void* context, DeviceAccessor accessor) noexcept
        : context_(context), accessor_(accessor) {}

    // Copies the cell grid and the cursor. The output is a snapshot because the
    // interface keeps the cells until the next frame() call while the machine
    // keeps rewriting the live grid.
    bool frame(TextDisplayView& out) const override {
        const krcm::display::TextDisplay& display = device();
        const int rows = display.rows();
        const int cols = display.cols();
        cells_.clear();
        cells_.reserve(static_cast<std::size_t>(rows) *
                       static_cast<std::size_t>(cols));
        for (int row = 0; row < rows; ++row) {
            for (int col = 0; col < cols; ++col) {
                const krcm::display::Cell& cell = display.cell(
                    static_cast<std::uint16_t>(row),
                    static_cast<std::uint16_t>(col));
                cells_.push_back(
                    TextCell{cell.code, cell.foreground, cell.background});
            }
        }
        out.rows = rows;
        out.cols = cols;
        out.cells = std::span<const TextCell>(cells_);
        out.cursor = TextCursor{display.cursor_row(), display.cursor_col(),
                                display.cursor_visible()};
        return true;
    }

    // A device key code is a 16-bit cell/control code; the debugger sends a
    // printable code point or a TextKey value. Anything outside the device's
    // field is refused rather than truncated.
    bool send_key(int key) override {
        if (key < 0 || key > 0xFFFF) {
            return false;
        }
        device().push_key(static_cast<std::uint16_t>(key));
        key_observed(key);
        return true;
    }

    bool send_text(std::string_view text) override {
        device().push_text(text);
        return true;
    }

    bool send_click(int row, int col, std::uint16_t buttons) override {
        if (row < 0 || col < 0 || row > 0xFFFF || col > 0xFFFF) {
            return false;
        }
        device().push_click(static_cast<std::uint16_t>(row),
                            static_cast<std::uint16_t>(col), buttons);
        return true;
    }

    bool close_input() override {
        device().close_input();
        return true;
    }

    bool resize_grid(int rows, int cols) override {
        if (rows <= 0 || cols <= 0 || rows > 0xFFFF || cols > 0xFFFF) {
            return false;
        }
        return device().set_grid(static_cast<std::uint16_t>(rows),
                                 static_cast<std::uint16_t>(cols), false);
    }

    [[nodiscard]] bool grid_locked() const override {
        return device().grid_locked();
    }

protected:
    // Called after a valid key (0..0xFFFF) reached the terminal's key queue. A
    // machine with a second input model overrides this in its adapter binding;
    // validation and the terminal forward stay here so the copies cannot drift.
    virtual void key_observed(int /*key*/) {}

    [[nodiscard]] krcm::display::TextDisplay& device() const noexcept {
        return accessor_(context_);
    }

private:
    static krcm::display::TextDisplay& stable_device(void* context) noexcept {
        return *static_cast<krcm::display::TextDisplay*>(context);
    }

    void* context_ = nullptr;
    DeviceAccessor accessor_ = nullptr;
    mutable std::vector<TextCell> cells_;
};

} // namespace krdbg
