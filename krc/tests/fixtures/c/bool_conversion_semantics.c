/*
 * C conversion to _Bool on the KR machines. A scalar converted to _Bool is
 * false for zero, a null pointer and either sign of zero and true for every
 * other value, including NaN. The bug this pins lowered the conversion to a
 * truncation of bit 0, so (_Bool)256 became false.
 *
 * The checks cover integer, pointer and floating operands, constants and
 * runtime values, bool memory (locals, globals, arrays, structs and mixed
 * aggregates), comparisons, logical operators, compound assignment, and
 * varargs promotion. A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stdio.h>

#if defined(__kr216__) || defined(__kr32__)
#define CHECK_LONG_LONG 1
#else
#define CHECK_LONG_LONG 0
#endif

static int failures;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}
#define CHECK(expression, id) check((expression), (id))

static volatile int vint;
static int rt_int(int value) {
    vint = value;
    return vint;
}
static volatile long vlong;
static long rt_long(long value) {
    vlong = value;
    return vlong;
}
static volatile double vdouble;
static double rt_double(double value) {
    vdouble = value;
    return vdouble;
}

_Static_assert((_Bool)256 == 1, "bool cast constant 256");
_Static_assert((_Bool)0 == 0, "bool cast constant 0");
_Static_assert((_Bool)-1 == 1, "bool cast constant -1");
_Static_assert((_Bool)1 == 1, "bool cast constant 1");
_Static_assert((_Bool)(1 + 1) == 1, "bool cast folded expression");
_Static_assert((_Bool)(0 * 5) == 0, "bool cast folded zero");
_Static_assert(!(_Bool)0, "logical not of bool zero");
_Static_assert((_Bool)256 ? 1 : 0, "conditional on bool cast");
#if CHECK_LONG_LONG
_Static_assert((_Bool)0x100000000LL == 1, "bool cast of wide constant");
#endif
enum { BoolTrue = (_Bool)256, BoolFalse = (_Bool)0 };
_Static_assert(BoolTrue == 1 && BoolFalse == 0, "bool casts in enum constants");
char sized[(_Bool)256];
_Static_assert(sizeof(sized) == 1, "bool cast as array bound");
/* Floating constants cast to _Bool fold in an integer constant expression,
 * not only in executable code and global initialisers. */
_Static_assert((_Bool)0.0 == 0, "bool cast of a zero float constant");
_Static_assert((_Bool)-0.0 == 0, "bool cast of a negative-zero constant");
_Static_assert((_Bool)1.5 == 1, "bool cast of a nonzero float constant");
_Static_assert((_Bool)(0.0 + 1.0) == 1, "bool cast of a float expression");

static _Bool global_cast = (_Bool)256;
static _Bool global_implicit = 256;
static _Bool global_negative = -1;
static _Bool global_zero = 0;
static _Bool global_float = 1.5;
static _Bool global_array[3] = {256, 0, -1};

struct bool_fields {
    _Bool first;
    _Bool second;
    unsigned char tail;
};
static struct bool_fields global_record = {256, 0, 0x5A};

struct mixed_float_bool {
    double value;
    _Bool flag;
    unsigned char tail;
};
static struct mixed_float_bool global_mixed = {1.5, 256, 0xA5};

int main(void) {
    int target = 7;
    int *pointer = &target;
    int *volatile runtime_pointer = &target;

    /* Explicit and implicit conversions of integer constants. */
    _Bool c0 = (_Bool)256;
    _Bool c1 = (_Bool)0;
    _Bool c2 = (_Bool)(0 - 1);
    _Bool c3 = 256;
    _Bool c4 = 0;
    _Bool c5 = -1;
    _Bool c6 = 1000;
    CHECK((int)c0 == 1, 1);
    CHECK((int)c1 == 0, 2);
    CHECK((int)c2 == 1, 3);
    CHECK((int)c3 == 1, 4);
    CHECK((int)c4 == 0, 5);
    CHECK((int)c5 == 1, 6);
    CHECK((int)c6 == 1, 7);

    /* Runtime integers: explicit cast and implicit conversion. */
    int x256 = rt_int(256);
    int x0 = rt_int(0);
    int xneg = rt_int(0 - 1);
    int xodd = rt_int(255);
    int xeven = rt_int(254);
    _Bool r0 = (_Bool)x256;
    _Bool r1 = (_Bool)x0;
    _Bool r2 = (_Bool)xneg;
    _Bool r3 = x256;
    _Bool r4 = x0;
    _Bool r5 = xneg;
    _Bool r6 = (_Bool)xodd;
    _Bool r7 = (_Bool)xeven;
    _Bool r8 = x256 & 0x100;
    CHECK((int)r0 == 1, 8);
    CHECK((int)r1 == 0, 9);
    CHECK((int)r2 == 1, 10);
    CHECK((int)r3 == 1, 11);
    CHECK((int)r4 == 0, 12);
    CHECK((int)r5 == 1, 13);
    CHECK((int)r6 == 1, 14);
    CHECK((int)r7 == 1, 15);
    CHECK((int)r8 == 1, 16);

    /* Wider integers: long and, where present, long long. */
    long l256 = rt_long(256);
    long lzero = rt_long(0);
    _Bool lb0 = (_Bool)l256;
    _Bool lb1 = (_Bool)lzero;
    _Bool lb2 = l256;
    CHECK((int)lb0 == 1, 17);
    CHECK((int)lb1 == 0, 18);
    CHECK((int)lb2 == 1, 19);
#if CHECK_LONG_LONG
    volatile long long vlonglong;
    vlonglong = 0x100000000LL;
    _Bool ll0 = (_Bool)vlonglong;
    _Bool ll1 = vlonglong;
    vlonglong = 0;
    _Bool ll2 = (_Bool)vlonglong;
    CHECK((int)ll0 == 1, 20);
    CHECK((int)ll1 == 1, 21);
    CHECK((int)ll2 == 0, 22);
#endif

    /* Pointers: null is false, any object address is true. */
    _Bool p0 = pointer;
    _Bool p1 = (_Bool)pointer;
    _Bool p2 = runtime_pointer;
    int *null_pointer = 0;
    _Bool p3 = null_pointer;
    _Bool p4 = (_Bool)(int *)0;
    _Bool p5 = (_Bool)pointer;
    CHECK((int)p0 == 1, 23);
    CHECK((int)p1 == 1, 24);
    CHECK((int)p2 == 1, 25);
    CHECK((int)p3 == 0, 26);
    CHECK((int)p4 == 0, 27);
    CHECK((int)p5 == 1, 28);

    /* Floating scalars: zero and -0.0 false, everything else true, NaN true. */
    _Bool f0 = (_Bool)0.0;
    _Bool f1 = (_Bool)1.5;
    _Bool f2 = (_Bool)(0.0 - 2.5);
    _Bool f3 = 0.0;
    _Bool f4 = 1.5;
    double dzero = rt_double(0.0);
    double done = rt_double(1.5);
    double dnegzero = rt_double(0.0 - 0.0);
    double dnan = rt_double(0.0) / rt_double(0.0);
    _Bool fd0 = dzero;
    _Bool fd1 = done;
    _Bool fd2 = dnegzero;
    _Bool fd3 = dnan;
    _Bool fd4 = (_Bool)dnan;
    CHECK((int)f0 == 0, 29);
    CHECK((int)f1 == 1, 30);
    CHECK((int)f2 == 1, 31);
    CHECK((int)f3 == 0, 32);
    CHECK((int)f4 == 1, 33);
    CHECK((int)fd0 == 0, 34);
    CHECK((int)fd1 == 1, 35);
    CHECK((int)fd2 == 0, 36);
    CHECK((int)fd3 == 1, 37);
    CHECK((int)fd4 == 1, 38);

    /* Logical not and conditions on floating scalars use the same truth test. */
    _Bool not_zero = !rt_double(0.0);
    _Bool not_one = !rt_double(1.5);
    _Bool not_nan = !dnan;
    int condition_zero = 0;
    int condition_one = 0;
    if (rt_double(0.0)) {
        condition_zero = 1;
    }
    if (rt_double(1.5)) {
        condition_one = 1;
    }
    CHECK((int)not_zero == 1, 39);
    CHECK((int)not_one == 0, 40);
    CHECK((int)not_nan == 0, 81);
    CHECK(condition_zero == 0, 41);
    CHECK(condition_one == 1, 42);

    /* Bool memory: local array, struct fields, globals and mixed aggregates. */
    _Bool flags[3];
    flags[0] = (_Bool)256;
    flags[1] = (_Bool)0;
    flags[2] = (_Bool)x256;
    CHECK((int)flags[0] == 1, 43);
    CHECK((int)flags[1] == 0, 44);
    CHECK((int)flags[2] == 1, 45);
    struct bool_fields fields;
    fields.first = (_Bool)256;
    fields.second = (_Bool)0;
    fields.tail = 0xAB;
    CHECK((int)fields.first == 1, 46);
    CHECK((int)fields.second == 0, 47);
    CHECK(fields.tail == 0xAB, 48);
    CHECK((int)global_cast == 1, 49);
    CHECK((int)global_implicit == 1, 50);
    CHECK((int)global_negative == 1, 51);
    CHECK((int)global_zero == 0, 52);
    CHECK((int)global_float == 1, 53);
    CHECK((int)global_array[0] == 1, 54);
    CHECK((int)global_array[1] == 0, 55);
    CHECK((int)global_array[2] == 1, 56);
    CHECK((int)global_record.first == 1, 57);
    CHECK((int)global_record.second == 0, 58);
    CHECK(global_record.tail == 0x5A, 59);
    CHECK((int)global_mixed.flag == 1, 60);
    CHECK(global_mixed.tail == 0xA5, 61);
    CHECK(sizeof(_Bool) == 1, 62);
    CHECK(sizeof(struct bool_fields) == 3, 63);

    static _Bool static_local = 256;
    CHECK((int)static_local == 1, 64);
    _Bool local_array[3] = {256, 0, -1};
    CHECK((int)local_array[0] == 1, 65);
    CHECK((int)local_array[1] == 0, 66);
    CHECK((int)local_array[2] == 1, 67);
    struct bool_fields local_record = {256, 0, 0xC3};
    CHECK((int)local_record.first == 1, 68);
    CHECK((int)local_record.second == 0, 69);
    CHECK(local_record.tail == 0xC3, 70);
    static _Bool runtime_static = 0;
    runtime_static = rt_int(256);
    CHECK((int)runtime_static == 1, 71);

    /* Comparisons, logical operators and ternary values converted to bool. */
    _Bool q0 = (x256 != 0);
    _Bool q1 = (x256 == 0);
    _Bool q2 = !x256;
    _Bool q3 = x256 ? 1 : 0;
    _Bool q4 = (x256, 0);
    _Bool q5 = xeven & 1;
    CHECK((int)q0 == 1, 72);
    CHECK((int)q1 == 0, 73);
    CHECK((int)q2 == 0, 74);
    CHECK((int)q3 == 1, 75);
    CHECK((int)q4 == 0, 76);
    CHECK((int)q5 == 0, 77);

    /* Compound assignment on bool converts the result back to bool. */
    _Bool compound = 1;
    compound += 1;
    CHECK((int)compound == 1, 78);
    compound = 1;
    compound -= 2;
    CHECK((int)compound == 1, 79);
    compound = 0;
    compound += 2;
    CHECK((int)compound == 1, 80);

    /* Varargs promotion of bool values: direct arguments and converted ones. */
    printf("boolvals %d %d %d %d %d\n", (_Bool)256, (_Bool)0, (int)c0,
           (int)r3, (int)fd3);
    printf("boolpromote %d %d %d %d\n", c0, r3, p0, f1);

    return failures == 0 ? 0 : 1;
}
