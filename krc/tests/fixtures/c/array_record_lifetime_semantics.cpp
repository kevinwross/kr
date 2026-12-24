/*
 * Array-of-record lifetime semantics beyond the old 16-element unroll (G-253).
 *
 * Local arrays of class records must destroy every element, including arrays
 * larger than 16 elements, which the cleanup loop indexes at run time (KR216
 * used to reject the dynamic GEP index). Static-local arrays and namespace-scope
 * arrays must construct their elements and destroy them at program exit; a
 * pointer-free default-member-initialized array is a data image and needs no
 * run-time constructor. The fixture covers default, brace and default-member
 * initializer forms on both the run-time and data-image paths.
 *
 * All checks are in `main` except the exit-time destruction counts, which are
 * printed by one reporter object per storage class. Returns 0 and prints
 * `static 54` and `global 54` when everything runs correctly.
 */

#include <stdio.h>

static int local_destroyed = 0;
static int static_built = 0;
static int static_destroyed = 0;
static int global_built = 0;
static int global_destroyed = 0;

/* Namespace-scope element types. */
struct GlobalDefault {
    int value;
    GlobalDefault() : value(7) { global_built++; }
    ~GlobalDefault() { global_destroyed++; }
};

struct GlobalArg {
    int value;
    GlobalArg(int v) : value(v) { global_built++; }
    ~GlobalArg() { global_destroyed++; }
};

struct GlobalAggregate {
    int value;
    ~GlobalAggregate() { global_destroyed++; }
};

struct GlobalDmi {
    int value = 13;
    ~GlobalDmi() { global_destroyed++; }
};

struct GlobalDmiOnly {
    int value = 5;
};

/* Block-scope static element types. */
struct StaticDefault {
    int value;
    StaticDefault() : value(7) { static_built++; }
    ~StaticDefault() { static_destroyed++; }
};

struct StaticArg {
    int value;
    StaticArg(int v) : value(v) { static_built++; }
    ~StaticArg() { static_destroyed++; }
};

struct StaticAggregate {
    int value;
    ~StaticAggregate() { static_destroyed++; }
};

struct StaticDmi {
    int value = 13;
    ~StaticDmi() { static_destroyed++; }
};

struct StaticDmiOnly {
    int value = 5;
};

/* Local element types use their own counter so the exit-time reporters can
 * check the global and static arrays without subtracting local destruction. */
struct LocalDefault {
    int value;
    LocalDefault() : value(7) {}
    LocalDefault(int v) : value(v) {}
    ~LocalDefault() { local_destroyed++; }
};

struct LocalArg {
    int value;
    LocalArg(int v) : value(v) {}
    ~LocalArg() { local_destroyed++; }
};

struct LocalAggregate {
    int value;
    ~LocalAggregate() { local_destroyed++; }
};

struct LocalDmi {
    int value = 13;
    ~LocalDmi() { local_destroyed++; }
};

struct LocalDmiOnly {
    int value = 5;
};

struct StaticReporter {
    ~StaticReporter() { printf("static %d\n", static_destroyed); }
};

struct GlobalReporter {
    ~GlobalReporter() { printf("global %d\n", global_destroyed); }
};

/* Namespace-scope arrays: constructed by their constructors or an aggregate
 * initializer, destroyed at program exit after the static locals. The reporter
 * is declared first so reverse construction order destroys it after the arrays
 * and its destructor observes the final counts. */
GlobalReporter g_reporter;
GlobalDefault g_default[17];
GlobalArg g_args[3] = {GlobalArg(11), GlobalArg(12), GlobalArg(13)};
GlobalAggregate g_aggregate[17] = {{1}, {2}};
GlobalDmi g_dmi_dtor[17];
GlobalDmiOnly g_dmi_only[17];

static int static_arrays() {
    int failures = 0;

    static StaticReporter reporter;
    static StaticDefault s_default[17];
    static StaticArg s_args[3] = {StaticArg(21), StaticArg(22), StaticArg(23)};
    static StaticAggregate s_aggregate[17] = {{3}, {4}};
    static StaticDmi s_dmi_dtor[17];
    static StaticDmiOnly s_dmi_only[17];

    if (s_default[0].value != 7 || s_default[16].value != 7) failures |= 1;
    if (s_args[0].value != 21 || s_args[1].value != 22 ||
        s_args[2].value != 23) {
        failures |= 2;
    }
    if (s_aggregate[0].value != 3 || s_aggregate[1].value != 4 ||
        s_aggregate[16].value != 0) {
        failures |= 4;
    }
    if (s_dmi_dtor[0].value != 13 || s_dmi_dtor[16].value != 13) failures |= 8;
    if (s_dmi_only[0].value != 5 || s_dmi_only[16].value != 5) failures |= 16;

    /* The first call constructs 17 default and 3 brace elements. */
    if (static_built != 20) failures |= 32;
    return failures;
}

static int local_arrays() {
    int failures = 0;
    const int base = local_destroyed;

    {
        LocalDefault defaults[17];
        LocalDefault braced[17] = {LocalDefault(1), LocalDefault(2)};
        LocalArg args[3] = {LocalArg(31), LocalArg(32), LocalArg(33)};
        LocalAggregate aggregate[17] = {{4}, {5}};
        LocalDmi dmi[17];
        LocalDmiOnly dmi_only[17];

        if (defaults[0].value != 7 || defaults[16].value != 7) failures |= 1;
        if (braced[0].value != 1 || braced[1].value != 2 ||
            braced[16].value != 7) {
            failures |= 2;
        }
        if (args[0].value != 31 || args[2].value != 33) failures |= 4;
        if (aggregate[0].value != 4 || aggregate[1].value != 5 ||
            aggregate[16].value != 0) {
            failures |= 8;
        }
        if (dmi[0].value != 13 || dmi[16].value != 13) failures |= 16;
        if (dmi_only[0].value != 5 || dmi_only[16].value != 5) failures |= 32;
    }

    /* 17 + 17 + 3 + 17 + 17 elements own destructors; the DMI-only array does
     * not. Any missing or duplicated cleanup call changes the count. */
    if (local_destroyed - base != 71) failures |= 64;
    return failures;
}

int main() {
    int failures = 0;
    failures |= static_arrays();
    /* A second call must not construct or destroy the static elements again. */
    if (static_built != 20) failures |= 32768;
    failures |= static_arrays();
    if (static_built != 20) failures |= 65536;
    failures |= local_arrays();

    if (g_default[0].value != 7 || g_default[16].value != 7) failures |= 256;
    if (g_args[0].value != 11 || g_args[1].value != 12 ||
        g_args[2].value != 13) {
        failures |= 512;
    }
    if (g_aggregate[0].value != 1 || g_aggregate[1].value != 2 ||
        g_aggregate[16].value != 0) {
        failures |= 1024;
    }
    if (g_dmi_dtor[0].value != 13 || g_dmi_dtor[16].value != 13) {
        failures |= 2048;
    }
    if (g_dmi_only[0].value != 5 || g_dmi_only[16].value != 5) {
        failures |= 4096;
    }

    /* 17 default constructors and 3 brace-constructed elements. The aggregate
     * and DMI+destructor arrays do not have a counted constructor. */
    if (global_built != 20) failures |= 8192;
    return failures;
}
