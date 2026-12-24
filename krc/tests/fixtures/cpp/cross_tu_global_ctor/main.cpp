#include "globals.h"

int main() {
    if (ctor_global.value != 42) return 1;
    if (ctor_default.value != 5) return 2;
    if (constexpr_global.value != 9) return 3;
    if (dynamic_scalar != 17) return 4;
    return 0;
}
