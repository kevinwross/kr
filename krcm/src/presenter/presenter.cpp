#include "krcm/presenter/presenter.h"

#include <cstddef>
#include <deque>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace krcm::presenter {
namespace {

constexpr std::uint32_t kColorMask = 0x00FFFFFFu;

[[nodiscard]] bool is_quit(const Event& event) noexcept {
    return event.type == EventType::Quit;
}

}  // namespace

class Presenter::Impl {
public:
    explicit Impl(const PresenterConfig& config);
    ~Impl() = default;

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] Backend backend() const noexcept { return backend_; }
    [[nodiscard]] const PresenterStats& stats() const noexcept { return stats_; }
    [[nodiscard]] int window_width() const noexcept;
    [[nodiscard]] int window_height() const noexcept;

    void set_content(Content content);
    [[nodiscard]] bool pump();
    std::uint64_t run(const RunOptions& options);
    [[nodiscard]] bool poll_event(Event& event);
    void post_event(const Event& event);
    void set_title(std::string_view title);

    [[nodiscard]] std::uint32_t presentation_width() const noexcept {
        return presented_.valid() ? presented_.width() : 0;
    }
    [[nodiscard]] std::uint32_t presentation_height() const noexcept {
        return presented_.valid() ? presented_.height() : 0;
    }
    [[nodiscard]] std::uint64_t presentation_hash() const noexcept {
        return presentation_hash_;
    }
    [[nodiscard]] bool screenshot_ppm(const std::string& path) const;

private:
    void render();
    void render_text();
    void render_frame();
    void present_view(const FrameView& view);
    [[nodiscard]] std::size_t cursor_cell() const noexcept;

    PresenterConfig config_;
    Backend backend_ = Backend::Null;
    std::unique_ptr<Window> window_;
    bool valid_ = false;
    bool closed_ = false;

    Content content_;
    bool content_changed_ = true;
    TextSnapshot last_text_;
    bool has_text_ = false;
    std::uint64_t last_frame_number_ = 0;
    std::uint64_t last_frame_hash_ = 0;

    // The composed text image. Frame content is presented as a view over the VM's
    // own committed storage and is never copied into a Surface (ADR 0074).
    krcm::display::Surface presentation_;
    FrameView presented_;
    std::uint64_t presentation_hash_ = 0;

    PresenterStats stats_;
    std::deque<Event> events_;
    std::vector<Event> posted_;
};

Presenter::Impl::Impl(const PresenterConfig& config) : config_(config) {
    if (config_.window.width <= 0 || config_.window.height <= 0) {
        throw std::invalid_argument(
            "krcm::presenter::Presenter: window width and height must be positive");
    }
    backend_ = config_.backend == Backend::Auto ? compiled_backend() : config_.backend;
    if (!backend_available(backend_)) {
        throw std::invalid_argument(
            "krcm::presenter::Presenter: the requested backend was not compiled into "
            "this package");
    }
    config_.backend = backend_;
    window_ = create_window(backend_);
    if (!window_) return;
    WindowConfig window = config_.window;
    window.fit = config_.fit;
    valid_ = window_->open(window);
    if (!valid_) {
        window_.reset();
    }
}

int Presenter::Impl::window_width() const noexcept {
    if (!valid_ || !window_) return 0;
    return window_->width();
}

int Presenter::Impl::window_height() const noexcept {
    if (!valid_ || !window_) return 0;
    return window_->height();
}

void Presenter::Impl::set_content(Content content) {
    if (content == content_) return;
    content_ = content;
    content_changed_ = true;
    has_text_ = false;
    last_frame_number_ = 0;
    last_frame_hash_ = 0;
}

bool Presenter::Impl::pump() {
    if (!valid_ || closed_) return false;
    ++stats_.pumps;
    if (window_ != nullptr) {
        Event event;
        while (window_->poll(event)) {
            if (is_quit(event)) {
                closed_ = true;
                continue;
            }
            events_.push_back(std::move(event));
        }
    }
    for (Event& event : posted_) {
        if (is_quit(event)) {
            closed_ = true;
        }
        events_.push_back(std::move(event));
    }
    posted_.clear();
    if (closed_) return false;
    render();
    return true;
}

std::uint64_t Presenter::Impl::run(const RunOptions& options) {
    std::uint64_t pumps = 0;
    std::uint64_t idle = 0;
    while (!closed_) {
        const std::uint64_t presents = stats_.presents;
        if (!pump()) break;
        ++pumps;
        if (stats_.presents != presents) {
            idle = 0;
        } else {
            ++idle;
        }
        if (options.max_pumps != 0 && pumps >= options.max_pumps) break;
        if (options.max_idle_pumps != 0 && idle >= options.max_idle_pumps) break;
    }
    return pumps;
}

bool Presenter::Impl::poll_event(Event& event) {
    if (events_.empty()) return false;
    event = std::move(events_.front());
    events_.pop_front();
    return true;
}

void Presenter::Impl::post_event(const Event& event) { posted_.push_back(event); }

void Presenter::Impl::set_title(std::string_view title) {
    if (window_) {
        window_->set_title(title);
    }
}

void Presenter::Impl::render() {
    if (content_.kind() == ContentKind::Text && content_.text() != nullptr) {
        render_text();
    } else if (content_.kind() == ContentKind::Frame && content_.frame() != nullptr) {
        render_frame();
    }
}

std::size_t Presenter::Impl::cursor_cell() const noexcept {
    if (!last_text_.cursor_visible || last_text_.rows == 0 || last_text_.cols == 0 ||
        last_text_.cursor_row >= last_text_.rows ||
        last_text_.cursor_col >= last_text_.cols) {
        return static_cast<std::size_t>(-1);
    }
    return static_cast<std::size_t>(last_text_.cursor_row) * last_text_.cols +
           last_text_.cursor_col;
}

void Presenter::Impl::render_text() {
    const krcm::display::TextDisplay& display = *content_.text();
    TextSnapshot next = snapshot_text(display);
    if (!config_.show_cursor) {
        next.cursor_visible = false;
    }

    TextDiff diff;
    if (!has_text_) {
        diff.geometry_changed = true;
        diff.changed = true;
    } else {
        diff = diff_text(last_text_, next);
    }
    if (!diff.changed) {
        last_text_ = std::move(next);
        has_text_ = true;
        return;
    }

    const auto width = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next.cols) * EmbeddedGlyphSource::kCellWidth);
    const auto height = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next.rows) * EmbeddedGlyphSource::kCellHeight);
    const bool geometry = diff.geometry_changed || !presentation_.has_mode() ||
                          presentation_.width() != width ||
                          presentation_.height() != height;
    if (geometry) {
        if (!krcm::display::Surface::mode_valid(width, height)) return;
        if (!presentation_.set_mode(width, height)) return;
        presentation_.clear(krcm::display::kDefaultBackground);
        ++stats_.full_repaints;
    }

    last_text_ = std::move(next);
    has_text_ = true;
    const std::size_t cursor = cursor_cell();
    const std::uint32_t columns = last_text_.cols;
    if (geometry) {
        const std::size_t count = last_text_.cells.size();
        for (std::size_t index = 0; index < count; ++index) {
            const auto row = static_cast<std::uint16_t>(index / columns);
            const auto column = static_cast<std::uint16_t>(index % columns);
            paint_text_cell(presentation_, embedded_glyphs(), last_text_.cells[index],
                            row, column, index == cursor);
        }
        stats_.cells_repainted += count;
    } else {
        for (const std::size_t index : diff.cells) {
            const auto row = static_cast<std::uint16_t>(index / columns);
            const auto column = static_cast<std::uint16_t>(index % columns);
            paint_text_cell(presentation_, embedded_glyphs(), last_text_.cells[index],
                            row, column, index == cursor);
        }
        stats_.cells_repainted += diff.cells.size();
    }

    presentation_.flip();
    present_view(FrameView(presentation_.width(), presentation_.height(),
                           presentation_.stride(), presentation_.front()));
}

void Presenter::Impl::render_frame() {
    const FrameView view = make_frame_view(*content_.frame());
    if (!view.valid()) {
        // The VM has set the content but has not committed a frame yet; the next
        // pump tries again.
        return;
    }
    const std::uint64_t number = view.frame_number();
    std::uint64_t hash = 0;
    bool changed = content_changed_ || number != last_frame_number_;
    if (number == 0) {
        // No commit counter: the content hash is the only gate. A VM that tracks
        // its commits makes this fallback unnecessary.
        hash = view.hash();
        changed = content_changed_ || hash != last_frame_hash_;
        if (!changed) return;
    } else if (!changed) {
        return;
    }
    last_frame_number_ = number;
    last_frame_hash_ = hash;
    ++stats_.frame_changes;
    content_changed_ = false;
    present_view(view);
}

void Presenter::Impl::present_view(const FrameView& view) {
    if (!view.valid()) return;
    presented_ = view;
    presentation_hash_ = view.hash();
    ++stats_.presents;
    if (window_ != nullptr) {
        window_->present(view);
    }
}

bool Presenter::Impl::screenshot_ppm(const std::string& path) const {
    if (!presented_.valid()) return false;
    std::ofstream output(path, std::ios::binary);
    if (!output) return false;
    output << "P6\n" << presented_.width() << " " << presented_.height() << "\n255\n";
    for (std::uint32_t row = 0; row < presented_.height(); ++row) {
        const std::uint32_t* line =
            presented_.pixels() + static_cast<std::size_t>(row) * presented_.stride();
        for (std::uint32_t column = 0; column < presented_.width(); ++column) {
            const std::uint32_t pixel = line[column] & kColorMask;
            const char rgb[3] = {static_cast<char>((pixel >> 16) & 0xFFu),
                                 static_cast<char>((pixel >> 8) & 0xFFu),
                                 static_cast<char>(pixel & 0xFFu)};
            output.write(rgb, 3);
        }
    }
    return static_cast<bool>(output);
}

Presenter::Presenter(const PresenterConfig& config)
    : impl_(std::make_unique<Impl>(config)) {}

Presenter::~Presenter() = default;

bool Presenter::valid() const noexcept { return impl_->valid(); }
Backend Presenter::backend() const noexcept { return impl_->backend(); }
const PresenterStats& Presenter::stats() const noexcept { return impl_->stats(); }
int Presenter::window_width() const noexcept { return impl_->window_width(); }
int Presenter::window_height() const noexcept { return impl_->window_height(); }
void Presenter::set_content(Content content) { impl_->set_content(std::move(content)); }
bool Presenter::pump() { return impl_->pump(); }
std::uint64_t Presenter::run(const RunOptions& options) { return impl_->run(options); }
bool Presenter::poll_event(Event& event) { return impl_->poll_event(event); }
void Presenter::post_event(const Event& event) { impl_->post_event(event); }
void Presenter::set_title(std::string_view title) { impl_->set_title(title); }
std::uint32_t Presenter::presentation_width() const noexcept {
    return impl_->presentation_width();
}
std::uint32_t Presenter::presentation_height() const noexcept {
    return impl_->presentation_height();
}
std::uint64_t Presenter::presentation_hash() const noexcept {
    return impl_->presentation_hash();
}
bool Presenter::screenshot_ppm(const std::string& path) const {
    return impl_->screenshot_ppm(path);
}

}  // namespace krcm::presenter
