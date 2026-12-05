/* The display input queues under `kr32 dbg`: the guest arms READ_LINE and polls
   GET_KEY while the debugger's DISPLAY view forwards the host's typing. The test
   runs the machine until it is polling, sends "ada\n" through
   ITextDisplay::send_text(), lets the line be delivered, then sends 'Z' through
   send_key(). The delivered line and key are written to the screen so the test
   reads them back from the same DISPLAY view. */
#include <krc/display.h>

static int failures;

static void check(int condition) {
    if (!condition) {
        ++failures;
    }
}

static int same(const char *left, const char *right) {
    while (*left != 0 && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

int main(void) {
    char line[32];
    int result;
    int key;
    int attempt;
    struct display_cursor_info cursor;

    /* The first poll only arms the line editor. */
    check(display_read_line(line, (int)sizeof line, 0) == DISPLAY_NOT_READY);
    result = DISPLAY_NOT_READY;
    for (attempt = 0; attempt < 1000000 && result == DISPLAY_NOT_READY;
         ++attempt) {
        result = display_read_line(line, (int)sizeof line, 0);
    }
    check(result == 3);
    check(same(line, "ada"));

    /* The raw-key queue: empty now, then one key from the debugger. */
    check(display_get_key() == DISPLAY_NOT_READY);
    key = DISPLAY_NOT_READY;
    for (attempt = 0; attempt < 1000000 && key == DISPLAY_NOT_READY; ++attempt) {
        key = display_get_key();
    }
    check(key == 'Z');

    cursor.row = 2;
    cursor.col = 0;
    cursor.visible = 1;
    (void)display_cursor(&cursor);
    display_puts("debug line=");
    display_puts(line);
    display_puts(" key=");
    display_putc(key);
    if (failures == 0) {
        display_puts(" ok");
    } else {
        display_puts(" FAILED");
    }
    return failures;
}
