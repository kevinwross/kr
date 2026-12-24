/*
 * The C side of <krc/display.h>: thin wrappers over the SYS 5 hypercall (docs/display-abi.md).
 * Each wrapper builds the 16-bit little-endian argument block the call documents and returns
 * the result the host leaves in R2. Nothing here is buffered: the host owns the screen and
 * the input queues.
 *
 * The blocks are fixed-size records of 16-bit fields; a pointer field is the 16-bit guest
 * address of the data, not a host pointer. The host validates every block and inner pointer
 * against guest RAM and answers DISPLAY_BAD_ARGUMENT instead of faulting.
 */

#include <krc/display.h>

/* The assembly trampoline in targets/kr216/runtime/syscalls.s. */
extern int __krc_display(int command, const void *block, unsigned int length);

struct display_info_block {
    uint16_t abi_version;
    uint16_t rows;
    uint16_t cols;
    uint16_t reserved;
};

struct display_color_block {
    uint16_t foreground_low;
    uint16_t foreground_high;
    uint16_t background_low;
    uint16_t background_high;
};

struct display_char_block {
    uint16_t code;
};

struct display_string_block {
    const char *address;
    uint16_t length;
};

struct display_cursor_block {
    uint16_t row;
    uint16_t column;
    uint16_t visible;
};

struct display_grid_block {
    uint16_t rows;
    uint16_t cols;
};

struct display_set_grid_block {
    uint16_t rows;
    uint16_t cols;
    uint16_t locked;
};

struct display_viewport_block {
    uint16_t row;
    uint16_t column;
    uint16_t rows;
    uint16_t cols;
};

struct display_range_color_block {
    uint16_t row;
    uint16_t column;
    uint16_t rows;
    uint16_t cols;
    uint16_t color_low;
    uint16_t color_high;
};

struct display_cells_block {
    uint16_t count;
};

struct display_line_block {
    char *buffer;
    uint16_t capacity;
};

struct display_line_prefill_block {
    char *buffer;
    uint16_t capacity;
    const char *prefill;
};

struct display_click_block {
    uint16_t row;
    uint16_t column;
    uint16_t buttons;
};

static int display_info(struct display_info_block *info) {
    return __krc_display(DISPLAY_CMD_INFO, info, sizeof *info);
}

int display_clear(void) {
    return __krc_display(DISPLAY_CMD_CLEAR, 0, 0);
}

int display_rows(void) {
    struct display_info_block info;
    const int status = display_info(&info);
    if (status != DISPLAY_OK) {
        return status;
    }
    return (int)info.rows;
}

int display_cols(void) {
    struct display_info_block info;
    const int status = display_info(&info);
    if (status != DISPLAY_OK) {
        return status;
    }
    return (int)info.cols;
}

int display_get_grid(struct display_grid *grid) {
    struct display_info_block info;
    int status;
    if (grid == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    status = display_info(&info);
    if (status != DISPLAY_OK) {
        return status;
    }
    grid->rows = info.rows;
    grid->cols = info.cols;
    return DISPLAY_OK;
}

int display_set_grid(uint16_t rows, uint16_t cols, int locked) {
    struct display_set_grid_block block;
    block.rows = rows;
    block.cols = cols;
    block.locked = (uint16_t)(locked != 0);
    return __krc_display(DISPLAY_CMD_SET_GRID, &block, sizeof block);
}

int display_set_viewport(uint16_t row, uint16_t col, uint16_t rows, uint16_t cols) {
    struct display_viewport_block block;
    block.row = row;
    block.column = col;
    block.rows = rows;
    block.cols = cols;
    return __krc_display(DISPLAY_CMD_SET_VIEWPORT, &block, sizeof block);
}

int display_get_viewport(struct display_viewport *viewport) {
    struct display_viewport_block block;
    int status;
    if (viewport == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    status = __krc_display(DISPLAY_CMD_GET_VIEWPORT, &block, sizeof block);
    if (status != DISPLAY_OK) {
        return status;
    }
    viewport->row = block.row;
    viewport->col = block.column;
    viewport->rows = block.rows;
    viewport->cols = block.cols;
    return DISPLAY_OK;
}

int display_reset_viewport(void) {
    return __krc_display(DISPLAY_CMD_RESET_VIEWPORT, 0, 0);
}

int display_set_color(uint32_t foreground, uint32_t background) {
    struct display_color_block block;
    block.foreground_low = (uint16_t)(foreground & 0xFFFFu);
    block.foreground_high = (uint16_t)(foreground >> 16);
    block.background_low = (uint16_t)(background & 0xFFFFu);
    block.background_high = (uint16_t)(background >> 16);
    return __krc_display(DISPLAY_CMD_SET_COLOR, &block, sizeof block);
}

int display_get_color(uint32_t *foreground, uint32_t *background) {
    struct display_color_block block;
    const int status = __krc_display(DISPLAY_CMD_GET_COLOR, &block, sizeof block);
    if (status != DISPLAY_OK) {
        return status;
    }
    if (foreground != 0) {
        *foreground = (uint32_t)block.foreground_low |
                      ((uint32_t)block.foreground_high << 16);
    }
    if (background != 0) {
        *background = (uint32_t)block.background_low |
                      ((uint32_t)block.background_high << 16);
    }
    return DISPLAY_OK;
}

int display_change_color_bg(const struct display_viewport *range, uint32_t color) {
    struct display_range_color_block block;
    if (range == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.row = range->row;
    block.column = range->col;
    block.rows = range->rows;
    block.cols = range->cols;
    block.color_low = (uint16_t)(color & 0xFFFFu);
    block.color_high = (uint16_t)(color >> 16);
    return __krc_display(DISPLAY_CMD_CHANGE_COLOR_BG, &block, sizeof block);
}

int display_change_color_fg(const struct display_viewport *range, uint32_t color) {
    struct display_range_color_block block;
    if (range == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.row = range->row;
    block.column = range->col;
    block.rows = range->rows;
    block.cols = range->cols;
    block.color_low = (uint16_t)(color & 0xFFFFu);
    block.color_high = (uint16_t)(color >> 16);
    return __krc_display(DISPLAY_CMD_CHANGE_COLOR_FG, &block, sizeof block);
}

int display_putc(int code) {
    struct display_char_block block;
    /* kr216's int is 16 bits, so every positive value is already a valid 16-bit cell
       code; only a negative value is out of range here. The 32-bit bindings reject
       values above 0xFFFF. */
    if (code < 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.code = (uint16_t)code;
    return __krc_display(DISPLAY_CMD_PUT_CHAR, &block, sizeof block);
}

int display_puts(const char *text) {
    struct display_string_block block;
    uint16_t length = 0;
    if (text == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    while (text[length] != 0) {
        length = (uint16_t)(length + 1);
    }
    block.address = text;
    block.length = length;
    return __krc_display(DISPLAY_CMD_PUT_STRING, &block, sizeof block);
}

int display_cursor(const struct display_cursor_info *cursor) {
    struct display_cursor_block block;
    if (cursor == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.row = cursor->row;
    block.column = cursor->col;
    block.visible = (uint16_t)(cursor->visible != 0);
    return __krc_display(DISPLAY_CMD_CURSOR, &block, sizeof block);
}

int display_get_cursor(struct display_cursor_info *cursor) {
    struct display_cursor_block block;
    int status;
    if (cursor == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    status = __krc_display(DISPLAY_CMD_GET_CURSOR, &block, sizeof block);
    if (status != DISPLAY_OK) {
        return status;
    }
    cursor->row = block.row;
    cursor->col = block.column;
    cursor->visible = block.visible;
    return DISPLAY_OK;
}

int display_clear_cells(int count) {
    struct display_cells_block block;
    /* A negative count is a bad argument; there is no upper bound, because the host erases at
       most the cells left in the cursor's row and clips a larger count at the last column.
       The 16-bit int cannot exceed 0x7FFF, so the 16-bit word never truncates it. */
    if (count < 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.count = (uint16_t)count;
    return __krc_display(DISPLAY_CMD_CLEAR_CELLS, &block, sizeof block);
}

int display_clear_to_eol(void) {
    return __krc_display(DISPLAY_CMD_CLEAR_TO_EOL, 0, 0);
}

int display_read_line(char *buffer, int capacity, const char *prefill) {
    struct display_line_prefill_block block;
    int status;
    /* A required output pointer and a positive capacity: a NULL buffer or a
       non-positive capacity is DISPLAY_BAD_ARGUMENT before arming or consuming
       a line. kr216's int cannot exceed 0x7FFF, so the 16-bit capacity is
       inherently within the ABI's 0xFFFF bound. */
    if (buffer == 0 || capacity <= 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.buffer = buffer;
    block.capacity = (uint16_t)capacity;
    block.prefill = prefill;
    status = __krc_display(DISPLAY_CMD_READ_LINE_PREFILL, &block, sizeof block);
    if (status >= 0 && status < capacity) {
        buffer[status] = 0;
    }
    return status;
}

int display_get_key(void) {
    return __krc_display(DISPLAY_CMD_GET_KEY, 0, 0);
}

int display_get_click(int *row, int *col, int *buttons) {
    struct display_click_block block;
    const int status = __krc_display(DISPLAY_CMD_GET_CLICK, &block, sizeof block);
    if (status != DISPLAY_OK) {
        return status;
    }
    if (row != 0) {
        *row = (int)block.row;
    }
    if (col != 0) {
        *col = (int)block.column;
    }
    if (buttons != 0) {
        *buttons = (int)block.buttons;
    }
    return DISPLAY_OK;
}
