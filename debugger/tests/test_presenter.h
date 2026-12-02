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

} // namespace krdbg::test
