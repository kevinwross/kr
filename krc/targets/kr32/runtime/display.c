/*
 * The C side of <krc/display.h> for kr32: wrappers over the reserved SYS 60
 * display hypercall (docs/display-abi.md, vm/kr32/docs/display-abi.md). The
 * block is the canonical 32-bit word layout because kr32 pointers and registers
 * are 32-bit; the assembly trampoline in display_call.s leaves the status/result
 * in R0. Nothing here is buffered: the host owns the screen and the input
 * queues.
 *
 * The blocks are fixed-size records of 32-bit fields; a pointer field is the
 * 32-bit guest address of the data, not a host pointer. The host validates every
 * block and inner pointer against guest memory and answers
 * DISPLAY_BAD_ARGUMENT instead of faulting.
 */

#include <krc/display.h>

/* The assembly trampoline in targets/kr32/runtime/display_call.s. */
extern int __krc_display(int command, const void *block, unsigned int length);

struct display_info_block {
    uint32_t abi_version;
    uint32_t rows;
    uint32_t cols;
    uint32_t reserved;
};

struct display_color_block {
    uint32_t foreground;
    uint32_t background;
};

struct display_char_block {
    uint32_t code;
};

struct display_string_block {
    const char *address;
    uint32_t length;
};

struct display_cursor_block {
    uint32_t row;
    uint32_t column;
    uint32_t visible;
};

struct display_grid_block {
    uint32_t rows;
    uint32_t cols;
};

struct display_set_grid_block {
    uint32_t rows;
    uint32_t cols;
    uint32_t locked;
};

struct display_viewport_block {
    uint32_t row;
    uint32_t column;
    uint32_t rows;
    uint32_t cols;
};

struct display_range_color_block {
    uint32_t row;
    uint32_t column;
    uint32_t rows;
    uint32_t cols;
    uint32_t color;
};

struct display_cells_block {
    uint32_t count;
};

struct display_line_block {
    char *buffer;
    uint32_t capacity;
};

struct display_line_prefill_block {
    char *buffer;
    uint32_t capacity;
    const char *prefill;
};

struct display_click_block {
    uint32_t row;
    uint32_t column;
    uint32_t buttons;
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
    grid->rows = (uint16_t)info.rows;
    grid->cols = (uint16_t)info.cols;
    return DISPLAY_OK;
}

int display_set_grid(uint16_t rows, uint16_t cols, int locked) {
    struct display_set_grid_block block;
    block.rows = (uint32_t)rows;
    block.cols = (uint32_t)cols;
    block.locked = (locked != 0) ? 1u : 0u;
    return __krc_display(DISPLAY_CMD_SET_GRID, &block, sizeof block);
}

int display_set_viewport(uint16_t row, uint16_t col, uint16_t rows, uint16_t cols) {
    struct display_viewport_block block;
    block.row = (uint32_t)row;
    block.column = (uint32_t)col;
    block.rows = (uint32_t)rows;
    block.cols = (uint32_t)cols;
    return __krc_display(DISPLAY_CMD_SET_VIEWPORT, &block, sizeof block);
}

int display_get_viewport(struct display_viewport *viewport) {
    struct display_viewport_block block;
    if (viewport == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    const int status = __krc_display(DISPLAY_CMD_GET_VIEWPORT, &block, sizeof block);
    if (status != DISPLAY_OK) {
        return status;
    }
    viewport->row = (uint16_t)block.row;
    viewport->col = (uint16_t)block.column;
    viewport->rows = (uint16_t)block.rows;
    viewport->cols = (uint16_t)block.cols;
    return DISPLAY_OK;
}

int display_reset_viewport(void) {
    return __krc_display(DISPLAY_CMD_RESET_VIEWPORT, 0, 0);
}

int display_set_color(uint32_t foreground, uint32_t background) {
    struct display_color_block block;
    block.foreground = foreground;
    block.background = background;
    return __krc_display(DISPLAY_CMD_SET_COLOR, &block, sizeof block);
}

int display_get_color(uint32_t *foreground, uint32_t *background) {
    struct display_color_block block;
    const int status = __krc_display(DISPLAY_CMD_GET_COLOR, &block, sizeof block);
    if (status != DISPLAY_OK) {
        return status;
    }
    if (foreground != 0) {
        *foreground = block.foreground;
    }
    if (background != 0) {
        *background = block.background;
    }
    return DISPLAY_OK;
}

int display_change_color_bg(const struct display_viewport *range, uint32_t color) {
    struct display_range_color_block block;
    if (range == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.row = (uint32_t)range->row;
    block.column = (uint32_t)range->col;
    block.rows = (uint32_t)range->rows;
    block.cols = (uint32_t)range->cols;
    block.color = color;
    return __krc_display(DISPLAY_CMD_CHANGE_COLOR_BG, &block, sizeof block);
}

int display_change_color_fg(const struct display_viewport *range, uint32_t color) {
    struct display_range_color_block block;
    if (range == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.row = (uint32_t)range->row;
    block.column = (uint32_t)range->col;
    block.rows = (uint32_t)range->rows;
    block.cols = (uint32_t)range->cols;
    block.color = color;
    return __krc_display(DISPLAY_CMD_CHANGE_COLOR_FG, &block, sizeof block);
}

int display_putc(int code) {
    struct display_char_block block;
    /* A cell code is 16 bits in every binding. Reject out-of-range values here as well as in
       the service, so the C-level status does not depend on the host's validation order and
       matches the 16-bit VMs', which cannot truncate the code. */
    if (code < 0 || (uint32_t)code > 0xFFFFu) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.code = (uint32_t)code;
    return __krc_display(DISPLAY_CMD_PUT_CHAR, &block, sizeof block);
}

int display_puts(const char *text) {
    struct display_string_block block;
    uint32_t length = 0;
    if (text == 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    while (text[length] != 0) {
        ++length;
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
    block.row = (uint32_t)cursor->row;
    block.column = (uint32_t)cursor->col;
    block.visible = (cursor->visible != 0) ? 1u : 0u;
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
    cursor->row = (uint16_t)block.row;
    cursor->col = (uint16_t)block.column;
    cursor->visible = (uint16_t)block.visible;
    return DISPLAY_OK;
}

int display_clear_cells(int count) {
    struct display_cells_block block;
    /* A negative count is a bad argument; there is no upper bound, because the host erases at
       most the cells left in the cursor's row and clips a larger count at the last column. */
    if (count < 0) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.count = (uint32_t)count;
    return __krc_display(DISPLAY_CMD_CLEAR_CELLS, &block, sizeof block);
}

int display_clear_to_eol(void) {
    return __krc_display(DISPLAY_CMD_CLEAR_TO_EOL, 0, 0);
}

int display_read_line(char *buffer, int capacity, const char *prefill) {
    struct display_line_prefill_block block;
    int status;
    /* A required output pointer and a 16-bit capacity: a NULL buffer or a capacity outside
       1..0xFFFF is DISPLAY_BAD_ARGUMENT before arming or consuming a line, like the shared
       service's own validation. */
    if (buffer == 0 || capacity <= 0 || (uint32_t)capacity > 0xFFFFu) {
        return DISPLAY_BAD_ARGUMENT;
    }
    block.buffer = buffer;
    block.capacity = (uint32_t)capacity;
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
