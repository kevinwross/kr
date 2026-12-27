/* abort must not run the atexit handlers and exits with the unwinder's
 * uncaught-exception status, 134. The poison handler would exit 99 if the old
 * abort -> exit(1) path let it run; the wanted status is 134. */
#include <stdlib.h>

static void atexit_poison(void) { _Exit(99); }

int main(void) {
    atexit(atexit_poison);
    abort();
    return 1;
}
