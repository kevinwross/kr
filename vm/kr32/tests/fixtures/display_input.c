/* The common display line editor on kr32: arm, receive a scripted line, receive a
   prefilled line, and observe end of input. The script is
   tests/fixtures/display-input.txt ("d\nhello\n"), so the prefill "abc" plus the
   typed "d" must arrive as "abcd", then "hello", then DISPLAY_END_OF_INPUT.

   The delivered lines are written back to the display, so the host row reads
   them from --dump display without depending on guest stdio. */
#include <krc/display.h>

static int failures;

static void check(int condition) {
    if (!condition) {
        ++failures;
    }
}

/* Polls READ_LINE until it stops answering not-ready; the host closes its input
   source at the end of the script, so the loop always terminates. */
static int read_line(char *buffer, int capacity, const char *prefill) {
    for (int attempt = 0; attempt < 1000; ++attempt) {
        const int result = display_read_line(buffer, capacity, prefill);
        if (result != DISPLAY_NOT_READY) {
            return result;
        }
    }
    return DISPLAY_BAD_ARGUMENT;
}

static int same(const char *left, const char *right) {
    while (*left != 0 && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

int main(void) {
    char buffer[32];

    /* Arm with a prefill; the first poll only arms, the refill queues the text. */
    {
        const int first = display_read_line(buffer, sizeof buffer, "abc");
        check(first == DISPLAY_NOT_READY);
        const int length = read_line(buffer, sizeof buffer, "abc");
        check(length == 4);
        check(same(buffer, "abcd"));
        display_puts("line1=");
        display_puts(buffer);
        display_putc('\n');
    }

    /* Arm an empty line and receive the second scripted line. */
    {
        const int length = read_line(buffer, sizeof buffer, 0);
        check(length == 5);
        check(same(buffer, "hello"));
        display_puts("line2=");
        display_puts(buffer);
        display_putc('\n');
    }

    /* The script is exhausted and the source closed: the next read is end of
       input, which is how a stdio getchar loop terminates. */
    check(display_read_line(buffer, sizeof buffer, 0) == DISPLAY_END_OF_INPUT);
    display_puts("keys done");
    return failures;
}
