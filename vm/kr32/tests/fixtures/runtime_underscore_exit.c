/* _Exit must terminate immediately without running the atexit handlers. The
 * handler would exit 99 if the old exit() path ran it; the wanted status is 7. */
#include <stdlib.h>

static void atexit_poison(void) { _Exit(99); }

int main(void) {
    atexit(atexit_poison);
    _Exit(7);
    return 1;
}
