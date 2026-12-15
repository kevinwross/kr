// formtest.cpp - a three-line person form on the kr232 text display.
//
// It exercises the v3 guest display API:
//   * display_get_grid / display_get_cursor for geometry and caret queries;
//   * display_clear_cells / display_clear_to_eol to erase fields without printing spaces;
//   * display_read_line(..., prefill) to edit first name, last name and birthday in place.
//
// The three editable lines are the form: first name, last name, birthday. The host line
// editor echoes the prefilled text with the caret after it; Enter accepts a field.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" {
#include <krc/display.h>
}



int main() {
    // Exercise a host grid resize: 100 columns by 40 rows, unlocked so a later
    // caller can request another size. SET_GRID takes rows first, then columns.
    if (display_set_grid(40, 100, 0) != DISPLAY_OK) {
        return 6;
    }
    struct display_cursor_info cursorInfo;
    int display_cursor(const struct display_cursor_info *cursor);
    (void)display_get_cursor(&cursorInfo);
    cursorInfo.row = 10;
    cursorInfo.col = 10;
    cursorInfo.visible = 1;
  
    struct display_grid last_grid;
    (void)display_get_grid(&last_grid);

    while(display_get_key() != 0x0D) 
    { 
        struct display_grid grid;
        (void)display_get_grid(&grid);
        if (grid.rows != last_grid.rows || grid.cols != last_grid.cols) {
            last_grid = grid;
            (void)display_cursor(&cursorInfo);
            display_clear_to_eol();
            printf("Grid size: %d x %d\n", grid.rows, grid.cols); 
        }
        sleep(1); // Sleep for 1 milliseconds to avoid busy-waiting

    }

 
    return 0;
}
