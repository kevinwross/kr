#include "krcm/presenter/content.h"

#include <algorithm>
#include <cstddef>

#include "glyphs.h"

namespace krcm::presenter {
namespace {

constexpr std::uint32_t kColorMask = 0x00FFFFFFu;

[[nodiscard]] std::uint32_t blend(std::uint32_t destination, std::uint32_t source,
                                  std::uint32_t coverage) noexcept {
    if (coverage == 0) return destination & kColorMask;
    if (coverage >= 255) return source & kColorMask;
    const std::uint32_t inverse = 255 - coverage;
    const std::uint32_t red =
        (((source >> 16) & 0xFFu) * coverage + ((destination >> 16) & 0xFFu) * inverse +
         127u) /
        255u;
    const std::uint32_t green =
        (((source >> 8) & 0xFFu) * coverage + ((destination >> 8) & 0xFFu) * inverse +
         127u) /
        255u;
    const std::uint32_t blue =
        ((source & 0xFFu) * coverage + (destination & 0xFFu) * inverse + 127u) / 255u;
    return (red << 16) | (green << 8) | blue;
}

[[nodiscard]] bool cells_equal(const krcm::display::Cell& left,
                               const krcm::display::Cell& right) noexcept {
    return left.code == right.code && left.foreground == right.foreground &&
           left.background == right.background;
}

[[nodiscard]] bool cursor_equal(const TextSnapshot& left,
                                const TextSnapshot& right) noexcept {
    return left.cursor_visible == right.cursor_visible &&
           left.cursor_row == right.cursor_row && left.cursor_col == right.cursor_col;
}

[[nodiscard]] bool cursor_index(std::uint16_t rows, std::uint16_t cols, bool visible,
                                std::uint16_t row, std::uint16_t col,
                                std::size_t& index) noexcept {
    if (!visible || rows == 0 || cols == 0 || row >= rows || col >= cols) return false;
    index = static_cast<std::size_t>(row) * cols + col;
    return true;
}

void append_unique(std::vector<std::size_t>& cells, std::size_t index) {
    if (std::find(cells.begin(), cells.end(), index) == cells.end()) {
        cells.push_back(index);
    }
}

}  // namespace

void EmbeddedGlyphSource::draw(krcm::display::Surface& surface, std::uint16_t code,
                               std::int32_t x, std::int32_t y,
                               std::uint32_t foreground) const {
    const std::uint8_t* coverage = glyph_bitmap(code);
    if (coverage == nullptr || !surface.has_mode()) return;
    const auto width = static_cast<std::int32_t>(surface.width());
    const auto height = static_cast<std::int32_t>(surface.height());
    const auto stride = static_cast<std::size_t>(surface.stride());
    std::uint32_t* pixels = surface.back();
    for (std::uint32_t row = 0; row < kCellHeight; ++row) {
        const std::int32_t py = y + static_cast<std::int32_t>(row);
        if (py < 0 || py >= height) continue;
        for (std::uint32_t column = 0; column < kCellWidth; ++column) {
            const std::uint32_t amount = coverage[row * kCellWidth + column];
            if (amount == 0) continue;
            const std::int32_t px = x + static_cast<std::int32_t>(column);
            if (px < 0 || px >= width) continue;
            std::uint32_t& pixel =
                pixels[static_cast<std::size_t>(py) * stride +
                       static_cast<std::size_t>(px)];
            pixel = blend(pixel, foreground, amount);
        }
    }
}

const std::uint8_t* EmbeddedGlyphSource::glyph_bitmap(std::uint16_t code) noexcept {
    if (code < kFirstCode || code > kLastCode) return nullptr;
    const std::size_t index = static_cast<std::size_t>(code - kFirstCode) *
                              detail::kGlyphHeight * detail::kGlyphWidth;
    return detail::kGlyphBitmaps + index;
}

const krcm::display::GlyphSource& embedded_glyphs() noexcept {
    static const EmbeddedGlyphSource source;
    return source;
}

TextCellMetrics text_cell_metrics(const krcm::display::GlyphSource& glyphs,
                                  int font_scale) noexcept {
    const int scale = std::clamp(font_scale, kMinFontScale, kMaxFontScale);
    const auto scaled = [scale](std::uint32_t native) noexcept {
        // Round half up, in integer arithmetic, so every host composes the same
        // pixels; 100% is the native bitmap and therefore exact.
        const std::uint64_t value =
            (static_cast<std::uint64_t>(native) * static_cast<std::uint64_t>(scale) + 50u) /
            100u;
        return static_cast<std::uint32_t>(std::max<std::uint64_t>(1u, value));
    };
    return TextCellMetrics{scaled(glyphs.cell_width()), scaled(glyphs.cell_height())};
}

bool text_grid_for_client_size(int client_width, int client_height, int cell_width,
                               int cell_height, std::uint16_t& rows,
                               std::uint16_t& columns) noexcept {
    if (client_width <= 0 || client_height <= 0 || cell_width <= 0 ||
        cell_height <= 0) {
        return false;
    }
    const auto cells = [](int extent, int cell) noexcept {
        const std::uint64_t rounded =
            (static_cast<std::uint64_t>(extent) +
             static_cast<std::uint64_t>(cell) / 2u) /
            static_cast<std::uint64_t>(cell);
        return static_cast<std::uint32_t>(
            std::clamp<std::uint64_t>(rounded, 1u, krcm::display::kMaximumFieldValue));
    };
    const std::uint32_t candidate_rows = cells(client_height, cell_height);
    const std::uint32_t candidate_columns = cells(client_width, cell_width);
    if (!krcm::display::TextDisplay::valid_geometry(
            static_cast<std::uint16_t>(candidate_rows),
            static_cast<std::uint16_t>(candidate_columns))) {
        return false;
    }
    rows = static_cast<std::uint16_t>(candidate_rows);
    columns = static_cast<std::uint16_t>(candidate_columns);
    return true;
}

bool TextSnapshot::valid() const noexcept {
    if (rows == 0 || cols == 0) return false;
    return cells.size() == static_cast<std::size_t>(rows) * cols;
}

TextSnapshot snapshot_text(const krcm::display::TextDisplay& display) {
    TextSnapshot snapshot;
    snapshot.rows = display.rows();
    snapshot.cols = display.cols();
    snapshot.cells.reserve(static_cast<std::size_t>(snapshot.rows) * snapshot.cols);
    for (std::uint16_t row = 0; row < snapshot.rows; ++row) {
        for (std::uint16_t column = 0; column < snapshot.cols; ++column) {
            snapshot.cells.push_back(display.cell(row, column));
        }
    }
    snapshot.cursor_row = display.cursor_row();
    snapshot.cursor_col = display.cursor_col();
    snapshot.cursor_visible = display.cursor_visible();
    return snapshot;
}

TextDiff diff_text(const TextSnapshot& previous, const TextSnapshot& next) {
    TextDiff diff;
    if (!previous.valid() || !next.valid() || previous.rows != next.rows ||
        previous.cols != next.cols) {
        diff.geometry_changed = true;
        diff.changed = true;
        return diff;
    }

    for (std::size_t index = 0; index < next.cells.size(); ++index) {
        if (!cells_equal(previous.cells[index], next.cells[index])) {
            diff.cells.push_back(index);
        }
    }
    diff.cursor_changed = !cursor_equal(previous, next);

    // A visible cursor is an inverse block, so the previous and the next cell are
    // both repainted: one to clear the block and one to draw it.
    std::size_t old_cursor = 0;
    if (diff.cursor_changed &&
        cursor_index(previous.rows, previous.cols, previous.cursor_visible,
                     previous.cursor_row, previous.cursor_col, old_cursor)) {
        append_unique(diff.cells, old_cursor);
    }
    std::size_t new_cursor = 0;
    if (diff.cursor_changed &&
        cursor_index(next.rows, next.cols, next.cursor_visible, next.cursor_row,
                     next.cursor_col, new_cursor)) {
        append_unique(diff.cells, new_cursor);
    }

    diff.changed = !diff.cells.empty();
    return diff;
}

TextDiff diff_text(const TextSnapshot& previous,
                   const krcm::display::TextDisplay& next) {
    const TextSnapshot snapshot = snapshot_text(next);
    return diff_text(previous, snapshot);
}

Content Content::none() noexcept { return Content{}; }

Content Content::of_text(const krcm::display::TextDisplay& display) noexcept {
    Content content;
    content.kind_ = ContentKind::Text;
    content.text_ = &display;
    return content;
}

Content Content::of_frame(const FrameAccessor& accessor) noexcept {
    Content content;
    content.kind_ = ContentKind::Frame;
    content.frame_ = &accessor;
    return content;
}

void paint_text_cell(krcm::display::Surface& surface,
                     const krcm::display::GlyphSource& glyphs,
                     const krcm::display::Cell& cell, std::uint16_t row,
                     std::uint16_t col, bool inverted) {
    const std::uint32_t cell_width = glyphs.cell_width();
    const std::uint32_t cell_height = glyphs.cell_height();
    if (cell_width == 0 || cell_height == 0) return;
    const auto x = static_cast<std::int32_t>(static_cast<std::uint64_t>(col) * cell_width);
    const auto y = static_cast<std::int32_t>(static_cast<std::uint64_t>(row) * cell_height);
    const std::uint32_t background =
        inverted ? cell.foreground : cell.background;
    const std::uint32_t foreground =
        inverted ? cell.background : cell.foreground;
    surface.fill_rect(x, y, cell_width, cell_height, background);
    glyphs.draw(surface, cell.code, x, y, foreground);
}

}  // namespace krcm::presenter
