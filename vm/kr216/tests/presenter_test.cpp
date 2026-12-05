// Headless tests for the emulator's presenter session (tools/kr216-emu/display_session.*).
//
// Every case uses krcm::presenter's null backend, so no OS window opens and the result is
// host-independent: the machine's TextDisplay is rendered into the presenter's composed surface,
// the presentation hash and PPM output are deterministic, and the neutral events a platform
// backend would produce reach the display's line editor, key queue and click queue exactly as
// --display-input's scripted text does.

#include <cstdint>
#include <cstdio>
#include <string>

#include "display_session.h"
#include "krcm/display/display_abi.h"
#include "krcm/display/text_display.h"
#include "krcm/presenter/event.h"
#include "krcm/presenter/window.h"
#include "kr216/machine.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

// The presenter's native 8x16 cell and the display's reference 80x30 grid. Tests that assert
// exact pixel geometry pin the 100% font scale; the shipped default (130%, 10x21 cells) has
// its own rows.
constexpr std::uint32_t kCellWidth = 8;
constexpr std::uint32_t kCellHeight = 16;
constexpr std::uint32_t kColumns = 80;
constexpr std::uint32_t kRows = 30;

krcm::presenter::Event text_event(char character) {
    krcm::presenter::Event event;
    event.type = krcm::presenter::EventType::TextInput;
    event.codepoint = static_cast<std::uint32_t>(static_cast<unsigned char>(character));
    return event;
}

krcm::presenter::Event key_event(krcm::presenter::Key key) {
    krcm::presenter::Event event;
    event.type = krcm::presenter::EventType::KeyDown;
    event.key = key;
    return event;
}

krcm::presenter::Event click_event(std::int32_t x, std::int32_t y,
                                  krcm::presenter::MouseButton button) {
    krcm::presenter::Event event;
    event.type = krcm::presenter::EventType::MouseDown;
    event.x = x;
    event.y = y;
    event.button = button;
    return event;
}

// The composed image is the cell grid at the presenter font's cell size, and a second session over
// the same unchanged display produces the same hash: the rendering is a pure function of the
// cells, colours and cursor.
void test_render_and_determinism() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    display.set_color(0xFFE8E8E8u, 0xFF102030u);
    display.put_string("kr216 presenter golden\n");
    display.put_string("abcdefghijklmnopqrstuvwxyz 0123456789\n");
    display.set_cursor(3, 7);

    std::uint64_t first_hash = 0;
    {
        kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test", 100);
        check(session.valid(), "a null-backend session is valid");
        check(session.backend() == krcm::presenter::Backend::Null,
              "the session keeps the requested backend");
        check(session.pump(), "the first pump presents the initial screen");
        check(session.presentations() == 1, "the initial screen is presented once");
        check(session.presentation_width() == kColumns * kCellWidth,
              "the presentation width is the grid width in cells");
        check(session.presentation_height() == kRows * kCellHeight,
              "the presentation height is the grid height in cells");
        first_hash = session.presentation_hash();
        check(first_hash != 0, "the presentation hash is set");
        check(session.pump(), "a second pump succeeds");
        check(session.presentations() == 1,
              "an unchanged screen is not presented a second time");
    }
    {
        kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test", 100);
        check(session.pump(), "the replayed session presents");
        check(session.presentation_hash() == first_hash,
              "an unchanged display hashes the same in a second session");
    }
}

// A changed cell repaints and changes the hash: the dirty-cell diff gates the present, so a
// windowed run does not upload an unchanged image every pump.
void test_changed_cell_repaints() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    display.put_string("before");
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test");
    check(session.pump(), "the first pump presents");
    const std::uint64_t before = session.presentation_hash();
    display.put('X');
    check(session.pump(), "the pump after a write succeeds");
    check(session.presentations() == 2, "a changed screen is presented again");
    check(session.presentation_hash() != before, "a changed screen hashes differently");
}

// The line editor consumes typed text and the mapped keys, exactly as push_text() does for
// --display-input: printable characters are inserted and Enter completes the line.
void test_text_and_line_editor() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test");
    check(session.pump(), "the session presents before input");

    display.arm_line_editor(16);
    session.post_event(text_event('h'));
    session.post_event(text_event('i'));
    session.post_event(key_event(krcm::presenter::Key::Enter));
    check(session.pump(), "the input pump succeeds");
    check(display.line_ready(), "typed text plus Enter completes the edited line");
    const std::string line = display.take_line().value_or(std::string());
    check(line == "hi", "the completed line carries the typed text");

    // Backspace, Left and Right are the display ABI's editor keys: a draft can be corrected.
    display.arm_line_editor(16);
    session.post_event(text_event('x'));
    session.post_event(text_event('y'));
    session.post_event(key_event(krcm::presenter::Key::Backspace));
    session.post_event(text_event('z'));
    session.post_event(key_event(krcm::presenter::Key::Enter));
    check(session.pump(), "the correcting pump succeeds");
    check(display.take_line().value_or(std::string()) == "xz",
          "Backspace erases the character before the caret");

    // Escape cancels the draft: no line is delivered and the editor is inactive again.
    display.arm_line_editor(16);
    session.post_event(text_event('q'));
    session.post_event(key_event(krcm::presenter::Key::Escape));
    check(session.pump(), "the cancelling pump succeeds");
    check(!display.editor_active(), "Escape drops the line editor");
    check(!display.line_ready(), "Escape delivers no line");
}

// Without an armed editor the display queues raw keys: a mapped key and a printable character
// are queued for GET_KEY, while a key the display ABI has no code for is dropped.
void test_raw_key_queue() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test");
    check(session.pump(), "the session presents before input");

    session.post_event(key_event(krcm::presenter::Key::Left));
    session.post_event(key_event(krcm::presenter::Key::Up));  // no display ABI key code
    session.post_event(text_event('a'));
    check(session.pump(), "the key pump succeeds");
    check(display.get_key() == krcm::display::kKeyLeft,
          "the Left key is queued with the display ABI's code");
    check(display.get_key() == 'a', "a printable character is queued as its byte");
    check(display.get_key() == krcm::display::kStatusNotReady,
          "a key with no display ABI mapping is dropped");
}

// A mouse button becomes a click at the cell under the pointer. At the pinned 100% scale the
// image fills the 640x480 window, so a client pixel maps straight through the cell grid.
void test_click_reaches_device() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test", 100);
    check(session.pump(), "the session presents before input");

    const auto half_cell_x = static_cast<std::int32_t>(kCellWidth / 2);
    const auto half_cell_y = static_cast<std::int32_t>(kCellHeight / 2);
    session.post_event(click_event(
        static_cast<std::int32_t>(5 * kCellWidth) + half_cell_x,
        static_cast<std::int32_t>(2 * kCellHeight) + half_cell_y,
        krcm::presenter::MouseButton::Right));
    check(session.pump(), "the click pump succeeds");
    krcm::display::Click click;
    check(display.take_click(click), "the click reaches the display's click queue");
    check(click.row == 2 && click.col == 5, "the click names the cell under the pointer");
    check(click.buttons == krcm::display::kButtonRight,
          "the right button is forwarded with its display ABI mask");
}

// The standalone presenter's font scale is the krdbg DISPLAY scale: 130% by default, and it
// sizes the text image and the window; 100% is the native 8x16 cell.
void test_font_scale() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    {
        kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test");
        check(session.pump(), "the default-scale session presents");
        check(session.presentation_width() == kColumns * 10,
              "the default 130% scale composes 10-pixel cells");
        check(session.presentation_height() == kRows * 21,
              "the default 130% scale composes 21-pixel cells");
        check(session.window_width() == static_cast<int>(kColumns) * 10,
              "the window opens at the scaled natural width");
        check(session.window_height() == static_cast<int>(kRows) * 21,
              "the window opens at the scaled natural height");
    }
    {
        kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test",
                                      100);
        check(session.pump(), "the 100% session presents");
        check(session.presentation_width() == kColumns * kCellWidth,
              "100% is the native cell width");
        check(session.presentation_height() == kRows * kCellHeight,
              "100% is the native cell height");
    }
    {
        kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test",
                                      200);
        check(session.pump(), "the 200% session presents");
        check(session.presentation_width() == kColumns * 16,
              "200% doubles the cell width");
        check(session.presentation_height() == kRows * 32,
              "200% doubles the cell height");
    }
}

// A drag of an unlocked text window is a host grid request: the grid takes the new whole-cell
// size and the window snaps to it.
void test_unlocked_grid_follows_a_drag() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test", 100);
    check(session.pump(), "the session presents before the drag");

    krcm::presenter::Event resize;
    resize.type = krcm::presenter::EventType::Resize;
    resize.width = 505;   // 63.1 cells at 8 px -> 63
    resize.height = 301;  // 18.8 cells at 16 px -> 19
    session.post_event(resize);
    check(session.pump(), "the drag pump succeeds");
    check(display.cols() == 63, "an unlocked drag changes the host grid columns");
    check(display.rows() == 19, "an unlocked drag changes the host grid rows");
    check(session.window_width() == 63 * 8, "the window snaps to the whole-cell width");
    check(session.window_height() == 19 * 16, "the window snaps to the whole-cell height");
    check(session.pump(), "the pump after the grid change succeeds");
    check(session.presentation_width() == 63 * 8,
          "the next presentation composes the new grid width");
    check(session.presentation_height() == 19 * 16,
          "the next presentation composes the new grid height");
}

// A guest set_grid() is followed even while the window is open: the window resizes to the new
// natural size instead of stretching the new grid into the old client.
void test_guest_grid_change_resizes_the_window() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test", 100);
    check(session.pump(), "the session presents at the default grid");

    check(display.set_grid(20, 40, false), "the guest requests a new grid");
    check(session.pump(), "the pump after the guest grid change succeeds");
    check(session.window_width() == 40 * 8, "the window follows the new grid width");
    check(session.window_height() == 20 * 16, "the window follows the new grid height");
    check(session.pump(), "the repaint pump succeeds");
    check(session.presentation_width() == 40 * 8,
          "the presentation follows the new grid width");
}

// A guest-locked grid owns its geometry: a drag is refused, the user cannot resize, and the
// window snaps back to the locked natural size.
void test_locked_grid_refuses_a_drag() {
    kr216::Machine machine;
    krcm::display::TextDisplay& display = machine.display();
    check(display.set_grid(20, 40, true), "the guest locks a grid");
    kr216::DisplaySession session(display, krcm::presenter::Backend::Null, "kr216 test", 100);
    check(session.pump(), "the locked session presents");
    check(session.window_width() == 40 * 8, "the locked window is the natural width");
    check(session.window_height() == 20 * 16, "the locked window is the natural height");

    krcm::presenter::Event resize;
    resize.type = krcm::presenter::EventType::Resize;
    resize.width = 700;
    resize.height = 500;
    session.post_event(resize);
    check(session.pump(), "the refused drag pump succeeds");
    check(display.cols() == 40 && display.rows() == 20,
          "a locked grid keeps its geometry");
    check(session.window_width() == 40 * 8, "a locked grid snaps the width back");
    check(session.window_height() == 20 * 16, "a locked grid snaps the height back");
}

}  // namespace

int main() {
    test_render_and_determinism();
    test_changed_cell_repaints();
    test_text_and_line_editor();
    test_raw_key_queue();
    test_click_reaches_device();
    test_font_scale();
    test_unlocked_grid_follows_a_drag();
    test_guest_grid_change_resizes_the_window();
    test_locked_grid_refuses_a_drag();

    if (failures != 0) {
        std::fprintf(stderr, "presenter_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("presenter_test: all presenter cases passed\n");
    return 0;
}
