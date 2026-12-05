#pragma once

#include "krdbg/window.h"

namespace krdbg::test {

// A test presenter for the popped-out windows. It mimics the null presenter —
// create() succeeds, present() keeps no copy, and polling is empty by default —
// except that a test can play the OS and deliver events to whatever window the
// surface owns. This is the only way to reach the surface's per-window key
// route: the real null presenter's IVideoWindow::poll always returns false, and
// the surface creates its window itself from the platform factory.
void push_video_event(platform::Event event);

// Drops any undelivered events, so every test starts from an empty window queue.
void clear_video_events();

// The client size the surface last passed to a pop-out window's create(). The
// surface owns the window objects, so this is the only observable channel for
// the natural-size contract. Reset by clear_video_events(); {0,0} means no
// window has been created since.
struct WindowSize {
    int width = 0;
    int height = 0;
};
WindowSize last_video_window_size();
// The client size last passed to resize_client() by the surface, and how many
// such calls it made since clear_video_events().
WindowSize last_video_window_resize();
int video_window_resize_calls();

} // namespace krdbg::test
