#include <stdexcept>

#include "doctest.h"
#include "krcm/display/text_display.h"

using krcm::display::Cell;
using krcm::display::kDefaultBackground;
using krcm::display::kDefaultCols;
using krcm::display::kDefaultForeground;
using krcm::display::kDefaultRows;
using krcm::display::kKeyBackspace;
using krcm::display::kKeyEscape;
using krcm::display::kKeyLeft;
using krcm::display::kKeyRight;
using krcm::display::kStatusNotReady;
using krcm::display::TextDisplay;
using krcm::display::Viewport;

TEST_CASE("the default display is 80x30 white on black") {
    TextDisplay display;
    CHECK(display.rows() == kDefaultRows);
    CHECK(display.cols() == kDefaultCols);
    CHECK(display.foreground() == kDefaultForeground);
    CHECK(display.background() == kDefaultBackground);
    CHECK(display.cursor_row() == 0);
    CHECK(display.cursor_col() == 0);
    CHECK(display.cursor_visible());
    CHECK(display.cell(0, 0).code == 0);
    CHECK(display.cell(0, 0).foreground == kDefaultForeground);
    CHECK(display.cell(0, 0).background == kDefaultBackground);
    CHECK(display.info().abi_version == krcm::display::kAbiVersion);
    CHECK(display.info().rows == kDefaultRows);
    CHECK(display.info().cols == kDefaultCols);
}

TEST_CASE("geometry is validated") {
    CHECK_THROWS_AS(TextDisplay(0, 80), std::invalid_argument);
    CHECK_THROWS_AS(TextDisplay(30, 0), std::invalid_argument);
    CHECK_THROWS_AS(TextDisplay(40000, 1), std::invalid_argument);
    CHECK_THROWS_AS(TextDisplay(3000, 3000), std::invalid_argument);
}

TEST_CASE("clear paints the current colours and keeps the cursor") {
    TextDisplay display;
    display.put_string("hi");
    display.set_color(0x11223344u, 0x55667788u);
    display.set_cursor(3, 4);
    display.clear();
    CHECK(display.cell(0, 0).code == 0);
    CHECK(display.cell(29, 79).code == 0);
    CHECK(display.cell(12, 34).foreground == 0x11223344u);
    CHECK(display.cell(12, 34).background == 0x55667788u);
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 4);
}

TEST_CASE("range colour primitives recolour absolute rectangles and clip to the grid") {
    TextDisplay display(4, 6, 0xFFFFFFFFu, 0xFF000000u);
    display.put('A');  // (0, 0), default colours
    display.set_cursor(2, 3);
    display.push_key('k');
    display.push_click(1, 2, krcm::display::kButtonLeft);

    // Absolute rectangle rows 1..2 by columns 2..4: all cells change, including blanks.
    display.change_color_bg(1, 2, 2, 3, 0xA1B2C3D4u);
    for (std::uint16_t row = 1; row < 3; ++row) {
        for (std::uint16_t col = 2; col < 5; ++col) {
            CHECK(display.cell(row, col).background == 0xA1B2C3D4u);
            CHECK(display.cell(row, col).foreground == 0xFFFFFFFFu);
            CHECK(display.cell(row, col).code == 0);
        }
    }
    CHECK(display.cell(0, 2).background == 0xFF000000u);
    CHECK(display.cell(3, 2).background == 0xFF000000u);
    CHECK(display.cell(1, 1).background == 0xFF000000u);
    CHECK(display.cell(1, 5).background == 0xFF000000u);

    // A rectangle overhanging the grid clips to rows 2..3 and columns 4..5.
    display.change_color_fg(2, 4, 100, 100, 0x55667788u);
    for (std::uint16_t row = 2; row < 4; ++row) {
        for (std::uint16_t col = 4; col < 6; ++col) {
            CHECK(display.cell(row, col).foreground == 0x55667788u);
        }
    }
    CHECK(display.cell(2, 4).background == 0xA1B2C3D4u);
    CHECK(display.cell(3, 5).background == 0xFF000000u);
    CHECK(display.cell(1, 4).foreground == 0xFFFFFFFFu);
    CHECK(display.cell(2, 3).foreground == 0xFFFFFFFFu);

    // Zero extents and rectangles wholly outside the grid are no-ops.
    display.change_color_bg(0, 0, 0, 4, 0x99AABBCCu);
    display.change_color_fg(0, 0, 4, 0, 0x99AABBCCu);
    CHECK(display.cell(0, 0).background == 0xFF000000u);
    CHECK(display.cell(0, 0).foreground == 0xFFFFFFFFu);
    display.change_color_bg(50, 50, 2, 2, 0x99AABBCCu);
    CHECK(display.cell(3, 5).background == 0xFF000000u);
    // Range colours leave the cursor and the current colours alone.
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 3);
    CHECK(display.foreground() == 0xFFFFFFFFu);
    CHECK(display.background() == 0xFF000000u);

    // The host primitives are absolute and clip to the grid, not to the active viewport.
    CHECK(display.set_viewport(Viewport{0, 0, 2, 2}));
    display.change_color_bg(2, 2, 2, 2, 0x0F0E0D0Cu);
    CHECK(display.cell(2, 2).background == 0x0F0E0D0Cu);
    CHECK(display.cell(3, 3).background == 0x0F0E0D0Cu);
    CHECK(display.cell(1, 1).background == 0xFF000000u);

    // Range colours leave the input queues alone.
    CHECK(display.get_key() == 'k');
    krcm::display::Click click;
    CHECK(display.take_click(click));
    CHECK(click.row == 1);
    CHECK(click.col == 2);
    CHECK(click.buttons == krcm::display::kButtonLeft);
    CHECK_FALSE(display.take_click(click));
}

TEST_CASE("put writes a cell, uses the current colours and advances") {
    TextDisplay display;
    display.set_color(0x00112233u, 0x00445566u);
    display.put(0x41);
    CHECK(display.cell(0, 0).code == 0x41);
    CHECK(display.cell(0, 0).foreground == 0x00112233u);
    CHECK(display.cell(0, 0).background == 0x00445566u);
    CHECK(display.cursor_row() == 0);
    CHECK(display.cursor_col() == 1);
}

TEST_CASE("put wraps at the last column and scrolls at the last row") {
    TextDisplay display;
    display.set_cursor(0, 79);
    display.put(0x5A);
    CHECK(display.cell(0, 79).code == 0x5A);
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 0);

    display.set_cursor(29, 0);
    display.put(0x58);
    display.put(0x0A);
    CHECK(display.cell(28, 0).code == 0x58);
    CHECK(display.cell(29, 0).code == 0);
    CHECK(display.cursor_row() == 29);
    CHECK(display.cursor_col() == 0);
}

TEST_CASE("control codes act instead of storing a cell") {
    TextDisplay display;
    display.set_cursor(2, 5);
    display.put(0x0A);
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 0);
    CHECK(display.cell(2, 5).code == 0);

    display.set_cursor(4, 7);
    display.put(0x0D);
    CHECK(display.cursor_row() == 4);
    CHECK(display.cursor_col() == 0);

    display.set_cursor(4, 3);
    display.put(0x08);
    CHECK(display.cursor_col() == 2);

    display.set_cursor(5, 0);
    display.put(0x09);
    CHECK(display.cursor_col() == 8);
}

TEST_CASE("put_string writes bytes and handles newlines") {
    TextDisplay display;
    display.set_cursor(0, 78);
    display.put_string("ABCD");
    CHECK(display.cell(0, 78).code == 'A');
    CHECK(display.cell(0, 79).code == 'B');
    CHECK(display.cell(1, 0).code == 'C');
    CHECK(display.cell(1, 1).code == 'D');
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 2);

    display.set_cursor(5, 0);
    display.put_string("X\nY");
    CHECK(display.cell(5, 0).code == 'X');
    CHECK(display.cell(6, 0).code == 'Y');
}

TEST_CASE("the cursor is clamped and can be hidden") {
    TextDisplay display;
    display.set_cursor(100, 200);
    CHECK(display.cursor_row() == 29);
    CHECK(display.cursor_col() == 79);
    display.set_cursor_visible(false);
    CHECK_FALSE(display.cursor_visible());
}

TEST_CASE("keys and clicks queue and drain") {
    TextDisplay display;
    CHECK(display.get_key() == kStatusNotReady);
    display.push_key(0x41);
    display.push_key(krcm::display::kKeyLeft);
    CHECK(display.get_key() == 0x41);
    CHECK(display.get_key() == krcm::display::kKeyLeft);
    CHECK(display.get_key() == kStatusNotReady);

    krcm::display::Click click;
    CHECK_FALSE(display.take_click(click));
    display.push_click(3, 4, krcm::display::kButtonLeft);
    CHECK(display.take_click(click));
    CHECK(click.row == 3);
    CHECK(click.col == 4);
    CHECK(click.buttons == krcm::display::kButtonLeft);
    CHECK_FALSE(display.take_click(click));
}

TEST_CASE("keys above the ABI key range are not queued") {
    TextDisplay display;
    display.push_key(krcm::display::kMaximumKeyCode);
    display.push_key(static_cast<std::uint16_t>(krcm::display::kMaximumKeyCode + 1));
    display.push_key(0xFFFF);
    CHECK(display.get_key() == krcm::display::kMaximumKeyCode);
    CHECK(display.get_key() == kStatusNotReady);
}

TEST_CASE("the line editor echoes, inserts and completes") {
    TextDisplay display;
    CHECK(display.get_key() == kStatusNotReady);
    display.arm_line_editor(16);
    CHECK(display.editor_active());

    display.push_text("ab");
    CHECK(display.cell(0, 0).code == 'a');
    CHECK(display.cell(0, 1).code == 'b');
    CHECK(display.cursor_col() == 2);

    display.push_key(kKeyLeft);
    CHECK(display.cursor_col() == 1);
    display.push_text("X");
    CHECK(display.cell(0, 0).code == 'a');
    CHECK(display.cell(0, 1).code == 'X');
    CHECK(display.cell(0, 2).code == 'b');
    display.push_key(kKeyRight);
    CHECK(display.cursor_col() == 3);
    display.push_key(kKeyRight);
    CHECK(display.cursor_col() == 3);
    display.push_key(kKeyBackspace);
    CHECK(display.cell(0, 0).code == 'a');
    CHECK(display.cell(0, 1).code == 'X');
    CHECK(display.cell(0, 2).code == 0);

    CHECK_FALSE(display.line_ready());
    display.push_text("\n");
    CHECK_FALSE(display.editor_active());
    CHECK(display.line_ready());
    CHECK(display.pending_line_length() == 2);
    const auto line = display.take_line();
    REQUIRE(line.has_value());
    CHECK(*line == "aX");
    CHECK_FALSE(display.line_ready());
}

TEST_CASE("escape cancels the line and removes its echo") {
    TextDisplay display;
    display.arm_line_editor(8);
    display.push_text("zz");
    CHECK(display.cell(0, 0).code == 'z');
    display.push_key(kKeyEscape);
    CHECK_FALSE(display.editor_active());
    CHECK_FALSE(display.line_ready());
    CHECK(display.cell(0, 0).code == 0);
    CHECK(display.cell(0, 1).code == 0);
}

TEST_CASE("the editor caps the line and keeps it when a poll shrinks the capacity") {
    TextDisplay display;
    display.arm_line_editor(4);
    display.push_text("abcd");
    CHECK(display.cell(0, 2).code == 'c');
    CHECK(display.cell(0, 3).code == 0);
    display.push_text("\n");
    CHECK(display.pending_line_length() == 3);

    TextDisplay shrinking;
    shrinking.arm_line_editor(16);
    shrinking.push_text("abcdef");
    shrinking.arm_line_editor(3);
    CHECK(shrinking.pending_line_length() == 0);
    shrinking.push_text("\n");
    CHECK(shrinking.pending_line_length() == 6);
}

TEST_CASE("an empty line is a completed line") {
    TextDisplay display;
    display.arm_line_editor(4);
    display.push_text("\n");
    CHECK(display.line_ready());
    CHECK(display.pending_line_length() == 0);
    const auto line = display.take_line();
    REQUIRE(line.has_value());
    CHECK(line->empty());
}

TEST_CASE("clear_cells blanks only the requested row span and keeps the cursor") {
    TextDisplay display(4, 10, 0x00112233u, 0x00445566u);
    display.put_string("abcdefghij");
    display.set_cursor(1, 2);
    display.clear_cells(3);
    CHECK(display.cell(1, 2).code == 0);
    CHECK(display.cell(1, 3).code == 0);
    CHECK(display.cell(1, 4).code == 0);
    CHECK(display.cell(1, 1).code == 0);  // never written on this row
    CHECK(display.cell(0, 2).code == 'c');  // another row is untouched
    CHECK(display.cell(1, 2).foreground == 0x00112233u);
    CHECK(display.cell(1, 2).background == 0x00445566u);
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 2);

    display.set_cursor(1, 9);
    display.clear_cells(5);  // clipped to the last cell
    CHECK(display.cell(1, 9).code == 0);
    CHECK(display.cursor_col() == 9);
    display.clear_cells(0);  // no-op
}

TEST_CASE("clear_to_eol clears from the cursor through the row end") {
    TextDisplay display(2, 6);
    display.put_string("abcdef");
    display.set_cursor(0, 3);
    display.clear_to_eol();
    CHECK(display.cell(0, 2).code == 'c');
    CHECK(display.cell(0, 3).code == 0);
    CHECK(display.cell(0, 5).code == 0);
    CHECK(display.cursor_row() == 0);
    CHECK(display.cursor_col() == 3);
    display.set_cursor(0, 5);
    display.clear_to_eol();
    CHECK(display.cell(0, 5).code == 0);
}

TEST_CASE("resize preserves the overlap and clamps the cursor") {
    TextDisplay display(2, 4);
    display.put_string("abcd");
    display.set_cursor(1, 3);
    CHECK(display.resize(4, 6));
    CHECK(display.rows() == 4);
    CHECK(display.cols() == 6);
    CHECK(display.cell(0, 0).code == 'a');
    CHECK(display.cell(0, 3).code == 'd');
    CHECK(display.cell(0, 5).code == 0);
    CHECK(display.cell(3, 5).code == 0);
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 3);

    CHECK(display.resize(1, 2));
    CHECK(display.cell(0, 1).code == 'b');
    CHECK(display.cursor_row() == 0);
    CHECK(display.cursor_col() == 1);
    CHECK_FALSE(display.resize(0, 2));
    CHECK_FALSE(display.resize(2, 0));
}

TEST_CASE("set_grid updates the lock and reset clears it") {
    TextDisplay display;
    CHECK(display.set_grid(10, 20, true));
    CHECK(display.grid_locked());
    CHECK(display.rows() == 10);
    CHECK(display.cols() == 20);
    display.reset();
    CHECK_FALSE(display.grid_locked());
    CHECK_FALSE(display.set_grid(0, 20, false));
}

TEST_CASE("valid_geometry is the one rule the constructor, resize and set_grid share") {
    CHECK(TextDisplay::valid_geometry(1, 1));
    CHECK(TextDisplay::valid_geometry(32767, 1));
    CHECK_FALSE(TextDisplay::valid_geometry(0, 1));
    CHECK_FALSE(TextDisplay::valid_geometry(1, 0));
    CHECK_FALSE(TextDisplay::valid_geometry(40000, 1));
    CHECK_FALSE(TextDisplay::valid_geometry(3000, 3000));
}

TEST_CASE("a fixed grid policy refuses a geometry change but keeps accepting the lock") {
    TextDisplay display(10, 20);
    display.set_grid_fixed(true);
    CHECK(display.grid_fixed());

    // A different geometry is refused with nothing changed.
    CHECK_FALSE(display.set_grid(10, 21, false));
    CHECK(display.rows() == 10);
    CHECK(display.cols() == 20);

    // The current geometry still accepts the lock and the unlock: the lock is advisory, so a
    // guest can always change it.
    CHECK(display.set_grid(10, 20, true));
    CHECK(display.grid_locked());
    CHECK(display.set_grid(10, 20, false));
    CHECK_FALSE(display.grid_locked());

    // The policy is host configuration, not guest state: reset() keeps it, a resize still
    // works for the host itself, and the guest's next different-geometry request is refused.
    display.reset();
    CHECK(display.grid_fixed());
    CHECK(display.resize(12, 24));
    CHECK_FALSE(display.set_grid(10, 20, false));
}

TEST_CASE("a resize cancels an active line editor") {
    TextDisplay display(2, 10);
    display.set_cursor(1, 2);
    display.arm_line_editor(8);
    display.push_text("abc");
    CHECK(display.editor_active());
    CHECK(display.resize(2, 6));
    CHECK_FALSE(display.editor_active());
    CHECK(display.cursor_col() <= 5);
}

TEST_CASE("a prefilled line editor starts with the caret after the prefill") {
    TextDisplay display(2, 10);
    display.set_cursor(0, 1);
    display.arm_line_editor(8, "abc");
    CHECK(display.editor_active());
    CHECK(display.cell(0, 1).code == 'a');
    CHECK(display.cell(0, 3).code == 'c');
    CHECK(display.cursor_row() == 0);
    CHECK(display.cursor_col() == 4);
    display.push_text("d\n");
    const auto line = display.take_line();
    REQUIRE(line.has_value());
    CHECK(*line == "abcd");
}

TEST_CASE("reset restores the construction state and drops input") {
    TextDisplay display(10, 20, 0x00112233u, 0x00445566u);
    display.put_string("abc");
    display.push_key(0x41);
    display.push_click(1, 2, krcm::display::kButtonLeft);
    display.arm_line_editor(16);
    display.push_text("draft");
    display.reset();
    CHECK(display.rows() == 10);
    CHECK(display.cols() == 20);
    CHECK(display.foreground() == 0x00112233u);
    CHECK(display.background() == 0x00445566u);
    CHECK(display.cell(0, 0).code == 0);
    CHECK(display.cell(9, 19).code == 0);
    CHECK(display.cell(4, 4).foreground == 0x00112233u);
    CHECK(display.cursor_row() == 0);
    CHECK(display.cursor_col() == 0);
    CHECK(display.cursor_visible());
    CHECK_FALSE(display.editor_active());
    CHECK_FALSE(display.line_ready());
    CHECK(display.get_key() == kStatusNotReady);
    krcm::display::Click click;
    CHECK_FALSE(display.take_click(click));
}

TEST_CASE("the editor echo starts at the arming cursor") {
    TextDisplay display;
    display.set_cursor(2, 5);
    display.arm_line_editor(8);
    display.push_text("q");
    CHECK(display.cell(2, 5).code == 'q');
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 6);
}

TEST_CASE("closing the input source delivers its draft and ignores later input") {
    TextDisplay display;
    display.arm_line_editor(8);
    display.push_text("abc");
    display.close_input();
    CHECK(display.input_closed());
    CHECK_FALSE(display.editor_active());
    CHECK(display.line_ready());
    CHECK(display.pending_line_length() == 3);
    CHECK(display.cell(0, 0).code == 'a');
    CHECK(display.cell(0, 1).code == 'b');
    CHECK(display.cell(0, 2).code == 'c');
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 0);
    const auto line = display.take_line();
    REQUIRE(line.has_value());
    CHECK(*line == "abc");

    // The source never reopens on its own: no key or text can arrive after the close.
    display.push_key(0x41);
    display.push_text("late");
    CHECK(display.get_key() == kStatusNotReady);
    CHECK_FALSE(display.line_ready());
}

TEST_CASE("closing an empty editor cancels it and keeps a completed line") {
    TextDisplay display;
    display.arm_line_editor(8);
    display.close_input();
    CHECK_FALSE(display.editor_active());
    CHECK_FALSE(display.line_ready());

    TextDisplay pending;
    pending.arm_line_editor(8);
    pending.push_text("done\n");
    pending.close_input();
    CHECK(pending.line_ready());
    const auto line = pending.take_line();
    REQUIRE(line.has_value());
    CHECK(*line == "done");
    CHECK_FALSE(pending.line_ready());
}

TEST_CASE("queued keys drain across a close") {
    TextDisplay display;
    display.push_key(0x41);
    display.close_input();
    CHECK(display.get_key() == 0x41);
    CHECK(display.get_key() == kStatusNotReady);
    CHECK(display.input_closed());
}

TEST_CASE("reset reopens a closed input source") {
    TextDisplay display;
    display.close_input();
    display.reset();
    CHECK_FALSE(display.input_closed());
    display.arm_line_editor(8);
    display.push_text("ok\n");
    CHECK(display.line_ready());
}

TEST_CASE("viewport defaults full, validates, preserves identical and cancels on change") {
    TextDisplay display;
    const Viewport initial = display.viewport();
    CHECK(initial.row == 0);
    CHECK(initial.col == 0);
    CHECK(initial.rows == kDefaultRows);
    CHECK(initial.cols == kDefaultCols);
    CHECK(display.viewport_full());

    CHECK_FALSE(display.set_viewport(Viewport{0, 0, 0, 1}));
    CHECK_FALSE(display.set_viewport(Viewport{0, 0, 1, 0}));
    CHECK_FALSE(display.set_viewport(Viewport{30, 0, 1, 1}));
    CHECK_FALSE(display.set_viewport(Viewport{0, 80, 1, 1}));
    CHECK_FALSE(display.set_viewport(Viewport{28, 0, 3, 1}));
    CHECK_FALSE(display.set_viewport(Viewport{0, 78, 1, 3}));
    CHECK(display.viewport_full());

    display.set_cursor(5, 5);
    display.arm_line_editor(8);
    display.push_text("ab");
    CHECK(display.cell(5, 5).code == 'a');
    CHECK(display.set_viewport(Viewport{2, 3, 5, 10}));
    CHECK_FALSE(display.editor_active());
    CHECK(display.cell(5, 5).code == 0);
    CHECK(display.cell(5, 6).code == 0);
    // Cancelling restores the arming cell (5, 5) in the old full-grid
    // viewport; the viewport-relative position (5, 5) clamps to the new
    // five-row rectangle and moves with its origin to absolute (6, 8).
    CHECK(display.cursor_row() == 6);
    CHECK(display.cursor_col() == 8);

    display.set_cursor(2, 3);
    display.arm_line_editor(8);
    display.push_text("x");
    CHECK(display.editor_active());
    CHECK(display.set_viewport(Viewport{2, 3, 5, 10}));
    CHECK(display.editor_active());
    CHECK(display.cell(2, 3).code == 'x');
    CHECK(display.set_viewport(Viewport{2, 3, 4, 10}));
    CHECK_FALSE(display.editor_active());
    CHECK(display.cell(2, 3).code == 0);
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 3);

    display.set_cursor(99, 99);
    CHECK(display.cursor_row() == 5);
    CHECK(display.cursor_col() == 12);
    display.reset_viewport();
    CHECK(display.viewport_full());
    // The cursor keeps its position relative to the old viewport: (3, 9)
    // relative to {2, 3, 4, 10}, now (3, 9) on the full grid.
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 9);

    // Moving the viewport moves the cursor with it; shrinking clamps the
    // relative cell; resetting keeps the clamped relative cell.
    CHECK(display.set_viewport(Viewport{4, 5, 10, 20}));
    CHECK(display.cursor_row() == 7);
    CHECK(display.cursor_col() == 14);
    CHECK(display.set_viewport(Viewport{4, 5, 2, 3}));
    CHECK(display.cursor_row() == 5);
    CHECK(display.cursor_col() == 7);
    display.reset_viewport();
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 2);
    display.reset();
    CHECK(display.viewport_full());
}

TEST_CASE("viewport clear and erase leave outside cells untouched") {
    TextDisplay display(8, 12);
    display.set_cursor(1, 1);
    display.put('O');
    display.set_cursor(2, 6);
    display.put('Q');
    display.set_cursor(2, 8);
    display.put('R');
    display.set_cursor(5, 3);
    display.put('X');
    CHECK(display.set_viewport(Viewport{2, 3, 2, 3}));
    display.set_color(0x00112233u, 0x00445566u);
    display.set_cursor(2, 4);
    display.clear_viewport();
    CHECK(display.cell(2, 4).code == 0);
    CHECK(display.cell(2, 4).foreground == 0x00112233u);
    CHECK(display.cell(2, 4).background == 0x00445566u);
    CHECK(display.cell(3, 5).code == 0);
    CHECK(display.cell(1, 1).code == 'O');
    CHECK(display.cell(2, 6).code == 'Q');
    CHECK(display.cell(2, 8).code == 'R');
    CHECK(display.cell(5, 3).code == 'X');
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 3);

    // clear_viewport cancels an active editor and homes the cursor to the
    // viewport origin, leaving cells outside the rectangle untouched.
    display.set_cursor(2, 3);
    display.arm_line_editor(4);
    display.push_text("z");
    CHECK(display.editor_active());
    display.clear_viewport();
    CHECK_FALSE(display.editor_active());
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 3);
    CHECK(display.cell(2, 3).code == 0);
    CHECK(display.cell(5, 3).code == 'X');

    display.set_cursor(2, 3);
    display.put('a');
    display.set_cursor(2, 4);
    display.clear_cells(99);
    CHECK(display.cell(2, 3).code == 'a');
    CHECK(display.cell(2, 4).code == 0);
    CHECK(display.cell(2, 5).code == 0);
    CHECK(display.cell(2, 6).code == 'Q');
    CHECK(display.cursor_col() == 4);

    display.set_cursor(2, 3);
    display.put('b');
    display.put('c');
    display.set_cursor(2, 4);
    display.clear_to_eol();
    CHECK(display.cell(2, 3).code == 'b');
    CHECK(display.cell(2, 4).code == 0);
    CHECK(display.cell(2, 5).code == 0);
    CHECK(display.cell(2, 6).code == 'Q');

    // Host clear() remains full-screen and does not change the selected viewport.
    display.clear();
    CHECK(display.cell(1, 1).code == 0);
    CHECK(display.cell(2, 8).code == 0);
    const Viewport viewport = display.viewport();
    CHECK(viewport.row == 2);
    CHECK(viewport.col == 3);
    CHECK(viewport.rows == 2);
    CHECK(viewport.cols == 3);
}

TEST_CASE("viewport put wraps, tabs and returns inside the rectangle") {
    TextDisplay display(6, 14);
    display.set_cursor(2, 3);
    display.put('A');
    CHECK(display.set_viewport(Viewport{2, 3, 3, 5}));
    display.set_cursor(2, 6);
    display.put('B');
    display.put('C');
    CHECK(display.cell(2, 6).code == 'B');
    CHECK(display.cell(2, 7).code == 'C');
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 3);

    display.set_cursor(2, 3);
    display.put(0x09);  // tab relative to the viewport's left edge
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 3);
    display.set_cursor(2, 4);
    display.put(0x08);
    CHECK(display.cursor_col() == 3);
    display.put(0x08);
    CHECK(display.cursor_col() == 3);
    display.set_cursor(2, 5);
    display.put(0x0D);
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 3);
    display.set_cursor(2, 5);
    display.put(0x0A);
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 3);
}

TEST_CASE("viewport scroll moves only rectangle rows and columns") {
    TextDisplay display(6, 10);
    display.set_cursor(0, 3);
    display.put('O');
    display.set_cursor(2, 6);
    display.put('R');
    display.set_cursor(1, 6);
    display.put('S');
    display.set_cursor(3, 2);
    display.put('L');
    CHECK(display.set_viewport(Viewport{2, 3, 2, 3}));
    display.set_cursor(3, 4);
    display.put('Z');
    display.put('W');
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 3);
    CHECK(display.cell(2, 4).code == 'Z');
    CHECK(display.cell(2, 5).code == 'W');
    CHECK(display.cell(3, 3).code == 0);
    CHECK(display.cell(3, 4).code == 0);
    CHECK(display.cell(3, 5).code == 0);
    CHECK(display.cell(0, 3).code == 'O');
    CHECK(display.cell(2, 6).code == 'R');
    CHECK(display.cell(1, 6).code == 'S');
    CHECK(display.cell(3, 2).code == 'L');
}

TEST_CASE("viewport line editor is confined to the rectangle") {
    TextDisplay display(8, 12);
    CHECK(display.set_viewport(Viewport{2, 3, 2, 5}));
    display.set_cursor(2, 6);
    display.arm_line_editor(16);
    display.push_text("abcd");
    CHECK(display.cell(2, 6).code == 'a');
    CHECK(display.cell(2, 7).code == 'b');
    CHECK(display.cell(2, 8).code == 0);
    CHECK(display.cursor_row() == 2);
    CHECK(display.cursor_col() == 7);
    display.push_text("\n");
    CHECK(display.pending_line_length() == 2);
    CHECK(display.take_line() == std::string("ab"));
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 3);

    TextDisplay scrolling(6, 10);
    CHECK(scrolling.set_viewport(Viewport{2, 3, 2, 4}));
    scrolling.set_cursor(3, 4);
    scrolling.arm_line_editor(16);
    scrolling.push_text("xy\n");
    CHECK(scrolling.pending_line_length() == 2);
    CHECK(scrolling.cell(2, 4).code == 'x');
    CHECK(scrolling.cell(2, 5).code == 'y');
    CHECK(scrolling.cursor_row() == 3);
    CHECK(scrolling.cursor_col() == 3);
}

TEST_CASE("viewport follows a full-grid resize and intersects a custom one") {
    TextDisplay display(8, 12);
    CHECK(display.resize(10, 16));
    CHECK(display.viewport_full());
    CHECK(display.viewport().rows == 10);
    CHECK(display.viewport().cols == 16);

    CHECK(display.set_viewport(Viewport{2, 3, 4, 5}));
    display.set_cursor(5, 7);
    CHECK(display.resize(4, 6));
    Viewport viewport = display.viewport();
    CHECK(viewport.row == 2);
    CHECK(viewport.col == 3);
    CHECK(viewport.rows == 2);
    CHECK(viewport.cols == 3);
    CHECK(display.cursor_row() == 3);
    CHECK(display.cursor_col() == 5);

    // The custom rectangle no longer meets the grid, so the full grid replaces it.
    CHECK(display.resize(2, 3));
    CHECK(display.viewport_full());
    CHECK(display.cursor_row() == 1);
    CHECK(display.cursor_col() == 2);
}
