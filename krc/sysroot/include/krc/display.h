#ifndef KRC_DISPLAY_H
#define KRC_DISPLAY_H

/*
 * The common guest text-display API (docs/display-abi.md in the KRCompiler tree).
 *
 * A VM that provides the display family implements these wrappers over its own hypercall: the
 * argument-block layout and the hypercall number are the VM's, the command set and statuses
 * are common. The host owns the screen; a program never reads cells back. Guest strings are
 * 8-bit ASCII today and cell codes are 16-bit. Colours are XRGB8888 and the high byte is not
 * interpreted.
 *
 * A negative result is a status (READ_LINE and GET_KEY also return a non-negative result):
 *
 *   DISPLAY_BAD_ARGUMENT     -1  a bad guest pointer, length or argument
 *   DISPLAY_NOT_READY        -2  no key/click is queued, or a line is still being typed
 *   DISPLAY_UNKNOWN_COMMAND  -3  the VM does not know the command
 *   DISPLAY_END_OF_INPUT     -4  READ_LINE/GET_KEY only: the host closed its input source
 *   DISPLAY_GRID_FIXED       -5  SET_GRID refused because the host grid policy is fixed
 *
 * A VM without the display leaves the hypercall reserved, so a program that cares calls
 * display_rows()/display_cols() first and treats a negative answer as "no display".
 */

#include <stdint.h>

#define DISPLAY_ABI_VERSION 7

#define DISPLAY_CMD_INFO 0
#define DISPLAY_CMD_CLEAR 1
#define DISPLAY_CMD_SET_COLOR 2
#define DISPLAY_CMD_GET_COLOR 3
#define DISPLAY_CMD_PUT_CHAR 4
#define DISPLAY_CMD_PUT_STRING 5
#define DISPLAY_CMD_CURSOR 6
#define DISPLAY_CMD_READ_LINE 7
#define DISPLAY_CMD_GET_KEY 8
#define DISPLAY_CMD_GET_CLICK 9
#define DISPLAY_CMD_SET_GRID 10
#define DISPLAY_CMD_CLEAR_CELLS 11
#define DISPLAY_CMD_CLEAR_TO_EOL 12
#define DISPLAY_CMD_GET_CURSOR 13
#define DISPLAY_CMD_READ_LINE_PREFILL 14
#define DISPLAY_CMD_SET_VIEWPORT 15
#define DISPLAY_CMD_GET_VIEWPORT 16
#define DISPLAY_CMD_RESET_VIEWPORT 17
#define DISPLAY_CMD_CHANGE_COLOR_BG 18
#define DISPLAY_CMD_CHANGE_COLOR_FG 19

#define DISPLAY_OK 0
#define DISPLAY_BAD_ARGUMENT (-1)
#define DISPLAY_NOT_READY (-2)
#define DISPLAY_UNKNOWN_COMMAND (-3)
#define DISPLAY_END_OF_INPUT (-4)
#define DISPLAY_GRID_FIXED (-5)

/* Geometry policy for display_set_grid(). */
#define DISPLAY_GRID_FREE 0
#define DISPLAY_GRID_LOCKED 1

/* Key codes. Printable keys carry their ASCII code; the extended keys sit above it. */
#define DISPLAY_KEY_BACKSPACE 8
#define DISPLAY_KEY_TAB 9
#define DISPLAY_KEY_ENTER 13
#define DISPLAY_KEY_ESCAPE 27
#define DISPLAY_KEY_LEFT 0x0102
#define DISPLAY_KEY_RIGHT 0x0103

/* Clicks report a button mask; the wheel is not part of the ABI. */
#define DISPLAY_BUTTON_LEFT 1
#define DISPLAY_BUTTON_RIGHT 2
#define DISPLAY_BUTTON_MIDDLE 4

/* Convenience names for common XRGB8888 colours. The high byte is stored and returned
   verbatim but is not interpreted (no alpha), and these are only names: any 32-bit value
   is a valid colour. */
#define DISPLAY_COLOR_BLACK 0xFF000000UL
#define DISPLAY_COLOR_WHITE 0xFFFFFFFFUL
#define DISPLAY_COLOR_RED 0xFFFF0000UL
#define DISPLAY_COLOR_GREEN 0xFF00FF00UL
#define DISPLAY_COLOR_BLUE 0xFF0000FFUL
#define DISPLAY_COLOR_YELLOW 0xFFFFFF00UL
#define DISPLAY_COLOR_CYAN 0xFF00FFFFUL
#define DISPLAY_COLOR_MAGENTA 0xFFFF00FFUL
#define DISPLAY_COLOR_GREY 0xFF808080UL
#define DISPLAY_COLOR_GRAY DISPLAY_COLOR_GREY
#define DISPLAY_COLOR_LIGHT_GREY 0xFFC0C0C0UL
#define DISPLAY_COLOR_DARK_GREY 0xFF404040UL
#define DISPLAY_COLOR_ORANGE 0xFFFFA500UL
#define DISPLAY_COLOR_PURPLE 0xFF800080UL

struct display_grid {
    uint16_t rows;
    uint16_t cols;
};

struct display_cursor_info {
    uint16_t row;
    uint16_t col;
    uint16_t visible;   /* 0 hidden, 1 visible */
};

/* Absolute text-output rectangle in screen cells. The default is the full grid. Output,
   erasing, wrapping, scrolling, cursor movement and the line editor stay inside it; cells
   outside are untouched. Cursor CURSOR/GET_CURSOR coordinates are relative to this
   rectangle's top-left. */
struct display_viewport {
    uint16_t row;
    uint16_t col;
    uint16_t rows;
    uint16_t cols;
};

/* Fills the active viewport with the current colours, cancels an active line editor, and
   homes the cursor to the viewport's top-left (CURSOR/GET_CURSOR 0,0). Input queues and
   cursor visibility are unchanged; cells outside the viewport are untouched. */
int display_clear(void);

/* The screen geometry from INFO, or a negative status when the VM has no display. */
int display_rows(void);
int display_cols(void);

/* One INFO sample, so rows and cols are consistent. NULL is DISPLAY_BAD_ARGUMENT. */
int display_get_grid(struct display_grid *grid);

/* Requests a grid. locked != 0 fixes it until changed. The host may refuse with
   DISPLAY_GRID_FIXED; the actual result is read back with display_get_grid(). */
int display_set_grid(uint16_t rows, uint16_t cols, int locked);

/* Sets the absolute viewport rectangle. It must be non-empty and wholly inside the grid;
   otherwise DISPLAY_BAD_ARGUMENT and nothing changes. Re-applying the same rectangle is a
   no-op; changing the rectangle cancels an active line editor and keeps the cursor at the same
   viewport-relative row/column (moving it with the rectangle), clamping to the new extents. */
int display_set_viewport(uint16_t row, uint16_t col, uint16_t rows, uint16_t cols);

/* Reads the active viewport. NULL is DISPLAY_BAD_ARGUMENT. */
int display_get_viewport(struct display_viewport *viewport);

/* Restores the full-grid viewport without clearing cells. The cursor keeps its
   viewport-relative row/column. */
int display_reset_viewport(void);

/* The colours used for new text. The high byte is stored but not interpreted. */
int display_set_color(uint32_t foreground, uint32_t background);
int display_get_color(uint32_t *foreground, uint32_t *background);

/* Recolours every cell in the absolute grid rectangle range->row, range->col, range->rows,
   range->cols. The active viewport is ignored entirely: coordinates are absolute 0-based
   screen cells, and only the full grid clips the rectangle (parts outside it are ignored
   and the call still succeeds). A zero rows or cols, or a rectangle wholly outside the
   grid, is a success no-op. All cells in the clipped rectangle change, including blanks;
   cell codes and the other colour are preserved. display_change_color_bg changes only the
   background, display_change_color_fg only the foreground. Neither moves the cursor,
   cancels the line editor, clears cells or touches the input queues, the viewport or the
   current colours. A NULL range is DISPLAY_BAD_ARGUMENT. All four fields are 16-bit
   quantities in every binding; the colour is XRGB8888 stored verbatim. */
int display_change_color_bg(const struct display_viewport *range, uint32_t color);
int display_change_color_fg(const struct display_viewport *range, uint32_t color);

/* Writes text at the cursor, wrapping and scrolling inside the active viewport. 0x08, 0x09,
   0x0A and 0x0D act as backspace, tab, newline and carriage return, not as cells. Tab stops
   and column zero are relative to the viewport's left edge. */
int display_putc(int code);
int display_puts(const char *text);

/* Moves the cursor to row, col relative to the active viewport's top-left and shows or hides
   it; visible is 0 or 1. row must be below viewport.rows and col below viewport.cols. An
   out-of-range position is DISPLAY_BAD_ARGUMENT and changes nothing. The struct form is the
   only setter; a NULL pointer is DISPLAY_BAD_ARGUMENT. */
int display_cursor(const struct display_cursor_info *cursor);

/* Reads the current cursor row and column relative to the active viewport's top-left, and
   visibility. NULL is DISPLAY_BAD_ARGUMENT. */
int display_get_cursor(struct display_cursor_info *cursor);

/* Erases up to count cells starting at the cursor, in the current row only. A blank is
   code 0 with the current foreground/background. The cursor does not move; no wrap or
   scroll. A count past the viewport row end clips at its last cell. count 0 is a no-op and a
   negative count is DISPLAY_BAD_ARGUMENT. */
int display_clear_cells(int count);

/* Erases from the cursor through the last column of the active viewport row. The cursor does
   not move. At the viewport's last column this clears that one cell. */
int display_clear_to_eol(void);

/* Host line editing. The first call returns DISPLAY_NOT_READY and arms the editor; the host
   echoes typing at the cursor. prefill is NULL for an empty line, or a NUL-terminated
   printable-ASCII string that seeds the editor with the caret after its last character.
   The prefill is read only when the editor is armed. It must fit both capacity-1 bytes and
   the columns left in the active viewport row; otherwise the call returns DISPLAY_BAD_ARGUMENT
   without arming. When Enter completes the line the next call copies it to buffer (without a
   terminator), NUL-terminates it when capacity leaves room, and returns the length. Escape
   cancels the line, so the next call arms a new one and returns DISPLAY_NOT_READY again. On
   cancel/failure the output buffer is untouched. Once the host closes its input source,
   subsequent calls answer DISPLAY_END_OF_INPUT; a partial draft left at the close is
   delivered first as a final line. */
int display_read_line(char *buffer, int capacity, const char *prefill);

/* Polled input: a key code, or DISPLAY_NOT_READY when nothing is queued. After the host
   closes its input source it answers DISPLAY_END_OF_INPUT once the queue is drained. */
int display_get_key(void);

/* Polled mouse input: row/col are cell coordinates and buttons is the mask above. Returns
   DISPLAY_OK with the outputs written, or DISPLAY_NOT_READY when nothing is queued. */
int display_get_click(int *row, int *col, int *buttons);

#endif
