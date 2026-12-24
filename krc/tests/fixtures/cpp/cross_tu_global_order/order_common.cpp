#include "order.h"

#if defined(__kr216__)
void __krc_exit(int status);
static void finish_with(int status) { __krc_exit(status); }
#else
#include <stdlib.h>
static void finish_with(int status) { exit(status); }
#endif

int ctor_log[8];
int ctor_count;
int dtor_log[8];
int dtor_count;

void on_ctor(int id) { ctor_log[ctor_count++] = id; }

void on_dtor(int id) {
    dtor_log[dtor_count++] = id;
    if (dtor_count != 5) {
        return;
    }
    bool ok = ctor_count == 5;
    for (int index = 0; index < 5; ++index) {
        if (ctor_log[index] != index + 1) ok = false;
        if (dtor_log[index] != 5 - index) ok = false;
    }
    finish_with(ok ? 42 : 1);
}
