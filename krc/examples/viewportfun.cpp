/*
 * viewportfun.cpp - a krControl viewport example for the common display ABI.
 *
 * Each krControl owns an absolute screen rectangle.  Its constructor saves the
 * current viewport in tempCurrent, enters its rectangle, sets its foreground
 * and background colours, clears the rectangle, and restores the saved
 * viewport.  activate() re-enters the rectangle, applies the control's colours
 * and prints its name; deactivate() restores the viewport, colours and cursor
 * that were current before activation.
 *
 * The grid is 140 columns by 70 rows: the lower control starts at row 50 and is
 * 20 rows tall, so it ends at row 69.  Coordinates are absolute screen cells,
 * with x as the column and y as the row.
 *
 * Build and link it like ttt.c, with the display runtime, then run it on a VM
 * that provides the display ABI (for example kr32 with a null display and
 * --dump display).
 */

#include <stdint.h>
#include <stdio.h>

extern "C" {
#include <krc/display.h>
}

namespace {

const uint32_t kWhite = 0xFFFFFFFFu;
const uint32_t kBlue = 0xFF0000FFu;
const uint32_t kYellow = 0xFFFFFF00u;
const uint32_t kGrey = 0xFF808080u;
const uint32_t kGreen = 0xFF00FF00u;

const int kGridRows = 70;
const int kGridCols = 140;

class krControl {
public:
    krControl(int x, int y, int width, int height, uint32_t fg, uint32_t bg)
        : x_(x), y_(y), width_(width), height_(height), fg_(fg), bg_(bg),
          savedFg_(fg), savedBg_(bg), active_(false) {
        display_get_viewport(&tempCurrent);

        display_cursor_info previousCursor;
        const bool hadCursor = display_get_cursor(&previousCursor) == DISPLAY_OK;

        display_set_viewport(static_cast<uint16_t>(y_), static_cast<uint16_t>(x_),
                             static_cast<uint16_t>(height_), static_cast<uint16_t>(width_));
        display_set_color(fg_, bg_);
        display_clear();
        display_set_viewport(tempCurrent.row, tempCurrent.col, tempCurrent.rows,
                             tempCurrent.cols);
        if (hadCursor) {
            display_cursor(&previousCursor);
        }
    }

    int activate(const char* name) {
        if (!active_) {
            if (display_get_viewport(&tempCurrent) != DISPLAY_OK ||
                display_get_color(&savedFg_, &savedBg_) != DISPLAY_OK ||
                display_get_cursor(&savedCursor_) != DISPLAY_OK) {
                return DISPLAY_BAD_ARGUMENT;
            }
            active_ = true;
        }

        if (display_set_viewport(static_cast<uint16_t>(y_), static_cast<uint16_t>(x_),
                                 static_cast<uint16_t>(height_),
                                 static_cast<uint16_t>(width_)) != DISPLAY_OK ||
            display_set_color(fg_, bg_) != DISPLAY_OK) {
            active_ = false;
            return DISPLAY_BAD_ARGUMENT;
        }

        const display_cursor_info cursor = {static_cast<uint16_t>(y_),
                                             static_cast<uint16_t>(x_), 1};
        display_cursor(&cursor);
        display_puts(name);
        return display_putc('\n');
    }

    int deactivate() {
        if (!active_) {
            return DISPLAY_OK;
        }
        if (display_set_viewport(tempCurrent.row, tempCurrent.col, tempCurrent.rows,
                                 tempCurrent.cols) != DISPLAY_OK) {
            return DISPLAY_BAD_ARGUMENT;
        }
        display_set_color(savedFg_, savedBg_);
        display_cursor(&savedCursor_);
        active_ = false;
        return DISPLAY_OK;
    }

    int puts(const char* text) {
        if (!active_ || text == 0) {
            return DISPLAY_BAD_ARGUMENT;
        }
        return display_puts(text);
    }

    int set_fg(uint32_t colour) {
        fg_ = colour;
        return active_ ? display_set_color(fg_, bg_) : DISPLAY_OK;
    }

    int set_bg(uint32_t colour) {
        bg_ = colour;
        return active_ ? display_set_color(fg_, bg_) : DISPLAY_OK;
    }

    uint32_t get_fg() const { return fg_; }
    uint32_t get_bg() const { return bg_; }

private:
    int x_;
    int y_;
    int width_;
    int height_;
    uint32_t fg_;
    uint32_t bg_;
    display_viewport tempCurrent;
    display_cursor_info savedCursor_;
    uint32_t savedFg_;
    uint32_t savedBg_;
    bool active_;
};

}  // namespace

int main(void) {
    if (display_set_grid(static_cast<uint16_t>(kGridRows),
                         static_cast<uint16_t>(kGridCols), DISPLAY_GRID_FREE) != DISPLAY_OK) {
        printf("viewportfun: cannot set a %dx%d grid\n", kGridCols, kGridRows);
        return 1;
    }

    krControl ctrlUpperLeft(10, 10, 30, 5, kWhite, kBlue);
    krControl ctrlUpperRight(100, 10, 30, 5, kYellow, kGrey);
    krControl ctrlLower(40, 50, 80, 20, kGreen, kGrey);

    ctrlUpperLeft.activate("ctrlUpperLeft");
    ctrlUpperLeft.puts("x=10 y=10 w=30 h=5");
    ctrlUpperLeft.deactivate();

    ctrlUpperRight.activate("ctrlUpperRight");
    ctrlUpperRight.puts("x=100 y=10 w=30 h=5");
    ctrlUpperRight.deactivate();

    ctrlLower.activate("ctrlLower");
    ctrlLower.puts("x=40 y=50 w=80 h=20\n");
    ctrlLower.puts("Three independent viewports on a 140x70 grid.");
    ctrlLower.deactivate();

    return 0;
}
