#pragma once

// The cross-machine parity transcript for the guest text display.
//
// The kr32, kr216 and kr232 adapters all serve the same krcm display device
// through the shared krdbg::GuestTextDisplay (debugger/include/krdbg/
// guest_display.h). Each adapter's suite runs this one transcript and compares it
// to the single expected value below, so a VM-specific copy of the wrapper —
// different range checks, a truncated key, a different resize rule — fails at
// least one suite. Only ITextDisplay is used here: the transcript must stay
// independent of a VM's own headers (and its palette colours, which are the
// machine's, not the adapter's, decision).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "krdbg/target.h"
#include "test_framework.h"

namespace krdbg_test {

inline void append_field(std::string& out, std::string_view label,
                         long long value) {
    out.append(label);
    out.push_back('=');
    out.append(std::to_string(value));
    out.push_back('\n');
}

// Runs the same operations on any adapter's ITextDisplay and returns the result
// as a stable text transcript.
inline std::string display_parity_transcript(krdbg::ITextDisplay& display) {
    std::string out;

    // The frame: geometry, cursor and cells come from the live device.
    krdbg::TextDisplayView view;
    append_field(out, "frame", display.frame(view) ? 1 : 0);
    append_field(out, "rows", view.rows);
    append_field(out, "cols", view.cols);
    append_field(out, "cell_count",
                 static_cast<long long>(view.cells.size()));
    append_field(out, "cursor_row", view.cursor.row);
    append_field(out, "cursor_col", view.cursor.col);
    append_field(out, "cursor_visible", view.cursor.visible ? 1 : 0);
    append_field(out, "name", display.name() == "DISPLAY" ? 1 : 0);
    long long non_blank = 0;
    for (const krdbg::TextCell& cell : view.cells) {
        non_blank += cell.code != 0 ? 1 : 0;
    }
    append_field(out, "non_blank_cells", non_blank);
    append_field(out, "grid_locked", display.grid_locked() ? 1 : 0);
    // The view aliases the wrapper's snapshot buffer, so keep the codes the
    // second frame() is compared against.
    std::vector<std::uint16_t> first_codes;
    first_codes.reserve(view.cells.size());
    for (const krdbg::TextCell& cell : view.cells) {
        first_codes.push_back(cell.code);
    }

    // Input range validation: the shared wrapper accepts a 16-bit device key and
    // a 16-bit click coordinate and refuses anything outside that field.
    append_field(out, "key_negative", display.send_key(-1) ? 1 : 0);
    append_field(out, "key_wide", display.send_key(0x10000) ? 1 : 0);
    append_field(out, "key_zero", display.send_key(0) ? 1 : 0);
    append_field(out, "key_max", display.send_key(0xFFFF) ? 1 : 0);
    append_field(out, "key_extended",
                 display.send_key(static_cast<int>(krdbg::TextKey::Left)) ? 1 : 0);
    append_field(out, "text", display.send_text("hello\nthere") ? 1 : 0);
    append_field(out, "click_negative", display.send_click(-1, 0, 1) ? 1 : 0);
    append_field(out, "click_wide", display.send_click(0x10000, 0, 1) ? 1 : 0);
    append_field(out, "click", display.send_click(0, 0, 3) ? 1 : 0);
    append_field(out, "click_max",
                 display.send_click(0xFFFF, 0xFFFF, 4) ? 1 : 0);

    // Queued input does not draw: without an armed line editor the device only
    // queues it, so the frame is unchanged and the cursor does not move.
    krdbg::TextDisplayView after;
    append_field(out, "frame_after_input", display.frame(after) ? 1 : 0);
    long long changed = -1;
    if (after.cells.size() == first_codes.size()) {
        changed = 0;
        for (std::size_t i = 0; i < after.cells.size(); ++i) {
            changed += after.cells[i].code != first_codes[i] ? 1 : 0;
        }
    }
    append_field(out, "cells_changed_by_input", changed);
    append_field(out, "cursor_after_input_row", after.cursor.row);
    append_field(out, "cursor_after_input_col", after.cursor.col);

    // Grid resize: invalid requests are refused and change nothing, a valid one
    // takes effect through the same set_grid rule in every adapter.
    append_field(out, "resize_zero_rows", display.resize_grid(0, 80) ? 1 : 0);
    append_field(out, "resize_zero_cols", display.resize_grid(30, 0) ? 1 : 0);
    append_field(out, "resize_wide", display.resize_grid(0x10000, 80) ? 1 : 0);
    append_field(out, "resize", display.resize_grid(40, 100) ? 1 : 0);
    krdbg::TextDisplayView resized;
    append_field(out, "frame_resized", display.frame(resized) ? 1 : 0);
    append_field(out, "resized_rows", resized.rows);
    append_field(out, "resized_cols", resized.cols);
    append_field(out, "resized_cells",
                 static_cast<long long>(resized.cells.size()));
    append_field(out, "resize_back", display.resize_grid(10, 20) ? 1 : 0);
    krdbg::TextDisplayView small;
    append_field(out, "frame_small", display.frame(small) ? 1 : 0);
    append_field(out, "small_rows", small.rows);
    append_field(out, "small_cols", small.cols);
    append_field(out, "small_cells", static_cast<long long>(small.cells.size()));
    append_field(out, "cursor_small_row", small.cursor.row);
    append_field(out, "cursor_small_col", small.cursor.col);
    return out;
}

// The one transcript every adapter must produce. It is a literal, not a second
// implementation, so the test cannot agree with itself.
inline const std::string& display_parity_expected() {
    static const std::string expected =
        "frame=1\n"
        "rows=30\n"
        "cols=80\n"
        "cell_count=2400\n"
        "cursor_row=0\n"
        "cursor_col=0\n"
        "cursor_visible=1\n"
        "name=1\n"
        "non_blank_cells=0\n"
        "grid_locked=0\n"
        "key_negative=0\n"
        "key_wide=0\n"
        "key_zero=1\n"
        "key_max=1\n"
        "key_extended=1\n"
        "text=1\n"
        "click_negative=0\n"
        "click_wide=0\n"
        "click=1\n"
        "click_max=1\n"
        "frame_after_input=1\n"
        "cells_changed_by_input=0\n"
        "cursor_after_input_row=0\n"
        "cursor_after_input_col=0\n"
        "resize_zero_rows=0\n"
        "resize_zero_cols=0\n"
        "resize_wide=0\n"
        "resize=1\n"
        "frame_resized=1\n"
        "resized_rows=40\n"
        "resized_cols=100\n"
        "resized_cells=4000\n"
        "resize_back=1\n"
        "frame_small=1\n"
        "small_rows=10\n"
        "small_cols=20\n"
        "small_cells=200\n"
        "cursor_small_row=0\n"
        "cursor_small_col=0\n";
    return expected;
}

// Fails the calling test with both transcripts on a mismatch; a match is silent.
inline void check_display_parity(krdbg::ITextDisplay& display, const char* file,
                                 int line) {
    const std::string actual = display_parity_transcript(display);
    if (actual == display_parity_expected()) {
        return;
    }
    ::krdbg::test::fail(file, line,
                        "adapter display transcript does not match the shared "
                        "expected transcript\n--- actual ---\n" +
                            actual + "--- expected ---\n" +
                            display_parity_expected());
}

} // namespace krdbg_test

#define CHECK_DISPLAY_PARITY(display)                                             \
    ::krdbg_test::check_display_parity((display), __FILE__, __LINE__)
