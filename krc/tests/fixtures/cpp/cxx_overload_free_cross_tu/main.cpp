// G-255 cross-TU overloaded free functions: declarations in overloads.h,
// definitions in defs.cpp, calls and typed addresses in this translation unit.
// Expected: exit 0; no output.
#include "overloads.h"

int apply_i(int (*fn)(int), int x) { return fn(x); }
double apply_d(double (*fn)(double), double x) { return fn(x); }

int main() {
    int (*ci)(int) = &choose;
    double (*cd)(double) = &choose;
    int (*pi)(int) = &plain;
    double (*pd)(double) = &plain;
    if (ci(1) != 11 || cd(1.0) != 1.5) return 1;
    if (pi(2) != 102 || pd(2.0) != 2.25) return 2;
    if (choose(3) != 13 || choose(3.0) != 3.5) return 3;
    if (plain(4) != 104 || plain(4.0) != 4.25) return 4;
    if (apply_i(&choose, 5) != 15 || apply_d(&choose, 5.0) != 5.5) return 5;
    if (apply_i(&plain, 6) != 106 || apply_d(&plain, 6.0) != 6.25) return 6;
    return 0;
}
