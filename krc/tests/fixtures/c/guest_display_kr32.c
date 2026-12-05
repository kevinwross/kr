/* The common guest display API on kr32, linked against the staged runtime by
   cmake/LinkRuntime.cmake (SYS 60, docs/display-abi.md). The program calls every
   output/cursor/grid/erase wrapper and exits 0 when all answers are the family's
   statuses; the console line is what the executed row asserts. */
#include <krc/display.h>
#include <stdio.h>

static int failures;

static void check(int condition) {
    if (!condition) {
        ++failures;
    }
}

int main(void) {
    struct display_grid grid;
    struct display_cursor_info cursor;
    struct display_cursor_info readback;
    uint32_t foreground = 0;
    uint32_t background = 0;

    check(display_rows() == 30);
    check(display_cols() == 80);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 30);
    check(grid.cols == 80);

    check(display_set_color(0x00112233u, 0x00445566u) == DISPLAY_OK);
    check(display_get_color(&foreground, &background) == DISPLAY_OK);
    check(foreground == 0x00112233u);
    check(background == 0x00445566u);
    check(display_clear() == DISPLAY_OK);

    cursor.row = 2;
    cursor.col = 5;
    cursor.visible = 0;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 2);
    check(readback.col == 5);
    check(readback.visible == 0);

    check(display_putc('X') == DISPLAY_OK);
    check(display_puts(" kr32 display ok") == DISPLAY_OK);

    check(display_set_grid(10, 20, DISPLAY_GRID_LOCKED) == DISPLAY_OK);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 10);
    check(grid.cols == 20);
    check(display_clear_cells(3) == DISPLAY_OK);
    check(display_clear_to_eol() == DISPLAY_OK);
    check(display_set_grid(30, 80, DISPLAY_GRID_FREE) == DISPLAY_OK);

    check(display_puts(" kr32 display ok") == DISPLAY_OK);
    puts("kr32 display ok");
    return failures;
}
