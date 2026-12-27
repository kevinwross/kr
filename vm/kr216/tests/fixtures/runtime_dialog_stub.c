/* RT-02 KR216 runtime API: sys_open_dialog is declared by <stdio.h> but kr216
 * has no host dialog vector; it now links and reports -2 (backend unavailable). */
#include <stdio.h>

int main(void) {
    char path[8];
    return sys_open_dialog(path, (int)sizeof path) == -2 ? 0 : 1;
}
