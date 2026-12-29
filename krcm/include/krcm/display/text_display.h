#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "krcm/display/display_abi.h"

namespace krcm::display {

// The host text display behind the common display ABI. It owns a character grid and the input
// queues; a VM front end maps its hypercall surface onto DisplayService, and a front end
// renders the cells. The screen is host state: the guest never has screen memory and no
// command returns a cell.
//
// A cell is a 16-bit code plus XRGB8888 foreground and background; the high byte of a colour
// is stored and not interpreted. Cell codes are 16-bit; guest strings are 8-bit ASCII today.
class TextDisplay {
public:
    // A display with the default geometry and colours.
    TextDisplay();
    // rows and cols must be 1-32767 and the screen may not exceed 4,000,000 cells; either
    // violation throws std::invalid_argument. Colours are stored verbatim.
    TextDisplay(std::uint16_t rows, std::uint16_t cols,
                std::uint32_t foreground = kDefaultForeground,
                std::uint32_t background = kDefaultBackground);

    // ---- geometry and cells ---------------------------------------------------------
    [[nodiscard]] std::uint16_t rows() const noexcept { return rows_; }
    [[nodiscard]] std::uint16_t cols() const noexcept { return cols_; }
    [[nodiscard]] Info info() const noexcept;
    // row and col must be inside the screen. The reference stays valid for the object's life.
    [[nodiscard]] const Cell& cell(std::uint16_t row, std::uint16_t col) const;

    // Replaces the geometry. The overlapping top-left cells survive, newly exposed cells are
    // blanks in the current colours, and the cursor and an active line editor are brought back
    // inside the new grid. False, with nothing changed, for a geometry the constructor would
    // reject.
    bool resize(std::uint16_t rows, std::uint16_t cols);
    // True when rows and cols are a geometry this display accepts: the constructor, resize and
    // set_grid all apply this one rule, so a front end validating a request cannot disagree
    // with the resize it is about to perform.
    [[nodiscard]] static bool valid_geometry(std::uint16_t rows, std::uint16_t cols) noexcept;
    // resize() plus the guest-visible lock bit. The lock is advisory to the host's window
    // policy; SET_GRID may always change it. False, with nothing changed, when the geometry is
    // invalid or the fixed-grid policy refuses a different geometry (see set_grid_fixed).
    bool set_grid(std::uint16_t rows, std::uint16_t cols, bool locked);
    [[nodiscard]] bool grid_locked() const noexcept { return grid_locked_; }
    void set_grid_locked(bool locked) noexcept { grid_locked_ = locked; }
    // Host policy for SET_GRID. While fixed, a guest request may change the lock but not the
    // geometry: set_grid() refuses a different geometry and the service answers
    // DISPLAY_GRID_FIXED. The flag is host configuration, not guest state, so reset() leaves it
    // set. A host with a resizable window leaves it clear.
    void set_grid_fixed(bool fixed) noexcept { grid_fixed_ = fixed; }
    [[nodiscard]] bool grid_fixed() const noexcept { return grid_fixed_; }

    // The active absolute rectangle for text output. It starts as the full grid. Text output,
    // erase, scroll, cursor movement and the line editor stay inside it; cells outside it are
    // never changed by those operations. Host clear() remains a full-screen operation.
    [[nodiscard]] Viewport viewport() const noexcept { return viewport_; }
    // True only while the viewport covers the whole current grid.
    [[nodiscard]] bool viewport_full() const noexcept {
        return viewport_.row == 0 && viewport_.col == 0 && viewport_.rows == rows_ &&
               viewport_.cols == cols_;
    }
    // Applies a rectangle that must be wholly inside the current grid with non-zero extents.
    // False with nothing changed means the rectangle was invalid. Setting the identical
    // rectangle is a no-op (an active editor survives); changing to a different valid
    // rectangle cancels an active editor (like a grid change). The cursor keeps its
    // viewport-relative row/column, so it moves with the rectangle and only clamps when the
    // new rectangle is too small. reset_viewport and resize preserve that relative position too.
    bool set_viewport(const Viewport& viewport);
    // Restores the full-grid rectangle without clearing cells. A no-op when already full.
    void reset_viewport();

    // Erases up to count cells starting at the cursor, in the current row only, clipped at the
    // viewport's right edge. A blank is code 0 with the current colours. The cursor does not
    // move and nothing wraps or scrolls.
    void clear_cells(std::uint32_t count);
    // clear_cells() from the cursor through the viewport's last column in the current row.
    void clear_to_eol();

    // ---- range colour ----------------------------------------------------------------
    // Recolours every cell in the absolute screen rectangle [row, row + rows) by
    // [col, col + cols), clipped to the full grid. All cells change, including blanks;
    // each cell keeps its code and the other colour. The cursor, active viewport, line
    // editor, current colours and input queues are untouched. A zero rows or cols is a
    // no-op. The guest commands pass their absolute rectangle straight through; the
    // active viewport neither offsets nor clips these primitives.
    void change_color_bg(std::uint16_t row, std::uint16_t col, std::uint16_t rows,
                         std::uint16_t cols, std::uint32_t color) noexcept;
    void change_color_fg(std::uint16_t row, std::uint16_t col, std::uint16_t rows,
                         std::uint16_t cols, std::uint32_t color) noexcept;

    // ---- screen and colours ---------------------------------------------------------
    // Host full-screen clear: fills every cell with the current colours and code 0. The cursor,
    // viewport and input queues are left alone; reset() is the full device reset.
    void clear();
    // Fills only the active viewport with the current colours and code 0. The cursor homes to
    // the viewport's top-left cell, an active line editor is cancelled, and the input queues
    // are left alone. The cursor visibility is unchanged.
    void clear_viewport();
    // Clears the screen back to the configured default colours, homes and shows the cursor,
    // and drops the input queues, the line editor and any completed line.
    void reset();

    // The colours used for new text and for clear()/scrolling. The high byte is stored but
    // not interpreted.
    void set_color(std::uint32_t foreground, std::uint32_t background) noexcept;
    [[nodiscard]] std::uint32_t foreground() const noexcept { return foreground_; }
    [[nodiscard]] std::uint32_t background() const noexcept { return background_; }

    // Writes one cell code at the cursor and advances it inside the viewport. 0x08, 0x09, 0x0A
    // and 0x0D are control codes (backspace, tab, newline, carriage return) and are not stored.
    // Wrapping and scrolling stop at the viewport's right/bottom edges; tab stops and column
    // zero are relative to the viewport's left edge. Cells outside the viewport never change.
    void put(std::uint16_t code);
    // Writes each byte as a 16-bit cell code. Bytes are 8-bit ASCII today.
    void put_string(std::string_view text);
    // Passive debugger observation of guest text writes. Called for each put()
    // cell code (including control codes) before the grid changes; a host
    // front end may install one observer. The display never calls it for
    // cursor/colour/clear operations. Observers must not throw.
    using PutObserver = std::function<void(std::uint16_t)>;
    void set_put_observer(PutObserver observer) {
        put_observer_ = std::move(observer);
    }

    // ---- cursor ---------------------------------------------------------------------
    // Host-side absolute screen cells. Requests outside the viewport are clamped to its last
    // row or column. DisplayService translates the guest ABI's viewport-relative cursor
    // coordinates to and from these absolute values.
    void set_cursor(std::uint16_t row, std::uint16_t col) noexcept;
    void set_cursor_visible(bool visible) noexcept { cursor_visible_ = visible; }
    [[nodiscard]] std::uint16_t cursor_row() const noexcept { return cursor_row_; }
    [[nodiscard]] std::uint16_t cursor_col() const noexcept { return cursor_col_; }
    [[nodiscard]] bool cursor_visible() const noexcept { return cursor_visible_; }

    // ---- host input -----------------------------------------------------------------
    // Routes a key to the line editor while one is active and to the raw key queue
    // otherwise. While a line editor is active the editor consumes every key, so a key the
    // editor ignores is not queued for GET_KEY. Once close_input() has run, keys are ignored.
    // A code above kMaximumKeyCode is not a guest-visible key and is ignored at push time,
    // so the queue never holds a value GET_KEY would have to discard.
    void push_key(std::uint16_t code);
    // Queues each byte as a key. Line feeds act as Enter and carriage returns are dropped;
    // the bytes are otherwise queued or edited exactly as push_key() would.
    void push_text(std::string_view text);
    // Queues a click event; row and col are cell coordinates and buttons is the mask above.
    void push_click(std::uint16_t row, std::uint16_t col, std::uint16_t buttons);

    // Closes the input source: no further keys or text can arrive. An armed editor's
    // non-empty draft becomes the completed line (its echo stays and the cursor moves on as
    // Enter would); an empty draft is cancelled. After queued keys are drained, READ_LINE and
    // GET_KEY answer kStatusEndOfInput instead of kStatusNotReady. The click queue is a
    // separate device and is unaffected. reset() reopens the source.
    void close_input() noexcept;
    [[nodiscard]] bool input_closed() const noexcept { return input_closed_; }

    // Pops the oldest queued key, or kStatusNotReady when the queue is empty.
    [[nodiscard]] int get_key();
    // Pops the oldest queued click; returns false when the queue is empty.
    bool take_click(Click& click);

    // ---- host line editor -----------------------------------------------------------
    // READ_LINE arms the editor: typing is echoed at the cursor position where the guest
    // first asked, Enter completes the line and Escape cancels it. The guest receives only
    // the completed line; the editor never writes guest memory. A smaller capacity on a
    // later poll does not truncate an existing line; the completed line is delivered only
    // when the caller's buffer holds it. A non-empty prefill seeds the editor and leaves the
    // caret after its last character; it is used only on the arming call.
    void arm_line_editor(std::uint16_t capacity, std::string_view prefill = {});
    [[nodiscard]] bool editor_active() const noexcept { return editor_active_; }
    [[nodiscard]] bool line_ready() const noexcept { return completed_line_.has_value(); }
    // The byte length of the completed line, or 0 when no line is ready.
    [[nodiscard]] std::size_t pending_line_length() const noexcept;
    // Returns the completed line and clears the ready state; empty optional when none is
    // ready.
    [[nodiscard]] std::optional<std::string> take_line();

private:
    [[nodiscard]] std::size_t index(std::uint16_t row, std::uint16_t col) const noexcept {
        return static_cast<std::size_t>(row) * cols_ + col;
    }
    void scroll();
    void line_feed();
    void advance();
    void fill_row(std::uint16_t row);
    [[nodiscard]] std::uint16_t viewport_right() const noexcept {
        return static_cast<std::uint16_t>(viewport_.col + viewport_.cols - 1);
    }
    [[nodiscard]] std::uint16_t viewport_bottom() const noexcept {
        return static_cast<std::uint16_t>(viewport_.row + viewport_.rows - 1);
    }
    void handle_editor_key(std::uint16_t code);
    void change_color_range(std::uint16_t row, std::uint16_t col, std::uint16_t rows,
                            std::uint16_t cols, std::uint32_t color,
                            bool foreground) noexcept;
    void render_editor_line();
    void place_editor_cursor();
    void complete_editor_line();
    void cancel_editor_line();

    std::uint16_t rows_;
    std::uint16_t cols_;
    std::uint32_t default_foreground_;
    std::uint32_t default_background_;
    std::uint32_t foreground_;
    std::uint32_t background_;
    std::vector<Cell> cells_;
    Viewport viewport_;
    bool grid_locked_ = false;
    bool grid_fixed_ = false;

    std::uint16_t cursor_row_ = 0;
    std::uint16_t cursor_col_ = 0;
    bool cursor_visible_ = true;

    std::deque<std::uint16_t> keys_;
    std::deque<Click> clicks_;
    bool input_closed_ = false;

    bool editor_active_ = false;
    PutObserver put_observer_;
    std::string line_;
    std::size_t caret_ = 0;
    std::uint16_t editor_row_ = 0;
    std::uint16_t editor_col_ = 0;
    std::size_t editor_limit_ = 0;
    std::size_t echoed_ = 0;
    std::optional<std::string> completed_line_;
};

}  // namespace krcm::display
