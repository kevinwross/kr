#include "krcm/display/text_display.h"

#include <algorithm>
#include <cassert>
#include <stdexcept>
#include <utility>

namespace krcm::display {
namespace {

constexpr std::uint16_t kCellBackspace = 0x08;
constexpr std::uint16_t kCellTab = 0x09;
constexpr std::uint16_t kCellLineFeed = 0x0A;
constexpr std::uint16_t kCellCarriageReturn = 0x0D;

constexpr std::uint16_t kTabWidth = 8;

// A display larger than this is a configuration mistake rather than a screen: the cells are
// host memory and nothing in the ABI promises a bound beyond the 16-bit geometry fields.
constexpr std::uint32_t kMaximumCells = 4'000'000u;

}  // namespace

TextDisplay::TextDisplay()
    : TextDisplay(kDefaultRows, kDefaultCols, kDefaultForeground, kDefaultBackground) {}

TextDisplay::TextDisplay(std::uint16_t rows, std::uint16_t cols, std::uint32_t foreground,
                         std::uint32_t background)
    : rows_(rows),
      cols_(cols),
      default_foreground_(foreground),
      default_background_(background),
      foreground_(foreground),
      background_(background),
      viewport_{0, 0, rows, cols} {
    if (!valid_geometry(rows, cols)) {
        throw std::invalid_argument(
            "TextDisplay: the geometry must be 1-32767 rows and columns within 4,000,000 cells");
    }
    cells_.resize(static_cast<std::size_t>(rows) * cols);
    for (Cell& cell : cells_) {
        cell = Cell{0, foreground_, background_};
    }
}

bool TextDisplay::valid_geometry(std::uint16_t rows, std::uint16_t cols) noexcept {
    return rows != 0 && cols != 0 && rows <= 32767 && cols <= 32767 &&
           static_cast<std::uint32_t>(rows) * static_cast<std::uint32_t>(cols) <= kMaximumCells;
}

Info TextDisplay::info() const noexcept {
    return Info{kAbiVersion, rows_, cols_};
}

bool TextDisplay::resize(std::uint16_t rows, std::uint16_t cols) {
    if (!valid_geometry(rows, cols)) {
        return false;
    }
    if (rows == rows_ && cols == cols_) {
        return true;
    }
    const bool was_full = viewport_full();
    const std::uint32_t old_right =
        static_cast<std::uint32_t>(viewport_.col) + viewport_.cols;
    const std::uint32_t old_bottom =
        static_cast<std::uint32_t>(viewport_.row) + viewport_.rows;
    if (editor_active_) {
        // The echo is anchored in the old geometry; cancel it before changing the grid so a
        // resize cannot leave the editor writing outside the new cells.
        cancel_editor_line();
    }
    // Keep the cursor on the same relative cell of the viewport surface. The old
    // absolute origin is still in viewport_ until the new rectangle is chosen below.
    const std::uint16_t relative_row =
        static_cast<std::uint16_t>(cursor_row_ - viewport_.row);
    const std::uint16_t relative_col =
        static_cast<std::uint16_t>(cursor_col_ - viewport_.col);
    std::vector<Cell> resized(static_cast<std::size_t>(rows) * cols,
                              Cell{0, foreground_, background_});
    const std::uint16_t copied_rows = std::min(rows, rows_);
    const std::uint16_t copied_cols = std::min(cols, cols_);
    for (std::uint16_t row = 0; row < copied_rows; ++row) {
        for (std::uint16_t col = 0; col < copied_cols; ++col) {
            resized[static_cast<std::size_t>(row) * cols + col] =
                cells_[static_cast<std::size_t>(row) * cols_ + col];
        }
    }
    cells_ = std::move(resized);
    rows_ = rows;
    cols_ = cols;
    if (was_full) {
        viewport_ = Viewport{0, 0, rows_, cols_};
    } else if (viewport_.row >= rows_ || viewport_.col >= cols_) {
        // The custom rectangle no longer meets the grid at all.
        viewport_ = Viewport{0, 0, rows_, cols_};
    } else {
        viewport_.rows = static_cast<std::uint16_t>(
            std::min<std::uint32_t>(old_bottom, rows_) - viewport_.row);
        viewport_.cols = static_cast<std::uint16_t>(
            std::min<std::uint32_t>(old_right, cols_) - viewport_.col);
    }
    const std::uint16_t clamped_row = std::min<std::uint16_t>(
        relative_row, static_cast<std::uint16_t>(viewport_.rows - 1));
    const std::uint16_t clamped_col = std::min<std::uint16_t>(
        relative_col, static_cast<std::uint16_t>(viewport_.cols - 1));
    set_cursor(static_cast<std::uint16_t>(viewport_.row + clamped_row),
               static_cast<std::uint16_t>(viewport_.col + clamped_col));
    return true;
}

bool TextDisplay::set_viewport(const Viewport& viewport) {
    if (viewport.rows == 0 || viewport.cols == 0 || viewport.row >= rows_ ||
        viewport.col >= cols_ ||
        static_cast<std::uint32_t>(viewport.row) + viewport.rows > rows_ ||
        static_cast<std::uint32_t>(viewport.col) + viewport.cols > cols_) {
        return false;
    }
    if (viewport.row == viewport_.row && viewport.col == viewport_.col &&
        viewport.rows == viewport_.rows && viewport.cols == viewport_.cols) {
        return true;
    }
    if (editor_active_) {
        cancel_editor_line();
    }
    // A viewport is an independent surface: a cursor on relative cell (r, c)
    // stays on (r, c) when the rectangle moves, and only clamps when the new
    // rectangle is too small to contain that relative cell.
    const std::uint16_t relative_row =
        static_cast<std::uint16_t>(cursor_row_ - viewport_.row);
    const std::uint16_t relative_col =
        static_cast<std::uint16_t>(cursor_col_ - viewport_.col);
    viewport_ = viewport;
    const std::uint16_t clamped_row = std::min<std::uint16_t>(
        relative_row, static_cast<std::uint16_t>(viewport_.rows - 1));
    const std::uint16_t clamped_col = std::min<std::uint16_t>(
        relative_col, static_cast<std::uint16_t>(viewport_.cols - 1));
    set_cursor(static_cast<std::uint16_t>(viewport_.row + clamped_row),
               static_cast<std::uint16_t>(viewport_.col + clamped_col));
    return true;
}

void TextDisplay::reset_viewport() {
    if (viewport_full()) {
        return;
    }
    if (editor_active_) {
        cancel_editor_line();
    }
    const std::uint16_t relative_row =
        static_cast<std::uint16_t>(cursor_row_ - viewport_.row);
    const std::uint16_t relative_col =
        static_cast<std::uint16_t>(cursor_col_ - viewport_.col);
    viewport_ = Viewport{0, 0, rows_, cols_};
    set_cursor(std::min<std::uint16_t>(
                   relative_row, static_cast<std::uint16_t>(rows_ - 1)),
               std::min<std::uint16_t>(
                   relative_col, static_cast<std::uint16_t>(cols_ - 1)));
}

bool TextDisplay::set_grid(std::uint16_t rows, std::uint16_t cols, bool locked) {
    if (!valid_geometry(rows, cols)) {
        return false;
    }
    if (grid_fixed_ && (rows != rows_ || cols != cols_)) {
        return false;
    }
    if (!resize(rows, cols)) {
        return false;
    }
    grid_locked_ = locked;
    return true;
}

void TextDisplay::clear_cells(std::uint32_t count) {
    const std::uint32_t available =
        static_cast<std::uint32_t>(viewport_.col) + viewport_.cols - cursor_col_;
    const std::uint32_t cleared = std::min(count, available);
    for (std::uint32_t offset = 0; offset < cleared; ++offset) {
        cells_[index(cursor_row_,
                     static_cast<std::uint16_t>(cursor_col_ + offset))] =
            Cell{0, foreground_, background_};
    }
}

void TextDisplay::clear_to_eol() {
    clear_cells(static_cast<std::uint32_t>(viewport_.col) + viewport_.cols - cursor_col_);
}

void TextDisplay::change_color_range(std::uint16_t row, std::uint16_t col,
                                     std::uint16_t rows, std::uint16_t cols,
                                     std::uint32_t color, bool foreground) noexcept {
    if (rows == 0 || cols == 0) return;
    const std::uint32_t end_row =
        std::min<std::uint32_t>(rows_, static_cast<std::uint32_t>(row) + rows);
    const std::uint32_t end_col =
        std::min<std::uint32_t>(cols_, static_cast<std::uint32_t>(col) + cols);
    if (row >= end_row || col >= end_col) return;
    for (std::uint32_t r = row; r < end_row; ++r) {
        for (std::uint32_t c = col; c < end_col; ++c) {
            Cell& cell = cells_[index(static_cast<std::uint16_t>(r),
                                     static_cast<std::uint16_t>(c))];
            if (foreground) {
                cell.foreground = color;
            } else {
                cell.background = color;
            }
        }
    }
}

void TextDisplay::change_color_bg(std::uint16_t row, std::uint16_t col,
                                  std::uint16_t rows, std::uint16_t cols,
                                  std::uint32_t color) noexcept {
    change_color_range(row, col, rows, cols, color, false);
}

void TextDisplay::change_color_fg(std::uint16_t row, std::uint16_t col,
                                  std::uint16_t rows, std::uint16_t cols,
                                  std::uint32_t color) noexcept {
    change_color_range(row, col, rows, cols, color, true);
}

const Cell& TextDisplay::cell(std::uint16_t row, std::uint16_t col) const {
    assert(row < rows_ && col < cols_);
    return cells_[index(row, col)];
}

void TextDisplay::clear() {
    for (Cell& cell : cells_) {
        cell = Cell{0, foreground_, background_};
    }
}

void TextDisplay::clear_viewport() {
    if (editor_active_) {
        cancel_editor_line();
    }
    const std::uint16_t right = viewport_right();
    const std::uint16_t bottom = viewport_bottom();
    for (std::uint16_t row = viewport_.row; row <= bottom; ++row) {
        for (std::uint16_t col = viewport_.col; col <= right; ++col) {
            cells_[index(row, col)] = Cell{0, foreground_, background_};
        }
    }
    cursor_row_ = viewport_.row;
    cursor_col_ = viewport_.col;
}

void TextDisplay::reset() {
    foreground_ = default_foreground_;
    background_ = default_background_;
    cursor_row_ = 0;
    cursor_col_ = 0;
    cursor_visible_ = true;
    keys_.clear();
    clicks_.clear();
    editor_active_ = false;
    line_.clear();
    caret_ = 0;
    editor_row_ = 0;
    editor_col_ = 0;
    editor_limit_ = 0;
    echoed_ = 0;
    completed_line_.reset();
    input_closed_ = false;
    grid_locked_ = false;
    viewport_ = Viewport{0, 0, rows_, cols_};
    clear();
}

void TextDisplay::set_color(std::uint32_t foreground, std::uint32_t background) noexcept {
    foreground_ = foreground;
    background_ = background;
}

void TextDisplay::scroll() {
    const std::uint16_t right = viewport_right();
    const std::uint16_t bottom = viewport_bottom();
    for (std::uint32_t row = static_cast<std::uint32_t>(viewport_.row) + 1; row <= bottom;
         ++row) {
        for (std::uint16_t col = viewport_.col; col <= right; ++col) {
            cells_[index(static_cast<std::uint16_t>(row - 1), col)] =
                cells_[index(static_cast<std::uint16_t>(row), col)];
        }
    }
    fill_row(bottom);
}

void TextDisplay::fill_row(std::uint16_t row) {
    const std::uint16_t right = viewport_right();
    for (std::uint16_t col = viewport_.col; col <= right; ++col) {
        cells_[index(row, col)] = Cell{0, foreground_, background_};
    }
}

void TextDisplay::line_feed() {
    ++cursor_row_;
    if (cursor_row_ > viewport_bottom()) {
        scroll();
        cursor_row_ = viewport_bottom();
    }
}

void TextDisplay::advance() {
    ++cursor_col_;
    if (cursor_col_ > viewport_right()) {
        cursor_col_ = viewport_.col;
        line_feed();
    }
}

void TextDisplay::put(std::uint16_t code) {
    if (put_observer_) {
        put_observer_(code);
    }
    switch (code) {
    case kCellBackspace:
        if (cursor_col_ > viewport_.col) --cursor_col_;
        return;
    case kCellTab: {
        const std::uint32_t relative =
            static_cast<std::uint32_t>(cursor_col_ - viewport_.col);
        const std::uint32_t next = (relative / kTabWidth + 1) * kTabWidth;
        if (next >= viewport_.cols) {
            cursor_col_ = viewport_.col;
            line_feed();
        } else {
            cursor_col_ = static_cast<std::uint16_t>(viewport_.col + next);
        }
        return;
    }
    case kCellLineFeed:
        cursor_col_ = viewport_.col;
        line_feed();
        return;
    case kCellCarriageReturn:
        cursor_col_ = viewport_.col;
        return;
    default:
        cells_[index(cursor_row_, cursor_col_)] = Cell{code, foreground_, background_};
        advance();
        return;
    }
}

void TextDisplay::put_string(std::string_view text) {
    for (const char byte : text) {
        put(static_cast<std::uint16_t>(static_cast<unsigned char>(byte)));
    }
}

void TextDisplay::set_cursor(std::uint16_t row, std::uint16_t col) noexcept {
    const std::uint16_t top = viewport_.row;
    const std::uint16_t left = viewport_.col;
    const std::uint16_t bottom = viewport_bottom();
    const std::uint16_t right = viewport_right();
    cursor_row_ = row < top ? top
                            : (row > bottom ? bottom : row);
    cursor_col_ = col < left ? left
                             : (col > right ? right : col);
}

void TextDisplay::push_key(std::uint16_t code) {
    if (code > kMaximumKeyCode) return;
    if (input_closed_) return;
    if (editor_active_) {
        handle_editor_key(code);
        return;
    }
    keys_.push_back(code);
}

void TextDisplay::push_text(std::string_view text) {
    for (const char byte : text) {
        const auto value = static_cast<std::uint16_t>(static_cast<unsigned char>(byte));
        if (value == static_cast<std::uint16_t>('\r')) continue;
        if (value == static_cast<std::uint16_t>('\n')) {
            push_key(kKeyEnter);
            continue;
        }
        push_key(value);
    }
}

void TextDisplay::push_click(std::uint16_t row, std::uint16_t col, std::uint16_t buttons) {
    clicks_.push_back(Click{row, col, buttons});
}

void TextDisplay::close_input() noexcept {
    if (input_closed_) return;
    input_closed_ = true;
    if (!editor_active_) return;
    if (line_.empty()) {
        cancel_editor_line();
    } else {
        // End of input with a partial line: deliver it, exactly as a terminal delivers the
        // last unterminated line at end of file. The echo stays and the cursor moves on.
        complete_editor_line();
    }
}

int TextDisplay::get_key() {
    if (keys_.empty()) return kStatusNotReady;
    const int code = keys_.front();
    keys_.pop_front();
    return code;
}

bool TextDisplay::take_click(Click& click) {
    if (clicks_.empty()) return false;
    click = clicks_.front();
    clicks_.pop_front();
    return true;
}

void TextDisplay::arm_line_editor(std::uint16_t capacity, std::string_view prefill) {
    if (!editor_active_) {
        editor_active_ = true;
        editor_row_ = cursor_row_;
        editor_col_ = cursor_col_;
        line_.assign(prefill.begin(), prefill.end());
        caret_ = line_.size();
        editor_limit_ = 0;
        echoed_ = 0;
    }
    // One byte is reserved for the NUL the guest wrapper appends when there is room. A
    // smaller capacity on a later poll does not truncate the line the guest already has: the
    // line is delivered only when the caller's buffer can hold it (docs/display-abi.md).
    const std::size_t from_capacity = capacity > 0 ? capacity - 1u : 0u;
    const std::size_t on_row =
        static_cast<std::size_t>(viewport_.col) + viewport_.cols - editor_col_;
    editor_limit_ = std::min(from_capacity, on_row);
    if (caret_ > line_.size()) caret_ = line_.size();
    render_editor_line();
    place_editor_cursor();
}

std::size_t TextDisplay::pending_line_length() const noexcept {
    return completed_line_.has_value() ? completed_line_->size() : 0u;
}

std::optional<std::string> TextDisplay::take_line() {
    if (!completed_line_.has_value()) return std::nullopt;
    std::optional<std::string> line = std::move(completed_line_);
    completed_line_.reset();
    return line;
}

void TextDisplay::handle_editor_key(std::uint16_t code) {
    switch (code) {
    case kKeyEnter:
        complete_editor_line();
        return;
    case kKeyEscape:
        cancel_editor_line();
        return;
    case kKeyBackspace:
        if (caret_ > 0) {
            line_.erase(caret_ - 1, 1);
            --caret_;
            render_editor_line();
            place_editor_cursor();
        }
        return;
    case kKeyLeft:
        if (caret_ > 0) --caret_;
        place_editor_cursor();
        return;
    case kKeyRight:
        if (caret_ < line_.size()) ++caret_;
        place_editor_cursor();
        return;
    default:
        // 8-bit ASCII printable codes are inserted; every other key is ignored by the
        // editor and is not queued for GET_KEY.
        if (code >= 0x20 && code < 0x7F && line_.size() < editor_limit_) {
            line_.insert(caret_, 1, static_cast<char>(code));
            ++caret_;
            render_editor_line();
            place_editor_cursor();
        }
        return;
    }
}

void TextDisplay::render_editor_line() {
    const std::size_t span = std::max(echoed_, line_.size());
    const std::uint16_t right = viewport_right();
    for (std::size_t offset = 0; offset < span; ++offset) {
        const auto col = static_cast<std::uint16_t>(editor_col_ + offset);
        if (col > right) break;
        const auto code = offset < line_.size()
                              ? static_cast<std::uint16_t>(
                                    static_cast<unsigned char>(line_[offset]))
                              : static_cast<std::uint16_t>(0);
        cells_[index(editor_row_, col)] = Cell{code, foreground_, background_};
    }
    echoed_ = line_.size();
}

void TextDisplay::place_editor_cursor() {
    cursor_row_ = editor_row_;
    const auto col = static_cast<std::size_t>(editor_col_) + caret_;
    const std::uint16_t right = viewport_right();
    cursor_col_ = col <= right ? static_cast<std::uint16_t>(col) : right;
}

void TextDisplay::complete_editor_line() {
    completed_line_ = line_;
    editor_active_ = false;
    line_.clear();
    caret_ = 0;
    echoed_ = 0;
    editor_limit_ = 0;
    // The typed line stays on screen and the cursor moves to the start of the next row.
    ++editor_row_;
    if (editor_row_ > viewport_bottom()) {
        scroll();
        editor_row_ = viewport_bottom();
    }
    cursor_row_ = editor_row_;
    cursor_col_ = viewport_.col;
}

void TextDisplay::cancel_editor_line() {
    const std::uint16_t right = viewport_right();
    for (std::size_t offset = 0; offset < echoed_; ++offset) {
        const auto col = static_cast<std::uint16_t>(editor_col_ + offset);
        if (col > right) break;
        cells_[index(editor_row_, col)] = Cell{0, foreground_, background_};
    }
    editor_active_ = false;
    line_.clear();
    caret_ = 0;
    editor_limit_ = 0;
    echoed_ = 0;
    cursor_row_ = editor_row_;
    cursor_col_ = editor_col_;
}

}  // namespace krcm::display
