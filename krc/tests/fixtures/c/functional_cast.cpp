/*
 * C++ functional-cast syntax for scalar type names on the KR machines.
 * `bool(x)` used to be rejected by the parser ("expected expression"), so the
 * bool fixture had to spell `static_cast<bool>` or rely on an implicit
 * conversion. The same applies to the other single-token simple-type-specifiers
 * (`int(x)`, `double(x)`, `char(x)`, ...) and their value-initialising `T()`
 * form. The cast has the normal conversion semantics: bool is a truth test
 * (nonzero including NaN, false for zero and either sign of zero, not a
 * truncation of bit 0), and the numeric casts convert by value.
 *
 * Constant and run-time operands, return/argument positions, conditions,
 * nested casts and static_assert are covered. A failure returns its check id.
 */

typedef unsigned int word;
typedef double real;
typedef bool truth;

static int failed;
static void check(bool condition, int id) {
    if (!condition && failed == 0) {
        failed = id;
    }
}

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

static bool to_bool(int value) { return bool(value); }
static int to_int(double value) { return int(value); }
static double to_double(int value) { return double(value); }

static_assert(bool(256), "functional bool cast of 256 is true");
static_assert(!bool(0), "functional bool cast of 0 is false");
static_assert(bool(-1), "functional bool cast of -1 is true");
static_assert(bool(0.0) == false, "functional bool cast of 0.0 is false");
static_assert(bool(0.5), "functional bool cast of 0.5 is true");
static_assert(bool(-0.5), "functional bool cast of -0.5 is true");
static_assert(bool(1.5), "functional bool cast of 1.5 is true");
static_assert(bool((int *)0) == false, "functional bool cast of a null pointer");
static_assert(bool(256) + bool(0) == 1, "functional bool casts promote as ints");
static_assert(bool(int(256)), "nested functional cast");
static_assert(int(2.9) == 2, "functional int cast truncates toward zero");
static_assert(int(-2.9) == -2, "functional int cast of a negative value");
static_assert(int(double(2.5)) == 2, "nested functional float cast");
static_assert(double(3) == 3.0, "functional double cast of an integer");
static_assert(float(1.5f) == 1.5f, "functional float cast");
static_assert(char(65) == 'A', "functional char cast");
static_assert(short(3) == 3, "functional short cast");
static_assert(long(4) == 4, "functional long cast");
static_assert(signed(-1) == -1, "functional signed cast");
static_assert(unsigned(0) == 0u, "functional unsigned cast");
static_assert(bool() == false, "value-initialised bool is false");
static_assert(int() == 0, "value-initialised int is zero");
static_assert(double() == 0.0, "value-initialised double is zero");
static_assert(float() == 0.0f, "value-initialised float is zero");
static_assert(char() == 0, "value-initialised char is zero");
static_assert(short() == 0, "value-initialised short is zero");
static_assert(long() == 0, "value-initialised long is zero");
static_assert(signed() == 0, "value-initialised signed is zero");
static_assert(unsigned() == 0u, "value-initialised unsigned is zero");
static_assert(sizeof(bool(256)) == 1, "sizeof of a functional cast is its type");
static_assert(sizeof(int(2.5)) == sizeof(int), "sizeof of an int functional cast");
static_assert(sizeof(int (*)(int)) == sizeof(void (*)(int)),
              "sizeof keeps a function-pointer type");
static_assert(word(3) == 3u, "functional cast through a scalar typedef");
static_assert(real(2) == 2.0, "functional cast through a floating typedef");
static_assert(truth(256), "functional cast through a bool typedef");
static_assert(!truth(0.0), "functional cast through a bool typedef of zero");

static int take_int(int value) { return value; }
static bool take_bool(bool value) { return value; }

int main() {
    int target = 7;
    int *pointer = &target;
    int *null_pointer = nullptr;

    check(bool(256), 1);
    check(!bool(0), 2);
    check(bool(-1), 3);
    check(bool(0x100), 4);
    check(bool(0.0) == false, 5);
    check(bool(0.5), 6);
    check(bool(-0.5), 7);
    check(bool(1.5), 8);
    check(bool(pointer), 9);
    check(!bool(null_pointer), 10);
    check(bool(&target), 11);

    check(bool(rt_int(256)), 12);
    check(!bool(rt_int(0)), 13);
    check(bool(rt_int(-1)), 14);
    check(bool(rt_double(0.0)) == false, 15);
    check(bool(rt_double(1.5)), 16);
    double nan = rt_double(0.0) / rt_double(0.0);
    check(bool(nan), 17);
    double negative_zero = rt_double(-1.0) * rt_double(0.0);
    check(bool(negative_zero) == false, 18);

    check(to_bool(256), 19);
    check(!to_bool(0), 20);
    check(take_bool(bool(256)), 21);
    check(!take_bool(bool(0)), 22);
    check(take_int(int(2.9)) == 2, 23);
    check(to_int(2.9) == 2, 24);
    check(to_int(-2.9) == -2, 25);
    check(to_double(3) == 3.0, 26);

    check(int(2.9) == 2, 27);
    check(int(-2.9) == -2, 28);
    check(int(rt_double(2.9)) == 2, 29);
    check(int(rt_double(-2.9)) == -2, 30);
    check(int(2.5) + int(3.5) == 5, 31);
    check(double(3) == 3.0, 32);
    check(float(1.5f) == 1.5f, 33);
    check(char(65) == 'A', 34);
    check(short(3) == 3, 35);
    check(long(4) == 4, 36);
    check(signed(-1) == -1, 37);
    check(unsigned(0) == 0u, 38);
    check(unsigned(-1) == (unsigned)-1, 39);
    check(int(rt_int(9)) == 9, 40);

    check(bool() == false, 41);
    check(int() == 0, 42);
    check(double() == 0.0, 43);
    check(float() == 0.0f, 44);
    check(char() == 0, 45);
    check(short() == 0, 46);
    check(long() == 0, 47);
    check(signed() == 0, 48);
    check(unsigned() == 0u, 49);

    int local = 3;
    check(int(local) == 3, 50);
    check(int(local + 1.5) == 4, 51);
    check(bool(local) == true, 52);
    check(bool(local - 3) == false, 53);

    int true_branch = 0;
    if (bool(rt_int(256))) {
        true_branch = 1;
    }
    check(true_branch == 1, 54);
    int false_branch = 0;
    if (bool(rt_int(0))) {
        false_branch = 1;
    }
    check(false_branch == 0, 55);
    int zero_branch = 0;
    if constexpr (bool(256)) {
        zero_branch = 1;
    } else {
        zero_branch = 2;
    }
    check(zero_branch == 1, 56);
    check((bool(256) ? 5 : 6) == 5, 57);
    check((bool(0) ? 5 : 6) == 6, 58);
    check((bool(0.0) ? 5 : 6) == 6, 59);
    check((bool(-1.5) ? 5 : 6) == 5, 60);

    word cast_word = word(7);
    real cast_real = real(2);
    truth cast_truth = truth(256);
    check(cast_word == 7u, 61);
    check(cast_real == 2.0, 62);
    check(cast_truth == true, 63);
    check(!truth(rt_int(0)), 64);

    return failed;
}
