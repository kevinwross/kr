#include "krdbg/window.h"

#include <string>
#include <string_view>

namespace krdbg::platform {
namespace {

// Headless presenter: tests and --headless scenarios never create an OS window.
// present() deliberately keeps no copy; the caller owns the Canvas.
class NullWindow final : public IWindow {
public:
    bool create(std::string_view title, int width, int height) override {
        title_ = std::string(title);
        width_ = width;
        height_ = height;
        created_ = true;
        return true;
    }
    void destroy() override { created_ = false; }
    [[nodiscard]] bool valid() const override { return created_; }

    bool poll(Event& event) override {
        (void)event;
        return false;
    }
    void present(const Canvas& canvas) override {
        (void)canvas;
    }
    void set_title(std::string_view title) override { title_ = std::string(title); }
    void invalidate() override {}

private:
    bool created_ = false;
    std::string title_;
    int width_ = 0;
    int height_ = 0;
};

class NullVideoWindow final : public IVideoWindow {
public:
    bool create(std::string_view title, int width, int height) override {
        title_ = std::string(title);
        width_ = width;
        height_ = height;
        created_ = true;
        return true;
    }
    void destroy() override { created_ = false; }
    [[nodiscard]] bool valid() const override { return created_; }
    bool poll(Event&) override { return false; }
    void present(const FramebufferView&, bool) override {}
    void set_title(std::string_view title) override { title_ = std::string(title); }

private:
    bool created_ = false;
    std::string title_;
    int width_ = 0;
    int height_ = 0;
};

} // namespace

std::unique_ptr<IWindow> create_window() {
    return std::make_unique<NullWindow>();
}

std::unique_ptr<IVideoWindow> create_video_window() {
    return std::make_unique<NullVideoWindow>();
}

bool open_file_dialog(std::string& path, std::string_view initial_directory,
                      std::string_view target) {
    (void)path;
    (void)initial_directory;
    (void)target;
    return false;
}

bool open_files_dialog(std::string_view initial_directory,
                       std::string_view target,
                       std::vector<std::string>& paths, std::string& error) {
    // The headless presenter has no multi-select picker. Like the single-select
    // and folder pickers it is a refusal, not an error: the caller's paths are
    // left untouched and `error` stays empty. has_file_picker() is false, which
    // is how a caller tells this unavailable service from a user cancellation.
    (void)initial_directory;
    (void)target;
    (void)paths;
    error.clear();
    return false;
}

bool open_project_file_dialog(std::string& path,
                              std::string_view initial_directory,
                              std::string_view target) {
    // The headless presenter has no project picker. Like a cancelled dialog it
    // is a refusal, not an error: the caller's path is left untouched and
    // has_file_picker() is false.
    (void)path;
    (void)initial_directory;
    (void)target;
    return false;
}

bool open_folder_dialog(std::string& path, std::string_view initial_directory) {
    // The headless presenter has no folder picker. Like a cancelled dialog it is
    // a refusal, not an error, and the caller's path is left untouched.
    (void)path;
    (void)initial_directory;
    return false;
}

bool has_file_picker() { return false; }

bool has_folder_picker() { return false; }

std::filesystem::path executable_directory() {
    return {};
}

std::string clipboard_text() {
    return {};
}

bool set_clipboard_text(std::string_view text) {
    (void)text;
    return false;
}

} // namespace krdbg::platform
