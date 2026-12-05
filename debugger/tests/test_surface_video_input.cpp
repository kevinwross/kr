#include "test_framework.h"

#include "test_presenter.h"
#include "test_scene.h"

#include <algorithm>
#include <vector>

// The pop-out window's key route: the surface creates the VIDEO window itself
// and receives its keys only through IVideoWindow::poll(), so a surface test
// cannot reach it with handle_event(). test_presenter.cpp is the platform
// implementation this binary links: it mimics the null presenter and lets a test
// queue the events the OS would deliver to that window.

using krdbg::platform::Event;

namespace {

int center_x(krdbg::Rect rect) { return rect.x + rect.width / 2; }
int center_y(krdbg::Rect rect) { return rect.y + rect.height / 2; }

// Opens the VIDEO tab and its pop-out window. The next tick polls the window,
// so the caller queues its events after this returns.
void pop_out_video(krdbg::test::TestScene& scene, bool grant_guest_focus) {
    const krdbg::Rect video = scene.surface->layout().toolbar_video;
    CHECK(scene.click(center_x(video), center_y(video)));
    if (grant_guest_focus) {
        const krdbg::Rect preview = scene.surface->layout().video_preview;
        CHECK(scene.click(center_x(preview), center_y(preview)));
    }
    scene.surface->tick();
    CHECK(scene.surface->video_popped());
}

Event character_key(int character) {
    Event event;
    event.kind = Event::Kind::KeyDown;
    event.character = character;
    return event;
}

Event named_key(int key) {
    Event event;
    event.kind = Event::Kind::KeyDown;
    event.key = key;
    return event;
}

Event resize_event(int width, int height) {
    Event event;
    event.kind = Event::Kind::Resize;
    event.width = width;
    event.height = height;
    return event;
}

} // namespace

// A printable key typed in the popped-out VIDEO window reaches the guest through
// the target's text display, not the COM queue: the same routing the in-surface
// test covers through handle_event().
// The DISPLAY pop-out tracks a guest grid change: a display_set_grid() changes
// the natural client size, so the surface resizes the open pop-out instead of
// merely stretching the new frame into the old client.
KRDBG_TEST(surface_display_popout_resizes_when_the_grid_changes) {
    krdbg::test::clear_video_events();
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    (void)scene.render_hash();
    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(scene.surface->display_popped());
    CHECK_EQ(krdbg::test::video_window_resize_calls(), 0);

    scene.fake_target->display_source().set_grid(30, 80);
    (void)scene.render_hash();

    const krdbg::Point expected = scene.surface->display_popout_size();
    CHECK_EQ(krdbg::test::video_window_resize_calls(), 1);
    const krdbg::test::WindowSize resized =
        krdbg::test::last_video_window_resize();
    CHECK_EQ(resized.width, expected.x);
    CHECK_EQ(resized.height, expected.y);
}

// Dragging the DISPLAY pop-out changes the host text grid in whole cells, so a
// guest polling display_get_grid() sees the new geometry.
// A guest-locked grid is owned by the program: a DISPLAY-pop-out drag must not
// change the grid, and the window is snapped back to the locked natural size.
KRDBG_TEST(surface_display_popout_drag_cannot_resize_a_locked_grid) {
    krdbg::test::clear_video_events();
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    (void)scene.render_hash();
    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(scene.surface->display_popped());
    scene.fake_target->display_source().set_grid_locked(true);

    const krdbg::Point cell = scene.surface->display_cell_size();
    krdbg::test::push_video_event(resize_event(80 * cell.x, 30 * cell.y));
    scene.surface->tick();

    krdbg::TextDisplayView view;
    CHECK(scene.fake_target->display_source().frame(view));
    CHECK_EQ(view.rows, krdbg::FakeTextDisplay::kRows);
    CHECK_EQ(view.cols, krdbg::FakeTextDisplay::kCols);
    const krdbg::Point natural = scene.surface->display_popout_size();
    const krdbg::test::WindowSize restored =
        krdbg::test::last_video_window_resize();
    CHECK_EQ(restored.width, natural.x);
    CHECK_EQ(restored.height, natural.y);
}

KRDBG_TEST(surface_display_popout_drag_updates_the_host_grid) {
    krdbg::test::clear_video_events();
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    (void)scene.render_hash();
    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(scene.surface->display_popped());

    const krdbg::Point cell = scene.surface->display_cell_size();
    krdbg::test::push_video_event(resize_event(80 * cell.x, 30 * cell.y));
    scene.surface->tick();

    krdbg::TextDisplayView view;
    CHECK(scene.fake_target->display_source().frame(view));
    CHECK_EQ(view.rows, 30);
    CHECK_EQ(view.cols, 80);
}

KRDBG_TEST(surface_video_window_forwards_printable_keys_to_the_text_display) {
    krdbg::test::clear_video_events();
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    pop_out_video(scene, true);
    CHECK(scene.fake_target->display_source().keys().empty());

    krdbg::test::push_video_event(character_key('q'));
    scene.surface->tick();

    const std::vector<int>& keys = scene.fake_target->display_source().keys();
    CHECK_EQ(keys.size(), 1U);
    // Guard the front() read: a regression must report the empty queue, not
    // index into it.
    if (!keys.empty()) {
        CHECK_EQ(keys.front(), static_cast<int>('q'));
    }
    CHECK_EQ(scene.surface->com_queued(), 0);
}

// A function key in the popped-out VIDEO window stays with the debugger. F5 is
// passed to key_down(), which starts a run; the same tick then executes the
// guest until it halts, so the executed count and the halt are the observable
// proof that the key arrived. It never becomes guest input.
KRDBG_TEST(surface_video_window_f5_reaches_the_debugger) {
    krdbg::test::clear_video_events();
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    pop_out_video(scene, false);
    CHECK_EQ(scene.fake_target->instructions_executed(), 0U);

    krdbg::test::push_video_event(named_key(krdbg::platform::key::F5));
    scene.surface->tick();

    CHECK(scene.fake_target->halted());
    CHECK(scene.fake_target->instructions_executed() > 0U);
    CHECK(!scene.surface->running());
    CHECK(scene.fake_target->display_source().keys().empty());
    CHECK_EQ(scene.surface->com_queued(), 0);
}

// The DISPLAY pop-out is created at the grid's natural client size at the
// display font scale (columns x display cell width, rows x display cell
// height), not at the old fixed 640x480 or the debugger's own cell metrics.
// The surface owns the window object, so the test presenter records create().
KRDBG_TEST(surface_display_popout_opens_at_the_display_scale_size) {
    krdbg::test::clear_video_events();
    krdbg::test::TestScene scene(true, false, false, true, true, true);
    // Render one frame so the panel has measured the grid and its cells; the
    // pop-out sizes itself from that state.
    (void)scene.render_hash();
    const krdbg::Point expected = scene.surface->display_popout_size();
    CHECK(expected.x > 0);
    CHECK(expected.y > 0);
    CHECK(krdbg::Canvas::display_font_scale() >
          krdbg::Canvas::font_scale());  // 130 > 100 at the shipped defaults

    const krdbg::Rect pop_out = scene.surface->layout().video_pop_out;
    CHECK(scene.click(center_x(pop_out), center_y(pop_out)));
    CHECK(scene.surface->display_popped());
    const krdbg::test::WindowSize created =
        krdbg::test::last_video_window_size();
    CHECK_EQ(created.width, expected.x);
    CHECK_EQ(created.height, expected.y);
    // The natural size is the display cell grid, not the debugger's row metrics.
    CHECK_EQ(created.height,
             std::max(240, krdbg::FakeTextDisplay::kRows *
                               scene.surface->display_cell_size().y));
}
