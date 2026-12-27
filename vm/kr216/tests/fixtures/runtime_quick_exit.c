/* RT-02 KR216 runtime API: quick_exit runs its quick handlers and never the
 * atexit handlers. The quick handler exits 7; the atexit poison would exit 99. */
#include <stdlib.h>

static void atexit_poison(void) { _Exit(99); }
static void quick_handler(void) { _Exit(7); }

int main(void) {
    atexit(atexit_poison);
    at_quick_exit(quick_handler);
    quick_exit(0);
    return 1;
}
