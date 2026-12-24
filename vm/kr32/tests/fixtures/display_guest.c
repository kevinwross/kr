/* The common display API on kr32 (docs/display-abi.md, SYS 60): output, colours,
   cursor, grid, erase, and the statuses a bad argument must produce. The guest
   checks each answer and returns the number of failed checks; the host row also
   reads the screen through --dump display, which is why the final state writes a
   known line.

   Built and linked by the kr32 test image tool, which carries display.kro and
   display_call.s beside libkrcrt, exactly as a guest program links them. */
#include <krc/display.h>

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

    /* Capability probe: the header's ABI and the geometry. */
    check(display_rows() == 30);
    check(display_cols() == 80);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 30);
    check(grid.cols == 80);

    /* Colours round-trip verbatim, and CLEAR paints them. */
    check(display_set_color(0x00112233u, 0x00445566u) == DISPLAY_OK);
    check(display_get_color(&foreground, &background) == DISPLAY_OK);
    check(foreground == 0x00112233u);
    check(background == 0x00445566u);
    check(display_clear() == DISPLAY_OK);

    /* Cursor set and query. */
    cursor.row = 2;
    cursor.col = 5;
    cursor.visible = 0;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 2 && readback.col == 5 && readback.visible == 0);

    /* Text output: one character, then a string. */
    cursor.row = 0;
    cursor.col = 0;
    cursor.visible = 1;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_putc('H') == DISPLAY_OK);
    check(display_puts("ello, display!") == DISPLAY_OK);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 0 && readback.col == 15);

    /* Grid request and lock; cursor and erase commands work on the new grid. */
    check(display_set_grid(10, 20, DISPLAY_GRID_LOCKED) == DISPLAY_OK);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 10 && grid.cols == 20);
    cursor.row = 1;
    cursor.col = 2;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_clear_cells(3) == DISPLAY_OK);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 1 && readback.col == 2);
    cursor.row = 1;
    cursor.col = 18;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_clear_to_eol() == DISPLAY_OK);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 1 && readback.col == 18);

    /* Back to the family geometry and a known final line for the transcript. */
    check(display_set_grid(30, 80, DISPLAY_GRID_FREE) == DISPLAY_OK);
    {
        struct display_viewport viewport;
        struct display_viewport range;
        /* Range colour wrappers: an absolute grid rectangle that ignores the active
           viewport and is clipped only to the grid; NULL is bad argument and zero rows or
           columns, or outside ranges, succeed. The final CLEAR below restores the known
           transcript screen. */
        check(display_set_viewport(1, 2, 5, 6) == DISPLAY_OK);
        range.row = 0;
        range.col = 0;
        range.rows = 4;
        range.cols = 4;
        check(display_change_color_bg(0, DISPLAY_COLOR_RED) == DISPLAY_BAD_ARGUMENT);
        check(display_change_color_fg(0, DISPLAY_COLOR_CYAN) == DISPLAY_BAD_ARGUMENT);
        check(display_change_color_bg(&range, DISPLAY_COLOR_RED) == DISPLAY_OK);
        check(display_change_color_fg(&range, DISPLAY_COLOR_CYAN) == DISPLAY_OK);
        range.rows = 0;
        check(display_change_color_bg(&range, DISPLAY_COLOR_BLUE) == DISPLAY_OK);
        range.rows = 4;
        range.cols = 0;
        check(display_change_color_fg(&range, DISPLAY_COLOR_GREEN) == DISPLAY_OK);
        range.row = 10;
        range.col = 10;
        range.rows = 4;
        range.cols = 4;
        check(display_change_color_bg(&range, DISPLAY_COLOR_ORANGE) == DISPLAY_OK);
        check(display_reset_viewport() == DISPLAY_OK);
        check(display_get_viewport(&viewport) == DISPLAY_OK);
        check(viewport.row == 0 && viewport.col == 0 &&
              viewport.rows == 30 && viewport.cols == 80);
    }
    check(display_set_color(0xFFFFFFFFu, 0xFF000000u) == DISPLAY_OK);
    cursor.row = 0;
    cursor.col = 0;
    cursor.visible = 0;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_clear() == DISPLAY_OK);
    check(display_puts("kr32 display ok") == DISPLAY_OK);
    cursor.row = 1;
    cursor.col = 0;
    check(display_cursor(&cursor) == DISPLAY_OK);
    check(display_puts("colors 00112233 00445566") == DISPLAY_OK);

    /* GET_CLICK reports an empty queue, not an error, while input is open. */
    {
        int row = -1;
        int col = -1;
        int buttons = -1;
        check(display_get_click(&row, &col, &buttons) == DISPLAY_NOT_READY);
    }

    /* Bad arguments are statuses, and the screen is left unchanged. */
    {
        struct display_viewport viewport;
        check(display_get_viewport(0) == DISPLAY_BAD_ARGUMENT);
        check(display_get_viewport(&viewport) == DISPLAY_OK);
        check(viewport.row == 0 && viewport.col == 0 &&
              viewport.rows == 30 && viewport.cols == 80);
        check(display_set_viewport(1, 2, 5, 6) == DISPLAY_OK);
        check(display_get_viewport(&viewport) == DISPLAY_OK);
        check(viewport.row == 1 && viewport.col == 2 &&
              viewport.rows == 5 && viewport.cols == 6);
        check(display_set_viewport(0, 0, 0, 1) == DISPLAY_BAD_ARGUMENT);
        check(display_reset_viewport() == DISPLAY_OK);
        check(display_get_viewport(&viewport) == DISPLAY_OK);
        check(viewport.row == 0 && viewport.col == 0 &&
              viewport.rows == 30 && viewport.cols == 80);
    }
    check(display_get_grid(0) == DISPLAY_BAD_ARGUMENT);
    check(display_get_color(0, 0) == DISPLAY_OK);
    check(display_set_grid(0, 0, 0) == DISPLAY_BAD_ARGUMENT);
    check(display_clear_cells(-1) == DISPLAY_BAD_ARGUMENT);
    check(display_puts(0) == DISPLAY_BAD_ARGUMENT);
    check(display_read_line(0, 0, 0) == DISPLAY_BAD_ARGUMENT);
    cursor.row = 30;
    cursor.col = 0;
    check(display_cursor(&cursor) == DISPLAY_BAD_ARGUMENT);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 1);

    return failures;
}
