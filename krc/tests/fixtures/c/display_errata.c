/*
 * Cross-VM contract checks for the display ABI's C-level and guest-API rules
 * (krcm/docs/display-abi.md §5.2, §6 and §8.1). One source is built for kr32,
 * kr216 and kr232, so a status or behaviour that drifted on one machine fails
 * that machine's row. Returns the number of failed checks, so the executed row
 * asserts exit 0.
 *
 * The #if guards cover only values the 16-bit VM's C type system makes
 * inexpressible: on kr216 `int` is 16 bits, so no code above 0xFFFF, capacity
 * above 0x7FFF or count above 0x7FFF can reach the wrapper at all.
 */
#include <krc/display.h>

static int failures;

static void check(int condition) {
    if (!condition) {
        ++failures;
    }
}

int main(void) {
    struct display_grid grid;
    struct display_cursor_info before;
    struct display_cursor_info after;
    struct display_cursor_info shown;
    char line[16];
    struct display_viewport viewport;
    int row = 0;
    int column = 0;
    int buttons = 0;
    int poll;

    /* NULL rules: a required pointer is DISPLAY_BAD_ARGUMENT before the hypercall. */
    check(display_get_grid(0) == DISPLAY_BAD_ARGUMENT);
    check(display_get_cursor(0) == DISPLAY_BAD_ARGUMENT);
    check(display_read_line(0, (int)sizeof line, 0) == DISPLAY_BAD_ARGUMENT);
    check(display_puts(0) == DISPLAY_BAD_ARGUMENT);
    check(display_cursor(0) == DISPLAY_BAD_ARGUMENT);

    /* Optional output pointers may be NULL and the call still answers its command. */
    check(display_get_color(0, 0) == DISPLAY_OK);
    check(display_get_click(0, 0, 0) == DISPLAY_NOT_READY);

    /* Colour names: the guest header's convenience constants are XRGB8888 values and reach
       the host verbatim; any 32-bit colour is accepted. */
    check(DISPLAY_COLOR_BLACK == 0xFF000000UL);
    check(DISPLAY_COLOR_WHITE == 0xFFFFFFFFUL);
    check(DISPLAY_COLOR_RED == 0xFFFF0000UL);
    check(DISPLAY_COLOR_GREEN == 0xFF00FF00UL);
    check(DISPLAY_COLOR_BLUE == 0xFF0000FFUL);
    check(DISPLAY_COLOR_YELLOW == 0xFFFFFF00UL);
    check(DISPLAY_COLOR_CYAN == 0xFF00FFFFUL);
    check(DISPLAY_COLOR_MAGENTA == 0xFFFF00FFUL);
    check(DISPLAY_COLOR_GREY == 0xFF808080UL);
    check(DISPLAY_COLOR_GRAY == DISPLAY_COLOR_GREY);
    check(DISPLAY_COLOR_LIGHT_GREY == 0xFFC0C0C0UL);
    check(DISPLAY_COLOR_DARK_GREY == 0xFF404040UL);
    check(DISPLAY_COLOR_ORANGE == 0xFFFFA500UL);
    check(DISPLAY_COLOR_PURPLE == 0xFF800080UL);
    check(display_set_color(DISPLAY_COLOR_RED, DISPLAY_COLOR_BLUE) == DISPLAY_OK);
    {
        uint32_t foreground_out = 0;
        uint32_t background_out = 0;
        check(display_get_color(&foreground_out, &background_out) == DISPLAY_OK);
        check(foreground_out == DISPLAY_COLOR_RED);
        check(background_out == DISPLAY_COLOR_BLUE);
    }
    check(display_set_color(0xFFFFFFFFUL, 0xFF000000UL) == DISPLAY_OK);

    /* CURSOR: the wrapper maps any non-zero visibility to 1, and GET_CURSOR reads the
       stored flag back, on every machine. */
    shown.row = 0;
    shown.col = 0;
    shown.visible = 7;
    check(display_cursor(&shown) == DISPLAY_OK);
    check(display_get_cursor(&shown) == DISPLAY_OK);
    check(shown.visible == 1);
    shown.visible = 0;
    check(display_cursor(&shown) == DISPLAY_OK);
    check(display_get_cursor(&shown) == DISPLAY_OK);
    check(shown.visible == 0);

    /* PUT_CHAR: an out-of-range code is -1 on every machine and does not move the cursor. */
    check(display_get_cursor(&before) == DISPLAY_OK);
    check(display_putc(-1) == DISPLAY_BAD_ARGUMENT);
#if !defined(__kr216__)
    check(display_putc(0x10041) == DISPLAY_BAD_ARGUMENT);
#endif
    check(display_get_cursor(&after) == DISPLAY_OK);
    check(before.row == after.row && before.col == after.col);
    check(display_putc('A') == DISPLAY_OK);

    /* CLEAR_CELLS: a negative count is -1; a count larger than the row clips and succeeds. */
    check(display_clear_cells(-1) == DISPLAY_BAD_ARGUMENT);
    check(display_clear_cells(0x7FFF) == DISPLAY_OK);
#if !defined(__kr216__)
    check(display_clear_cells(0x10000) == DISPLAY_OK);
#endif

    /* READ_LINE: a capacity outside 1..0xFFFF is -1 and arms nothing; the next valid poll is
       not ready, or end of input on a host that closed its source (kr232's headless default). */
    check(display_read_line(line, 0, 0) == DISPLAY_BAD_ARGUMENT);
#if !defined(__kr216__)
    check(display_read_line(line, 0x10000, 0) == DISPLAY_BAD_ARGUMENT);
#endif
    /* READ_LINE_PREFILL: a seed that fills the buffer or carries a non-printable byte is
       rejected without arming. A host with a closed source reports end-of-input first, so
       both answers are the family contract here; the valid poll below is the arming proof. */
    poll = display_read_line(line, 3, "abc");
    check(poll == DISPLAY_BAD_ARGUMENT || poll == DISPLAY_END_OF_INPUT);
    poll = display_read_line(line, 4, "a\x01");
    check(poll == DISPLAY_BAD_ARGUMENT || poll == DISPLAY_END_OF_INPUT);
    poll = display_read_line(line, (int)sizeof line, 0);
    check(poll == DISPLAY_NOT_READY || poll == DISPLAY_END_OF_INPUT);

    /* The grid: a valid SET_GRID is applied on every in-tree host (they resize freely, so a
       valid request is never GRID_FIXED), INFO reads the new geometry back, and the lock
       request is accepted. */
    check(display_set_grid(30, 80, 0) == DISPLAY_OK);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 30 && grid.cols == 80);
    check(display_set_grid(20, 40, 1) == DISPLAY_OK);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 20 && grid.cols == 40);
    check(display_set_grid(30, 80, 0) == DISPLAY_OK);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 30 && grid.cols == 80);

    /* Viewport: all wrappers compile and round-trip on every target; NULL and invalid
       rectangles are rejected without moving the default full-grid rectangle. */
    check(display_get_viewport(0) == DISPLAY_BAD_ARGUMENT);
    check(display_get_viewport(&viewport) == DISPLAY_OK);
    check(viewport.row == 0 && viewport.col == 0 &&
          viewport.rows == 30 && viewport.cols == 80);
    check(display_set_viewport(0, 0, 0, 1) == DISPLAY_BAD_ARGUMENT);
    check(display_set_viewport(1, 2, 5, 6) == DISPLAY_OK);
    check(display_get_viewport(&viewport) == DISPLAY_OK);
    check(viewport.row == 1 && viewport.col == 2 &&
          viewport.rows == 5 && viewport.cols == 6);
    /* Cursor coordinates are relative to the viewport surface. */
    {
        struct display_cursor_info relative;
        relative.row = 0;
        relative.col = 0;
        relative.visible = 1;
        check(display_cursor(&relative) == DISPLAY_OK);
        check(display_putc('V') == DISPLAY_OK);
        check(display_get_cursor(&relative) == DISPLAY_OK);
        check(relative.row == 0 && relative.col == 1);
        relative.row = 1;
        relative.col = 1;
        check(display_cursor(&relative) == DISPLAY_OK);
        check(display_set_viewport(2, 3, 5, 6) == DISPLAY_OK);
        check(display_get_cursor(&relative) == DISPLAY_OK);
        check(relative.row == 1 && relative.col == 1);
        relative.row = 5;
        check(display_cursor(&relative) == DISPLAY_BAD_ARGUMENT);
        check(display_get_cursor(&relative) == DISPLAY_OK);
        check(relative.row == 1 && relative.col == 1);
    }
    check(display_set_viewport(26, 0, 5, 1) == DISPLAY_BAD_ARGUMENT);
    check(display_reset_viewport() == DISPLAY_OK);
    check(display_get_viewport(&viewport) == DISPLAY_OK);
    check(viewport.row == 0 && viewport.col == 0 &&
          viewport.rows == 30 && viewport.cols == 80);

    /* Range colour: the wrappers take an absolute viewport rectangle and a 32-bit colour
       on every target (kr216 splits the colour into low/high words). A NULL rectangle is
       bad argument; zero rows or cols and rectangles outside the grid succeed. The
       parity matrix asserts the changed cells and that the active viewport is ignored. */
    {
        struct display_viewport range;
        range.row = 0;
        range.col = 0;
        range.rows = 2;
        range.cols = 2;
        check(display_change_color_bg(0, DISPLAY_COLOR_GREEN) == DISPLAY_BAD_ARGUMENT);
        check(display_change_color_fg(0, DISPLAY_COLOR_YELLOW) == DISPLAY_BAD_ARGUMENT);
        check(display_change_color_bg(&range, DISPLAY_COLOR_GREEN) == DISPLAY_OK);
        check(display_change_color_fg(&range, DISPLAY_COLOR_YELLOW) == DISPLAY_OK);
        range.rows = 0;
        check(display_change_color_bg(&range, 0x11223344UL) == DISPLAY_OK);
        range.rows = 4;
        range.cols = 0;
        check(display_change_color_fg(&range, 0x55667788UL) == DISPLAY_OK);
        check(display_set_viewport(1, 2, 5, 6) == DISPLAY_OK);
        range.row = 4;
        range.col = 5;
        range.rows = 100;
        range.cols = 100;
        check(display_change_color_bg(&range, DISPLAY_COLOR_PURPLE) == DISPLAY_OK);
        check(display_change_color_fg(&range, DISPLAY_COLOR_CYAN) == DISPLAY_OK);
        range.row = 100;
        range.col = 100;
        range.rows = 2;
        range.cols = 2;
        check(display_change_color_bg(&range, DISPLAY_COLOR_BLUE) == DISPLAY_OK);
        check(display_reset_viewport() == DISPLAY_OK);
    }

    return failures;
}
