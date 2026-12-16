/*
 * C++ conversions to bool on the KR machines. `bool b = x` and
 * `static_cast<bool>(x)` are truth tests: false for zero, a null pointer and
 * either sign of zero, true for every other value, including NaN. The bug this
 * pins lowered the conversion to a truncation of bit 0, so bool(256) was false.
 *
 * Covers integer, pointer and floating operands, constants and runtime values,
 * function arguments and returns, bool memory (locals, globals, arrays,
 * structs and mixed aggregates), logical not, compound assignment and varargs.
 * A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stdio.h>

static int failures;
static void check(bool condition, int id) {
    if (!condition) {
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
static volatile double vdouble;
static double rt_double(double value) {
    vdouble = value;
    return vdouble;
}

static bool from_int(int value) { return value; }
static bool from_pointer(int *value) { return value; }
static bool from_double(double value) { return value; }
static bool take_bool(bool value) { return value; }

static_assert((bool)256, "bool cast constant 256");
static_assert(!(bool)0, "bool cast constant 0");
static_assert((bool)-1, "bool cast constant -1");
static_assert((bool)(1 + 1), "bool cast folded expression");
static_assert(!(bool)(0 * 5), "bool cast folded zero");
static_assert(static_cast<bool>(256), "static_cast bool constant");
static_assert((bool)0.0 == false, "bool cast of a zero float constant");
static_assert((bool)1.5, "bool cast of a nonzero float constant");
static_assert(bool(256), "functional bool cast of 256");
static_assert(!bool(0), "functional bool cast of 0");
static_assert(bool(0.0) == false, "functional bool cast of 0.0");

static bool global_cast = (bool)256;
static bool global_implicit = 256;
static bool global_negative = -1;
static bool global_zero = 0;
static bool global_float = 1.5;
static bool global_array[3] = {256, 0, -1};

struct bool_fields {
    bool first;
    bool second;
    unsigned char tail;
};
static bool_fields global_record = {256, 0, 0x5A};

struct mixed_float_bool {
    double value;
    bool flag;
    unsigned char tail;
};
static mixed_float_bool global_mixed = {1.5, 256, 0xA5};

int main() {
    int target = 7;
    int *pointer = &target;
    int *null_pointer = nullptr;

    bool c0 = (bool)256;
    bool c1 = (bool)0;
    bool c2 = (bool)(0 - 1);
    bool c3 = 256;
    bool c4 = 0;
    bool c5 = -1;
    bool c6 = static_cast<bool>(256);
    CHECK(c0, 1);
    CHECK(!c1, 2);
    CHECK(c2, 3);
    CHECK(c3, 4);
    CHECK(!c4, 5);
    CHECK(c5, 6);
    CHECK(c6, 7);

    int x256 = rt_int(256);
    int x0 = rt_int(0);
    int xneg = rt_int(0 - 1);
    bool r0 = static_cast<bool>(x256);
    bool r1 = static_cast<bool>(x0);
    bool r2 = x256;
    bool r3 = x0;
    bool r4 = xneg;
    CHECK(r0, 8);
    CHECK(!r1, 9);
    CHECK(r2, 10);
    CHECK(!r3, 11);
    CHECK(r4, 12);

    bool p0 = pointer;
    bool p1 = (bool)pointer;
    bool p2 = static_cast<bool>(pointer);
    bool p3 = null_pointer;
    bool p4 = (bool)null_pointer;
    bool p5 = from_pointer(pointer);
    bool p6 = from_pointer(null_pointer);
    CHECK(p0, 13);
    CHECK(p1, 14);
    CHECK(p2, 15);
    CHECK(!p3, 16);
    CHECK(!p4, 17);
    CHECK(p5, 18);
    CHECK(!p6, 19);

    bool f0 = (bool)0.0;
    bool f1 = (bool)1.5;
    bool f2 = (bool)(0.0 - 2.5);
    bool f3 = 0.0;
    bool f4 = 1.5;
    double d0 = rt_double(0.0);
    double d1 = rt_double(1.5);
    double dnan = rt_double(0.0) / rt_double(0.0);
    bool fd0 = d0;
    bool fd1 = d1;
    bool fd2 = static_cast<bool>(d0);
    bool fd3 = static_cast<bool>(dnan);
    bool fd4 = from_double(dnan);
    bool not_zero = !rt_double(0.0);
    bool not_one = !rt_double(1.5);
    CHECK(!f0, 20);
    CHECK(f1, 21);
    CHECK(f2, 22);
    CHECK(!f3, 23);
    CHECK(f4, 24);
    CHECK(!fd0, 25);
    CHECK(fd1, 26);
    CHECK(!fd2, 27);
    CHECK(fd3, 28);
    CHECK(fd4, 29);
    CHECK(not_zero, 30);
    CHECK(!not_one, 31);

    bool flags[3];
    flags[0] = (bool)256;
    flags[1] = (bool)0;
    flags[2] = x256;
    CHECK(flags[0], 32);
    CHECK(!flags[1], 33);
    CHECK(flags[2], 34);
    bool_fields fields;
    fields.first = (bool)256;
    fields.second = (bool)0;
    fields.tail = 0xAB;
    CHECK(fields.first, 35);
    CHECK(!fields.second, 36);
    CHECK(fields.tail == 0xAB, 37);
    CHECK(global_cast, 38);
    CHECK(global_implicit, 39);
    CHECK(global_negative, 40);
    CHECK(!global_zero, 41);
    CHECK(global_float, 42);
    CHECK(global_array[0], 43);
    CHECK(!global_array[1], 44);
    CHECK(global_array[2], 45);
    CHECK(global_record.first, 46);
    CHECK(!global_record.second, 47);
    CHECK(global_record.tail == 0x5A, 48);
    CHECK(global_mixed.flag, 49);
    CHECK(global_mixed.tail == 0xA5, 50);
    CHECK(sizeof(bool) == 1, 51);
    CHECK(sizeof(bool_fields) == 3, 52);

    static bool static_local = 256;
    CHECK(static_local, 53);
    bool local_array[3] = {256, 0, -1};
    CHECK(local_array[0], 54);
    CHECK(!local_array[1], 55);
    CHECK(local_array[2], 56);
    bool_fields local_record = {256, 0, 0xC3};
    CHECK(local_record.first, 57);
    CHECK(!local_record.second, 58);
    CHECK(local_record.tail == 0xC3, 59);

    CHECK(from_int(256), 60);
    CHECK(!from_int(0), 61);
    CHECK(from_int(-1), 62);
    CHECK(take_bool(x256), 63);
    CHECK(!take_bool(x0), 64);

    bool compound = true;
    compound += 1;
    CHECK(compound, 65);
    compound = true;
    compound -= 2;
    CHECK(compound, 66);

    /* The functional-cast spelling `bool(x)` takes the same truth-test path. */
    bool fcast_true = bool(256);
    bool fcast_false = bool(0);
    bool fcast_zero = bool(0.0);
    bool fcast_fraction = bool(0.5);
    bool fcast_runtime = bool(rt_int(256));
    bool fcast_pointer = bool(pointer);
    CHECK(fcast_true, 82);
    CHECK(!fcast_false, 83);
    CHECK(!fcast_zero, 84);
    CHECK(fcast_fraction, 85);
    CHECK(fcast_runtime, 86);
    CHECK(fcast_pointer, 87);
    CHECK(bool(rt_int(0)) == false, 88);

    printf("cppbool %d %d %d %d %d\n", (int)c0, (int)c1, (int)r0,
           (int)p0, (int)fd3);
    printf("cppboolpromote %d %d %d %d\n", c0, r2, p0, f1);

    return failures == 0 ? 0 : 1;
}
