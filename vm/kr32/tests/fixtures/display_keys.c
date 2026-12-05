/* The common display raw-key queue on kr32: --display-input "AB" queues two keys,
   then the source is closed, so GET_KEY returns A, B and then end of input. A
   guest that polls keys can thus tell "nothing yet" (-2) from "nothing ever
   again" (-4) and stop instead of spinning. */
#include <krc/display.h>

static int failures;

static void check(int condition) {
    if (!condition) {
        ++failures;
    }
}

int main(void) {
    check(display_get_key() == 'A');
    check(display_get_key() == 'B');
    check(display_get_key() == DISPLAY_END_OF_INPUT);
    display_puts("keys ok");
    return failures;
}
