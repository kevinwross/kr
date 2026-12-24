/*
 * Guest evidence for the SYS 5 text display: every runtime wrapper is called and the statuses
 * are checked against kr216-display.md. The program prints "display ok" and returns 42 when the
 * host answers as documented. Screen contents are host state the guest cannot read, so the
 * cells themselves are asserted by the host's display_test; this row proves the guest-side
 * marshalling, the wrapper ABI and the emulator's SYS 5 dispatch end to end.
 */

#include <stdio.h>

#include <krc/display.h>

/* The raw hypercall, so the ABI statuses are exercised without a wrapper in between. */
extern int __krc_display(int command, const void *block, unsigned int length);

struct display_info_words {
    unsigned int abi_version;
    unsigned int rows;
    unsigned int cols;
    unsigned int reserved;
};

struct display_cursor_words {
    unsigned int row;
    unsigned int column;
    unsigned int visible;
};

int main(void) {
    struct display_info_words info;
    uint32_t foreground = 0;
    uint32_t background = 0;
    char line[8];
    int row = 0;
    int column = 0;
    int buttons = 0;

    if (display_clear() != DISPLAY_OK) return 1;
    if (display_rows() != 30) return 2;
    if (display_cols() != 80) return 3;

    if (__krc_display(DISPLAY_CMD_INFO, &info, (unsigned int)sizeof info) !=
        DISPLAY_OK) {
        return 4;
    }
    if (info.abi_version != DISPLAY_ABI_VERSION || info.rows != 30 || info.cols != 80 ||
        info.reserved != 0) {
        return 5;
    }

    if (display_set_color(0x11223344UL, 0x55667788UL) != DISPLAY_OK) return 6;
    if (display_get_color(&foreground, &background) != DISPLAY_OK) return 7;
    if (foreground != 0x11223344UL || background != 0x55667788UL) return 8;

    if (display_putc('A') != DISPLAY_OK) return 9;
    if (display_puts("hello") != DISPLAY_OK) return 10;
    if (display_cursor(&(struct display_cursor_info){1, 2, 1}) != DISPLAY_OK) return 11;

    /* Out-of-range cursor arguments are rejected, not clamped or trapped. */
    if (display_cursor(&(struct display_cursor_info){30, 0, 1}) != DISPLAY_BAD_ARGUMENT) return 12;
    if (display_cursor(&(struct display_cursor_info){0, 80, 1}) != DISPLAY_BAD_ARGUMENT) return 13;
    {
        struct display_cursor_info current;
        if (display_get_cursor(&current) != DISPLAY_OK) return 14;
        if (current.row != 1 || current.col != 2 || current.visible != 1) return 15;
    }
    {
        struct display_grid grid;
        if (display_get_grid(&grid) != DISPLAY_OK) return 16;
        if (grid.rows != 30 || grid.cols != 80) return 17;
        if (display_clear_cells(2) != DISPLAY_OK) return 18;
        if (display_clear_to_eol() != DISPLAY_OK) return 19;
        if (display_set_grid(20, 40, 1) != DISPLAY_OK) return 20;
        if (display_get_grid(&grid) != DISPLAY_OK) return 21;
        if (grid.rows != 20 || grid.cols != 40) return 22;
        if (display_set_grid(30, 80, 0) != DISPLAY_OK) return 23;
    }
    {
        struct display_cursor_words cursor;
        cursor.row = 0;
        cursor.column = 0;
        cursor.visible = 2;
        if (__krc_display(DISPLAY_CMD_CURSOR, &cursor, (unsigned int)sizeof cursor) !=
            DISPLAY_BAD_ARGUMENT) {
            return 14;
        }
    }

    /* Polled input is empty on this run; the host line editor is armed by the first call. */
    if (display_get_key() != DISPLAY_NOT_READY) return 15;
    if (display_get_click(&row, &column, &buttons) != DISPLAY_NOT_READY) return 16;
    if (display_read_line(line, (int)sizeof line, 0) != DISPLAY_NOT_READY) return 17;
    if (display_read_line(line, 0, 0) != DISPLAY_BAD_ARGUMENT) return 18;

    /* Unknown commands and bad blocks are statuses, not traps. */
    if (__krc_display(20, 0, 0) != DISPLAY_UNKNOWN_COMMAND) return 24;
    if (__krc_display(DISPLAY_CMD_INFO, 0, 8) != DISPLAY_BAD_ARGUMENT) return 20;
    if (__krc_display(DISPLAY_CMD_INFO, &info, 6) != DISPLAY_BAD_ARGUMENT) return 21;

    {
        struct display_viewport viewport;
        if (display_get_viewport(&viewport) != DISPLAY_OK) return 25;
        if (viewport.row != 0 || viewport.col != 0 ||
            viewport.rows != 30 || viewport.cols != 80) return 26;
        if (display_set_viewport(1, 2, 4, 8) != DISPLAY_OK) return 27;
        if (display_get_viewport(&viewport) != DISPLAY_OK) return 28;
        if (viewport.row != 1 || viewport.col != 2 ||
            viewport.rows != 4 || viewport.cols != 8) return 29;
        if (display_set_viewport(0, 0, 0, 1) != DISPLAY_BAD_ARGUMENT) return 30;
        if (display_reset_viewport() != DISPLAY_OK) return 31;
    }

    /* Range colour: the 12-byte kr216 block splits the 32-bit colour into low/high words.
       The rectangle is absolute and ignores the active viewport. */
    {
        struct display_viewport range;
        range.row = 0;
        range.col = 0;
        range.rows = 2;
        range.cols = 2;
        if (display_change_color_bg(0, 0x89ABCDEFUL) != DISPLAY_BAD_ARGUMENT) return 32;
        if (display_change_color_fg(0, 0x76543210UL) != DISPLAY_BAD_ARGUMENT) return 39;
        if (display_change_color_bg(&range, 0x89ABCDEFUL) != DISPLAY_OK) return 32;
        if (display_change_color_fg(&range, 0x76543210UL) != DISPLAY_OK) return 33;
        range.rows = 0;
        if (display_change_color_bg(&range, DISPLAY_COLOR_RED) != DISPLAY_OK) return 34;
        if (display_set_viewport(1, 2, 4, 8) != DISPLAY_OK) return 35;
        range.row = 10;
        range.col = 10;
        range.rows = 2;
        range.cols = 2;
        if (display_change_color_bg(&range, DISPLAY_COLOR_BLUE) != DISPLAY_OK) return 36;
        range.row = 0;
        range.col = 0;
        if (display_change_color_fg(&range, DISPLAY_COLOR_GREEN) != DISPLAY_OK) return 37;
        if (display_reset_viewport() != DISPLAY_OK) return 38;
    }

    if (display_clear() != DISPLAY_OK) return 22;

    puts("display ok");
    return 42;
}
