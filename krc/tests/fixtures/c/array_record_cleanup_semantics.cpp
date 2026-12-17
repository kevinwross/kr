// Local arrays of class records: default construction must run a declared or
// synthesized default constructor (including default member initializers) for
// every element, and every element must be destroyed at scope exit whether the
// array was default-constructed or initialized from a brace list.

#include <stdio.h>

static int count = 0;

struct CtorDefault {
    int x;
    CtorDefault() : x(7) {}
    ~CtorDefault() { count++; }
};

struct CtorArg {
    int x;
    CtorArg(int v) : x(v) {}
    ~CtorArg() { count++; }
};

struct DmiOnly {
    int x = 11;
};

struct DmiDtor {
    int x = 13;
    ~DmiDtor() { count++; }
};

static int static_dmi_array() {
    static DmiOnly values[2];
    return values[0].x + values[1].x;
}

int main() {
    int failures = 0;
    {
        CtorDefault a[2];
        if (a[0].x != 7 || a[1].x != 7) failures |= 1;
    }
    const int after_default = count;
    if (after_default != 2) failures |= 2;
    {
        CtorArg b[2] = {CtorArg(1), CtorArg(2)};
        if (b[0].x != 1 || b[1].x != 2) failures |= 4;
    }
    const int after_arg = count;
    if (after_arg != 4) failures |= 8;
    DmiOnly c[2];
    if (c[0].x != 11 || c[1].x != 11) failures |= 16;
    DmiOnly v1[2] = {};
    DmiOnly v2[2] = {DmiOnly(), DmiOnly()};
    DmiOnly v3[2] = {{22}};
    DmiOnly v4[2] = {{}, {}};
    if (v1[0].x != 11 || v1[1].x != 11) failures |= 128;
    if (v2[0].x != 11 || v2[1].x != 11) failures |= 256;
    if (v3[0].x != 22 || v3[1].x != 11) failures |= 512;
    if (v4[0].x != 11 || v4[1].x != 11) failures |= 1024;
    {
        DmiDtor d[2];
        if (d[0].x != 13 || d[1].x != 13) failures |= 32;
    }
    const int after_dmi = count;
    if (after_dmi != 6) failures |= 64;
    if (static_dmi_array() != 22) failures |= 2048;
    // KR232's runtime print_integer currently traps on a zero `%d` argument;
    // report the three counts and return the failure mask instead.
    printf("arr %d %d %d\n", after_default, after_arg, after_dmi);
    return failures;
}
