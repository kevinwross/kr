/* quick_exit runs its quick handlers but never the atexit handlers.
 * Both handlers try to terminate with a different status: the quick handler
 * runs first and exits 7; an atexit handler leaking through would exit 99. */
#include <stdlib.h>

static void atexit_poison(void) { _Exit(99); }
static void quick_handler(void) { _Exit(7); }

int main(void) {
    atexit(atexit_poison);
    at_quick_exit(quick_handler);
    quick_exit(0);
    return 1;
}
