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
 * The grid is 140 columns by 40 rows.  Viewport and screen coordinates are
 * absolute cells, with x as the column and y as the row: ctrlUpperLeft covers x=10..39,
 * y=10..14; ctrlUpperRight covers x=100..129, y=10..14; ctrlLower covers
 * x=40..99, y=35..39.
 * Cursor coordinates are relative to the active viewport, so each control's
 * cursor is (0, 0) on its own surface.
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

const int kGridRows = 40;
const int kGridCols = 140;

class krControl {
public:
    krControl(int x, int y, int width, int height, uint32_t fg, uint32_t bg)
        : x_(x), y_(y), width_(width), height_(height), fg_(fg), bg_(bg),
          savedFg_(fg), savedBg_(bg), active_(false), name_("krControl") {
        display_get_viewport(&tempCurrent);

        cursor_.row = 0;
        cursor_.col = 0;
        cursor_.visible = 1;

        display_cursor_info previousCursor;
        const bool hadCursor = display_get_cursor(&previousCursor) == DISPLAY_OK;

        display_set_viewport(static_cast<uint16_t>(y_), static_cast<uint16_t>(x_),
                             static_cast<uint16_t>(height_), static_cast<uint16_t>(width_));
        display_set_color(fg_, bg_);
        display_cursor(&cursor_);
        display_clear();

        // Restore saved viewport and cursor
        display_set_viewport(tempCurrent.row, tempCurrent.col, tempCurrent.rows,
                             tempCurrent.cols);
        if (hadCursor) {
            display_cursor(&previousCursor);
        }
    }

    int activate() {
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

        display_cursor(&cursor_);
        display_puts(name_);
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

    void set_name(const char* name) { name_ = name; }

private:
    int x_;
    int y_;
    int width_;
    int height_;
    uint32_t fg_;
    uint32_t bg_;
    display_cursor_info cursor_;
    display_viewport tempCurrent;
    display_cursor_info savedCursor_;
    uint32_t savedFg_;
    uint32_t savedBg_;
    bool active_;
    const char* name_;
};

}  // namespace

int main(void) {
    if (display_set_grid(static_cast<uint16_t>(kGridRows),
                         static_cast<uint16_t>(kGridCols), DISPLAY_GRID_FREE) != DISPLAY_OK) {
        printf("viewportfun: cannot set a %dx%d grid\n", kGridCols, kGridRows);
        return 1;
    }
 
    krControl ctrlUpperLeft(5, 5, 30, 5, kWhite, kBlue);
    krControl ctrlUpperRight(80, 5, 40, 25, kYellow, kGrey);
    krControl ctrlLower(40, 35, 60, 5, kGreen, kGrey);

    
    krControl ctrlGlyphs( 10, 15, 16, 16, DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);

   
    ctrlUpperLeft.set_name("ctrlUpperLeft");
    ctrlUpperRight.set_name("ctrlUpperRight");
    ctrlLower.set_name("ctrlLower");

    ctrlUpperLeft.activate();
    ctrlUpperLeft.puts("x=10 y=10 w=30 h=5");
    ctrlUpperLeft.deactivate();

    ctrlUpperRight.activate();
    ctrlUpperRight.puts("x=100 y=10 w=30 h=5");
    ctrlUpperRight.deactivate();

    ctrlLower.activate();
    ctrlLower.puts("x=40 y=35 w=60 h=5\n");
    ctrlLower.puts("Three independent viewports on a 140x40 grid.");
    ctrlLower.deactivate();


    ctrlUpperLeft.activate();
    for(int i = 0 ; i < 10 ; i++)
    {
        printf("Upper %d\n",i);
    }
    ctrlUpperLeft.deactivate();

    ctrlUpperRight.activate();
    display_clear();
    
    for(int clrBack = 0 ; clrBack < 0x100 ; clrBack += 0x10)
    {
        int clrB = 0xFF000000UL + (clrBack << 16);
        display_set_color(DISPLAY_COLOR_WHITE, clrB);
        printf("%08X",clrB);
        clrB = 0xFF000000UL + (clrBack << 8);
        display_set_color(DISPLAY_COLOR_WHITE, clrB);
        printf("%08X",clrB);
        clrB = 0xFF000000UL + (clrBack << 0);
        display_set_color(DISPLAY_COLOR_WHITE, clrB);
        printf("%08X",clrB);
        clrB = 0xFF000000UL + (clrBack << 16) + (clrBack << 8) + clrBack;
        display_set_color(DISPLAY_COLOR_WHITE, clrB);
        printf("%08X\n",clrB);
    }
    ctrlUpperRight.deactivate();

    ctrlGlyphs.activate();
    
    display_set_color(DISPLAY_COLOR_WHITE,DISPLAY_COLOR_GREY);
    
    for(int r=0;r<16;r++)
    {
        
        display_cursor_info dc ;
        dc.row = r;
        dc.col = 0;
        dc.visible = 1;
        display_cursor(&dc);
        

        for(int c=0;c<16;c++)
        {
            display_putc((unsigned char)((r<<4)+c));
        }
        
    }
    ctrlGlyphs.deactivate();


    return 0;
}
