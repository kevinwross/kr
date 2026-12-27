/* RT-02 runtime regression for KR232's exit family. EXIT_CASE selects which
 * image is built:
 *   1: quick_exit runs its quick handler (which _Exit(7)s) and never the
 *      atexit handler, which would exit 99.
 *   2: _Exit(7) never runs the atexit handler.
 *   3: abort exits 134 and never runs the atexit handler.
 */
#include <stdlib.h>

#ifndef EXIT_CASE
#define EXIT_CASE 1
#endif

static void atexit_poison(void) { _Exit(99); }

#if EXIT_CASE == 1
static void quick_handler(void) { _Exit(7); }
int main(void) {
    atexit(atexit_poison);
    at_quick_exit(quick_handler);
    quick_exit(0);
    return 1;
}
#elif EXIT_CASE == 2
int main(void) {
    atexit(atexit_poison);
    _Exit(7);
    return 1;
}
#else
int main(void) {
    atexit(atexit_poison);
    abort();
    return 1;
}
#endif
