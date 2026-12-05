#include "test_presenter.h"

#include <deque>
#include <memory>
#include <string_view>

namespace {

using krdbg::FramebufferView;
using krdbg::platform::Event;
using krdbg::platform::IVideoWindow;

std::deque<Event>& pending_events() {
    static std::deque<Event> events;
    return events;
}

krdbg::test::WindowSize& last_created_size() {
    static krdbg::test::WindowSize size;
    return size;
}

// Mirrors src/platform/null/window.cpp's NullVideoWindow: a create() that takes
// the title and geometry, a destroy() that invalidates, a present() that keeps
// no copy, and a poll() whose only events are the ones a test queued.
class TestVideoWindow final : public IVideoWindow {
public:
    bool create(std::string_view title, int width, int height) override {
        (void)title;
        last_created_size() = krdbg::test::WindowSize{width, height};
        created_ = true;
        return true;
    }
    void destroy() override { created_ = false; }
    [[nodiscard]] bool valid() const override { return created_; }
    bool poll(Event& event) override {
        if (pending_events().empty()) {
            return false;
        }
        event = pending_events().front();
        pending_events().pop_front();
        return true;
    }
    void present(const FramebufferView& frame, bool fit) override {
        (void)frame;
        (void)fit;
    }
    void set_title(std::string_view title) override { (void)title; }

private:
    bool created_ = false;
};

} // namespace

namespace krdbg::test {

void push_video_event(platform::Event event) {
    pending_events().push_back(event);
}

void clear_video_events() {
    pending_events().clear();
    last_created_size() = WindowSize{};
}

WindowSize last_video_window_size() { return last_created_size(); }

} // namespace krdbg::test

namespace krdbg::platform {

// The only platform implementation this test target links. The surface reaches
// only create_video_window(); create_window(), open_file_dialog() and
// clipboard_text() belong to the application hosts and are unreferenced here.
std::unique_ptr<IVideoWindow> create_video_window() {
    return std::make_unique<TestVideoWindow>();
}

} // namespace krdbg::platform
