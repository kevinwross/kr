/* RT-02 KR216 runtime API: a return from main is exit(status) and runs the
 * atexit handlers through crt0. The handler exits 7. */
#include <stdlib.h>

static void finish(void) { _Exit(7); }

int main(void) {
    atexit(finish);
    return 0;
}
