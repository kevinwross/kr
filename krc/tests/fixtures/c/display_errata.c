/*
 * Cross-VM contract checks for the display ABI's C-level edge rules
 * (krcm/docs/display-abi.md §5.2 and §8.1). One source is built for kr32, kr216
 * and kr232, so a status that drifted on one machine fails that machine's row.
 * Returns the number of failed checks, so the executed row asserts exit 0.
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
    char line[16];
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
    poll = display_read_line(line, (int)sizeof line, 0);
    check(poll == DISPLAY_NOT_READY || poll == DISPLAY_END_OF_INPUT);

    /* The in-tree hosts resize freely, so a valid SET_GRID is applied and never -5. */
    check(display_set_grid(30, 80, 0) == DISPLAY_OK);
    check(display_get_grid(&grid) == DISPLAY_OK);
    check(grid.rows == 30 && grid.cols == 80);

    return failures;
}
