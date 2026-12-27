/* RT-02 KR216 runtime API: exit() runs atexit handlers. The handler exits 7,
 * which is the status the row expects; before the fix exit was an unresolved
 * symbol. */
#include <stdlib.h>

static void finish(void) { _Exit(7); }

int main(void) {
    atexit(finish);
    exit(0);
    return 1;
}
