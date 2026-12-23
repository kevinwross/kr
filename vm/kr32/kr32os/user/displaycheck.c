/*
 * The common display ABI from a KR32OS user process (SYSCALL_DISPLAY 79).
 *
 * The kernel receives the canonical 32-bit block, validates the block and every
 * guest buffer the command names against the user page tables, and then issues
 * the host hypercall SYS 60 from kernel mode. This program is the executed
 * check for that path: INFO/colour/cursor/text commands, a prefilled READ_LINE
 * and GET_KEY fed by --display-input, the not-ready/end-of-input poll answers,
 * an unknown command, and the statuses a bad block or a kernel address must
 * produce instead of a fault.
 *
 * The serial marker at the end is what the host row asserts; the display line
 * the program leaves is what --dump display shows for the screen row.
 */

#include <kr32/cons.h>
#include <kr32/sys.h>

#define DISPLAY_CMD_INFO 0
#define DISPLAY_CMD_CLEAR 1
#define DISPLAY_CMD_SET_COLOR 2
#define DISPLAY_CMD_GET_COLOR 3
#define DISPLAY_CMD_PUT_CHAR 4
#define DISPLAY_CMD_PUT_STRING 5
#define DISPLAY_CMD_CURSOR 6
#define DISPLAY_CMD_GET_KEY 8
#define DISPLAY_CMD_GET_CLICK 9
#define DISPLAY_CMD_GET_CURSOR 13
#define DISPLAY_CMD_READ_LINE_PREFILL 14
#define DISPLAY_CMD_CHANGE_COLOR_BG 18
#define DISPLAY_CMD_CHANGE_COLOR_FG 19
#define DISPLAY_OK 0
#define DISPLAY_BAD_ARGUMENT (-1)
#define DISPLAY_NOT_READY (-2)
#define DISPLAY_UNKNOWN_COMMAND (-3)
#define DISPLAY_END_OF_INPUT (-4)

/* The canonical 32-bit block layouts from <krc/display.h> (docs/display-abi.md).
   A pointer field is the user virtual address of the data, exactly as in a
   direct-guest call; the kernel validates it before forwarding. */
struct display_info_block {
    unsigned int abi_version;
    unsigned int rows;
    unsigned int cols;
    unsigned int reserved;
};

struct display_color_block {
    unsigned int foreground;
    unsigned int background;
};

struct display_char_block {
    unsigned int code;
};

struct display_string_block {
    const char *address;
    unsigned int length;
};

struct display_cursor_block {
    unsigned int row;
    unsigned int column;
    unsigned int visible;
};

struct display_line_prefill_block {
    char *buffer;
    unsigned int capacity;
    const char *prefill;
};

struct display_click_block {
    unsigned int row;
    unsigned int column;
    unsigned int buttons;
};

struct display_range_color_block {
    unsigned int row;
    unsigned int column;
    unsigned int width;
    unsigned int height;
    unsigned int color;
};

static int failures;

static void check(int condition, const char *label) {
    if (!condition) {
        ++failures;
        con_puts("displaycheck: failed ");
        con_puts(label);
        con_puts("\n");
    }
}

static int same(const char *left, const char *right) {
    while (*left != 0 && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

/* Polls READ_LINE_PREFILL until it leaves NOT_READY. The host's scripted input
   is queried on every poll, so the loop terminates. */
static int read_line(char *buffer, int capacity, const char *prefill) {
    struct display_line_prefill_block block;
    int attempt = 0;
    block.buffer = buffer;
    block.capacity = (unsigned int)capacity;
    block.prefill = prefill;
    while (attempt < 1000) {
        const int result = sys_display(DISPLAY_CMD_READ_LINE_PREFILL, &block,
                                       (int)sizeof block);
        if (result != DISPLAY_NOT_READY) {
            return result;
        }
        ++attempt;
    }
    return DISPLAY_BAD_ARGUMENT;
}

int main(void) {
    struct display_info_block info;
    struct display_color_block color;
    struct display_char_block character;
    struct display_string_block string;
    struct display_cursor_block cursor;
    struct display_cursor_block readback;
    struct display_click_block click;
    char line[32];

    /* Capability probe: the family ABI version and geometry through the kernel. */
    info.abi_version = 0;
    info.rows = 0;
    info.cols = 0;
    info.reserved = 0;
    check(sys_display(DISPLAY_CMD_INFO, &info, (int)sizeof info) == DISPLAY_OK,
          "INFO status");
    check(info.abi_version == 5, "INFO abi");
    check(info.rows == 30, "INFO rows");
    check(info.cols == 80, "INFO cols");

    /* Colours round-trip verbatim and CLEAR paints them. */
    color.foreground = 0x00112233U;
    color.background = 0x00445566U;
    check(sys_display(DISPLAY_CMD_SET_COLOR, &color, (int)sizeof color) ==
              DISPLAY_OK,
          "SET_COLOR status");
    color.foreground = 0;
    color.background = 0;
    check(sys_display(DISPLAY_CMD_GET_COLOR, &color, (int)sizeof color) ==
              DISPLAY_OK,
          "GET_COLOR status");
    check(color.foreground == 0x00112233U, "GET_COLOR fg");
    check(color.background == 0x00445566U, "GET_COLOR bg");
    check(sys_display(DISPLAY_CMD_CLEAR, 0, 0) == DISPLAY_OK, "CLEAR status");

    /* Range colour through the kernel's 5-word block table: background and foreground. */
    {
        struct display_range_color_block range;
        range.row = 0;
        range.column = 0;
        range.width = 2;
        range.height = 2;
        range.color = 0xFFFF0000U;
        check(sys_display(DISPLAY_CMD_CHANGE_COLOR_BG, &range, (int)sizeof range) ==
                  DISPLAY_OK,
              "CHANGE_COLOR_BG status");
        range.color = 0xFF0000FFU;
        check(sys_display(DISPLAY_CMD_CHANGE_COLOR_FG, &range, (int)sizeof range) ==
                  DISPLAY_OK,
              "CHANGE_COLOR_FG status");
        range.width = 0;
        check(sys_display(DISPLAY_CMD_CHANGE_COLOR_BG, &range, (int)sizeof range) ==
                  DISPLAY_OK,
              "zero-width range status");
    }

    /* Cursor set and query through the kernel path. */
    cursor.row = 2;
    cursor.column = 5;
    cursor.visible = 0;
    check(sys_display(DISPLAY_CMD_CURSOR, &cursor, (int)sizeof cursor) ==
              DISPLAY_OK,
          "CURSOR status");
    readback.row = 0;
    readback.column = 0;
    readback.visible = 0;
    check(sys_display(DISPLAY_CMD_GET_CURSOR, &readback,
                      (int)sizeof readback) == DISPLAY_OK,
          "GET_CURSOR status");
    check(readback.row == 2 && readback.column == 5 && readback.visible == 0,
          "GET_CURSOR values");

    /* Text output: one character, then a string, then the cursor moved. */
    cursor.row = 0;
    cursor.column = 0;
    cursor.visible = 1;
    check(sys_display(DISPLAY_CMD_CURSOR, &cursor, (int)sizeof cursor) ==
              DISPLAY_OK,
          "cursor home");
    character.code = 'H';
    check(sys_display(DISPLAY_CMD_PUT_CHAR, &character, (int)sizeof character) ==
              DISPLAY_OK,
          "PUT_CHAR status");
    string.address = "ello, kr32OS!";
    string.length = 13;
    check(sys_display(DISPLAY_CMD_PUT_STRING, &string, (int)sizeof string) ==
              DISPLAY_OK,
          "PUT_STRING status");
    check(sys_display(DISPLAY_CMD_GET_CURSOR, &readback, (int)sizeof readback) ==
              DISPLAY_OK,
          "GET_CURSOR after text");
    check(readback.row == 0 && readback.column == 14, "text cursor");

    /* The prefilled line editor: the host script is "d\nAB\n", so the prefill
       "abc" plus the typed "d" arrives as one line. The first poll only arms;
       the helper then polls until the completed line is delivered. */
    {
        struct display_line_prefill_block block;
        block.buffer = line;
        block.capacity = (unsigned int)sizeof line;
        block.prefill = "abc";
        check(sys_display(DISPLAY_CMD_READ_LINE_PREFILL, &block,
                          (int)sizeof block) == DISPLAY_NOT_READY,
              "READ_LINE arm");
        check(read_line(line, (int)sizeof line, "abc") == 4,
              "READ_LINE length");
        check(same(line, "abcd"), "READ_LINE text");
    }

    /* Raw key queue: the script's remaining "AB\n" answers A, B and Enter, then
       the source is closed and the poll reports end of input. */
    check(sys_display(DISPLAY_CMD_GET_KEY, 0, 0) == 'A', "GET_KEY A");
    check(sys_display(DISPLAY_CMD_GET_KEY, 0, 0) == 'B', "GET_KEY B");
    check(sys_display(DISPLAY_CMD_GET_KEY, 0, 0) == 13, "GET_KEY enter");
    check(sys_display(DISPLAY_CMD_GET_KEY, 0, 0) == DISPLAY_END_OF_INPUT,
          "GET_KEY end");

    /* An empty click queue is not an error while input is open. */
    click.row = 0;
    click.column = 0;
    click.buttons = 0;
    check(sys_display(DISPLAY_CMD_GET_CLICK, &click, (int)sizeof click) ==
              DISPLAY_NOT_READY,
          "GET_CLICK empty");

    /* Bad block length and a block address in kernel memory are statuses. */
    check(sys_display(DISPLAY_CMD_INFO, &info, (int)sizeof info - 4) ==
              DISPLAY_BAD_ARGUMENT,
          "bad block length");
    check(sys_display(DISPLAY_CMD_INFO, (const void *)0x00030000, 16) ==
              DISPLAY_BAD_ARGUMENT,
          "bad block address");
    /* PUT_STRING naming a kernel address or the null page is rejected. */
    string.address = (const char *)0x00030000;
    string.length = 4;
    check(sys_display(DISPLAY_CMD_PUT_STRING, &string, (int)sizeof string) ==
              DISPLAY_BAD_ARGUMENT,
          "bad string address");
    string.address = 0;
    check(sys_display(DISPLAY_CMD_PUT_STRING, &string, (int)sizeof string) ==
              DISPLAY_BAD_ARGUMENT,
          "null string address");
    /* READ_LINE into a kernel address is rejected before the host sees it. */
    {
        struct display_line_prefill_block block;
        block.buffer = (char *)0x00030000;
        block.capacity = 16;
        block.prefill = 0;
        check(sys_display(DISPLAY_CMD_READ_LINE_PREFILL, &block,
                          (int)sizeof block) == DISPLAY_BAD_ARGUMENT,
              "bad line buffer");
    }
    /* A command the kernel does not know is forwarded and answered -3. */
    check(sys_display(99, 0, 0) == DISPLAY_UNKNOWN_COMMAND, "unknown command");

    /* Leave a known line on the display for the --dump display row. */
    cursor.row = 4;
    cursor.column = 0;
    cursor.visible = 0;
    (void)sys_display(DISPLAY_CMD_CURSOR, &cursor, (int)sizeof cursor);
    string.address = "kr32OS display ok";
    string.length = 17;
    (void)sys_display(DISPLAY_CMD_PUT_STRING, &string, (int)sizeof string);

    if (failures == 0) {
        con_puts("displaycheck: ok\n");
    } else {
        con_puts("displaycheck: FAILED\n");
    }
    return failures;
}
