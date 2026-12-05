/* The common display device under `kr32 dbg`: a loaded guest calls the family's
   SYS 60 with the canonical 32-bit block while a debugger session owns the
   machine. The error cases go through __krc_display directly, because the C
   wrappers reject bad arguments before the hypercall and the debugger's own
   block/range validation is what this program has to see. The final line is what
   the adapter test reads back from the debugger's DISPLAY view. */
#include <krc/display.h>

/* The assembly trampoline in the staged kr32 runtime (display_call.s). */
extern int __krc_display(int command, const void *block, unsigned int length);

struct info_block {
    uint32_t abi_version;
    uint32_t rows;
    uint32_t cols;
    uint32_t reserved;
};

struct click_block {
    uint32_t row;
    uint32_t column;
    uint32_t buttons;
};

struct string_block {
    const char *address;
    uint32_t length;
};

static int failures;

static void check(int condition) {
    if (!condition) {
        ++failures;
    }
}

int main(void) {
    struct info_block info;
    struct click_block click;
    struct string_block string;
    struct display_cursor_info cursor;
    struct display_cursor_info readback;

    /* First prove the wrappers reach the same service. */
    check(display_clear() == DISPLAY_OK);
    check(display_putc('D') == DISPLAY_OK);
    check(display_puts("ebug display") == DISPLAY_OK);
    check(display_get_cursor(&readback) == DISPLAY_OK);
    check(readback.row == 0 && readback.col == 13);

    /* INFO through the canonical block. */
    info.abi_version = 0;
    info.rows = 0;
    info.cols = 0;
    info.reserved = 0;
    check(__krc_display(DISPLAY_CMD_INFO, &info, sizeof info) == DISPLAY_OK);
    check(info.abi_version == 3);
    check(info.rows == 30 && info.cols == 80);

    /* A block with the wrong byte length, an unmapped block and a null block are
       statuses, not faults. */
    check(__krc_display(DISPLAY_CMD_INFO, &info,
                        (unsigned int)sizeof info - 4) ==
          DISPLAY_BAD_ARGUMENT);
    check(__krc_display(DISPLAY_CMD_INFO, (const void *)0x00000010, 16) ==
          DISPLAY_BAD_ARGUMENT);
    check(__krc_display(DISPLAY_CMD_INFO, 0, 16) == DISPLAY_BAD_ARGUMENT);

    /* A valid block naming a bad inner string buffer. */
    string.address = 0;
    string.length = 4;
    check(__krc_display(DISPLAY_CMD_PUT_STRING, &string, sizeof string) ==
          DISPLAY_BAD_ARGUMENT);
    string.address = "x";
    string.length = 0x10000u;
    check(__krc_display(DISPLAY_CMD_PUT_STRING, &string, sizeof string) ==
          DISPLAY_BAD_ARGUMENT);

    /* An empty click queue answers not-ready; an unknown command is -3. */
    click.row = 0;
    click.column = 0;
    click.buttons = 0;
    check(__krc_display(DISPLAY_CMD_GET_CLICK, &click, sizeof click) ==
          DISPLAY_NOT_READY);
    check(__krc_display(99, 0, 0) == DISPLAY_UNKNOWN_COMMAND);

    /* Leave the line the adapter test reads from the DISPLAY view. */
    cursor.row = 1;
    cursor.col = 0;
    cursor.visible = 0;
    check(display_cursor(&cursor) == DISPLAY_OK);
    if (failures == 0) {
        check(display_puts("debug display ok") == DISPLAY_OK);
    } else {
        check(display_puts("debug display FAILED") == DISPLAY_OK);
    }
    return failures;
}
