#include "krcm/presenter/presenter.h"

#include <algorithm>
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

    [[nodiscard]] int font_scale() const noexcept { return config_.font_scale; }
    void set_font_scale(int percent);
    [[nodiscard]] int text_cell_width() const noexcept;
    [[nodiscard]] int text_cell_height() const noexcept;
    void resize_client(int width, int height);
    void set_resize_unit(int width, int height);
    void set_resizable(bool resizable);
    [[nodiscard]] int resize_unit_width() const noexcept { return resize_unit_width_; }
    [[nodiscard]] int resize_unit_height() const noexcept { return resize_unit_height_; }
    [[nodiscard]] bool text_cell_at(int client_x, int client_y, std::uint16_t columns,
                                    std::uint16_t rows, std::uint16_t& row,
                                    std::uint16_t& column) const noexcept;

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
    // Presents the composed native text image, scaled to the font's cell size. At
    // 100% the native buffer is presented directly. False when the image cannot be
    // handed to the backend (the caller then keeps the frame pending).
    [[nodiscard]] bool present_text_image(std::uint32_t scaled_width,
                                         std::uint32_t scaled_height,
                                         TextCellMetrics cells);
    [[nodiscard]] static std::size_t cursor_cell(const TextSnapshot& text) noexcept;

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
    // own committed storage and is never copied into a Surface (ADR 0074). Text is
    // composed at the font's native 8x16 cell and then scaled by the font scale, so
    // a fractional scale is one deterministic nearest-neighbour pass over integer
    // cell geometry rather than a per-glyph approximation.
    krcm::display::Surface presentation_;
    std::vector<std::uint32_t> scaled_pixels_;
    FrameView presented_;
    std::uint64_t presentation_hash_ = 0;
    int resize_unit_width_ = 0;
    int resize_unit_height_ = 0;

    PresenterStats stats_;
    std::deque<Event> events_;
    std::vector<Event> posted_;
};

Presenter::Impl::Impl(const PresenterConfig& config) : config_(config) {
    if (config_.window.width <= 0 || config_.window.height <= 0) {
        throw std::invalid_argument(
            "krcm::presenter::Presenter: window width and height must be positive");
    }
    config_.font_scale =
        std::clamp(config_.font_scale, kMinFontScale, kMaxFontScale);
    backend_ = config_.backend == Backend::Auto ? compiled_backend() : config_.backend;
    if (!backend_available(backend_)) {
        throw std::invalid_argument(
            "krcm::presenter::Presenter: the requested backend was not compiled into "
            "this package");
    }
    config_.backend = backend_;
    window_ = create_window(backend_);
    if (!window_) return;
    valid_ = window_->open(config_.window);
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

void Presenter::Impl::set_font_scale(int percent) {
    const int clamped = std::clamp(percent, kMinFontScale, kMaxFontScale);
    if (clamped == config_.font_scale) return;
    config_.font_scale = clamped;
    // The cell metrics changed, so the next text render is a full repaint at the
    // new geometry even when the cells themselves are unchanged. Frame content is
    // independent of the font.
    has_text_ = false;
}

int Presenter::Impl::text_cell_width() const noexcept {
    return static_cast<int>(text_cell_metrics(embedded_glyphs(), config_.font_scale).width);
}

int Presenter::Impl::text_cell_height() const noexcept {
    return static_cast<int>(text_cell_metrics(embedded_glyphs(), config_.font_scale).height);
}

void Presenter::Impl::resize_client(int width, int height) {
    if (window_ != nullptr && width > 0 && height > 0) {
        window_->resize_client(width, height);
    }
}

void Presenter::Impl::set_resize_unit(int width, int height) {
    resize_unit_width_ = std::max(0, width);
    resize_unit_height_ = std::max(0, height);
    if (window_ != nullptr) {
        window_->set_resize_unit(resize_unit_width_, resize_unit_height_);
    }
}

void Presenter::Impl::set_resizable(bool resizable) {
    if (window_ != nullptr) {
        window_->set_resizable(resizable);
    }
}

bool Presenter::Impl::text_cell_at(int client_x, int client_y, std::uint16_t columns,
                                   std::uint16_t rows, std::uint16_t& row,
                                   std::uint16_t& column) const noexcept {
    if (content_.kind() != ContentKind::Text || !has_text_ || columns == 0 || rows == 0) {
        return false;
    }
    const int image_width = static_cast<int>(presentation_width());
    const int image_height = static_cast<int>(presentation_height());
    const int client_width = window_width();
    const int client_height = window_height();
    const Rect fitted = present_rect(image_width, image_height, client_width,
                                     client_height, config_.window.fit);
    if (fitted.empty() || client_x < fitted.x || client_y < fitted.y ||
        client_x >= fitted.x + fitted.width || client_y >= fitted.y + fitted.height) {
        return false;
    }
    // The fit rectangle may round one pixel over the native image at its far
    // border; clamp like the display session always has rather than dropping a
    // legitimate click on the last cell.
    const int image_x = (client_x - fitted.x) * image_width / fitted.width;
    const int image_y = (client_y - fitted.y) * image_height / fitted.height;
    const int cell = image_x / std::max(1, text_cell_width());
    const int line = image_y / std::max(1, text_cell_height());
    if (cell < 0 || line < 0 || cell >= static_cast<int>(columns) ||
        line >= static_cast<int>(rows)) {
        return false;
    }
    column = static_cast<std::uint16_t>(cell);
    row = static_cast<std::uint16_t>(line);
    return true;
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

std::size_t Presenter::Impl::cursor_cell(const TextSnapshot& text) noexcept {
    if (!text.cursor_visible || text.rows == 0 || text.cols == 0 ||
        text.cursor_row >= text.rows || text.cursor_col >= text.cols) {
        return static_cast<std::size_t>(-1);
    }
    return static_cast<std::size_t>(text.cursor_row) * text.cols + text.cursor_col;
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

    const krcm::display::GlyphSource& glyphs = embedded_glyphs();
    const TextCellMetrics cells = text_cell_metrics(glyphs, config_.font_scale);
    const auto width = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next.cols) * glyphs.cell_width());
    const auto height = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next.rows) * glyphs.cell_height());
    const auto scaled_width = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next.cols) * cells.width);
    const auto scaled_height = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next.rows) * cells.height);
    // Validate the image against the presentation limits before composing or
    // advancing the diff state. A refused frame stays pending, so the next pump
    // retries it instead of treating the updated snapshot as already shown.
    const bool scaled = cells.width != EmbeddedGlyphSource::kCellWidth ||
                        cells.height != EmbeddedGlyphSource::kCellHeight;
    if (scaled && (scaled_width > FrameView::kMaxDimension ||
                   scaled_height > FrameView::kMaxDimension ||
                   static_cast<std::uint64_t>(scaled_width) * scaled_height >
                       FrameView::kMaxPixels)) {
        ++stats_.dropped_text_frames;
        return;
    }
    const bool geometry = diff.geometry_changed || !presentation_.has_mode() ||
                          presentation_.width() != width ||
                          presentation_.height() != height;
    if (geometry) {
        if (!presentation_.set_mode(width, height)) {
            ++stats_.dropped_text_frames;
            return;
        }
        presentation_.clear(krcm::display::kDefaultBackground);
        ++stats_.full_repaints;
    }

    const std::size_t cursor = cursor_cell(next);
    const std::uint32_t columns = next.cols;
    if (geometry) {
        const std::size_t count = next.cells.size();
        for (std::size_t index = 0; index < count; ++index) {
            const auto row = static_cast<std::uint16_t>(index / columns);
            const auto column = static_cast<std::uint16_t>(index % columns);
            paint_text_cell(presentation_, glyphs, next.cells[index], row, column,
                            index == cursor);
        }
        stats_.cells_repainted += count;
    } else {
        for (const std::size_t index : diff.cells) {
            const auto row = static_cast<std::uint16_t>(index / columns);
            const auto column = static_cast<std::uint16_t>(index % columns);
            paint_text_cell(presentation_, glyphs, next.cells[index], row, column,
                            index == cursor);
        }
        stats_.cells_repainted += diff.cells.size();
    }

    presentation_.flip();
    if (!present_text_image(scaled_width, scaled_height, cells)) {
        ++stats_.dropped_text_frames;
        return;
    }
    // Commit the snapshot only once the new image is actually on its way to the
    // backend; a refused image must not make the next pump diff against it and
    // return early, which would leave the window frozen on the previous content.
    last_text_ = std::move(next);
    has_text_ = true;
}

bool Presenter::Impl::present_text_image(std::uint32_t scaled_width,
                                         std::uint32_t scaled_height,
                                         TextCellMetrics cells) {
    const std::uint32_t native_width = presentation_.width();
    const std::uint32_t native_height = presentation_.height();
    if (native_width == 0 || native_height == 0 || scaled_width == 0 ||
        scaled_height == 0) {
        return false;
    }
    if (cells.width == EmbeddedGlyphSource::kCellWidth &&
        cells.height == EmbeddedGlyphSource::kCellHeight) {
        const FrameView native(native_width, native_height, presentation_.stride(),
                               presentation_.front());
        if (!native.valid()) return false;
        present_view(native);
        return true;
    }
    // A fractional scale is a whole-image nearest-neighbour pass. The target is an
    // exact whole number of cells, so cell boundaries land on the same source
    // column whatever the percentage and the glyph stays one integer cell.
    if (scaled_width > FrameView::kMaxDimension ||
        scaled_height > FrameView::kMaxDimension ||
        static_cast<std::uint64_t>(scaled_width) * scaled_height >
            FrameView::kMaxPixels) {
        return false;
    }
    const std::size_t pixels =
        static_cast<std::size_t>(scaled_width) * scaled_height;
    if (scaled_pixels_.size() != pixels) {
        scaled_pixels_.resize(pixels);
    }
    const std::uint32_t* source = presentation_.front();
    const std::uint32_t source_stride = presentation_.stride();
    for (std::uint32_t y = 0; y < scaled_height; ++y) {
        const std::uint32_t source_y = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(y) * native_height / scaled_height);
        const std::uint32_t* line =
            source + static_cast<std::size_t>(source_y) * source_stride;
        std::uint32_t* destination =
            scaled_pixels_.data() + static_cast<std::size_t>(y) * scaled_width;
        for (std::uint32_t x = 0; x < scaled_width; ++x) {
            const std::uint32_t source_x = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(x) * native_width / scaled_width);
            destination[x] = line[source_x];
        }
    }
    const FrameView scaled(scaled_width, scaled_height, scaled_width,
                           scaled_pixels_.data());
    if (!scaled.valid()) return false;
    present_view(scaled);
    return true;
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
int Presenter::font_scale() const noexcept { return impl_->font_scale(); }
void Presenter::set_font_scale(int percent) { impl_->set_font_scale(percent); }
int Presenter::text_cell_width() const noexcept { return impl_->text_cell_width(); }
int Presenter::text_cell_height() const noexcept { return impl_->text_cell_height(); }
void Presenter::resize_client(int width, int height) {
    impl_->resize_client(width, height);
}
void Presenter::set_resize_unit(int width, int height) {
    impl_->set_resize_unit(width, height);
}
void Presenter::set_resizable(bool resizable) { impl_->set_resizable(resizable); }
int Presenter::resize_unit_width() const noexcept { return impl_->resize_unit_width(); }
int Presenter::resize_unit_height() const noexcept { return impl_->resize_unit_height(); }
bool Presenter::text_cell_at(int client_x, int client_y, std::uint16_t columns,
                            std::uint16_t rows, std::uint16_t& row,
                            std::uint16_t& column) const noexcept {
    return impl_->text_cell_at(client_x, client_y, columns, rows, row, column);
}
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
