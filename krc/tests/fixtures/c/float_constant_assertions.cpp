/*
 * Floating scalar constant expressions in C++ constant contexts.
 * C++17 [expr.const] lets a constant expression contain floating literals,
 * arithmetic and comparisons, and static_assert converts its condition to
 * bool; `_Static_assert((_Bool)0.0 == 0)` was the C reproducer for Sema not
 * folding any floating operand. This fixture pins the C++ forms: a bool cast
 * of a floating constant, a float comparison/arithmetic, a direct floating
 * condition, infinities, and the `if constexpr` condition path, which reads
 * the same condition evaluator as static_assert.
 *
 * Negative cases (division by zero, a NaN arithmetic result, a non-constant
 * operand, a failed assertion) are rejected and pinned by Sema unit tests.
 * main returns 0 only when the run-time checks hold too, so the same source
 * links and runs on each KR target.
 */

static_assert((bool)0.0 == false, "bool of +0.0 is false");
static_assert((bool)-0.0 == false, "bool of -0.0 is false");
static_assert((bool)1.5 == true, "bool of 1.5 is true");
static_assert((bool)0.5 == true, "bool of a nonzero fraction is true");
static_assert((bool)-1.5 == true, "bool of a negative nonzero is true");
static_assert(!(bool)0.0, "logical not of a false bool conversion");
static_assert((bool)(0.0 + 1.0), "bool of float addition");
static_assert(!(bool)(0.5 + 0.5 - 1.0), "bool of a zero float expression");
static_assert((bool)(1.0 / 0.25), "bool of float division");
static_assert(!(bool)(0.0 / 0.25), "bool of zero float division");

static_assert((int)1.5 == 1, "int truncates 1.5 toward zero");
static_assert((int)-1.5 == -1, "int truncates -1.5 toward zero");
static_assert((int)2.999 == 2, "int discards the fraction");
static_assert((long)1.5 == 1, "long conversion of a float constant");
static_assert((int)(1.5 + 2.25) == 3, "int of a float sum");
static_assert((double)1 / 2 == 0.5, "a cast to double makes the division floating");

static_assert(0.5, "a nonzero floating condition is true");
static_assert(0.0 == 0.0, "zero equals zero");
static_assert(0.0 == -0.0, "zero equals negative zero");
static_assert(1.5 + 2.5 == 4.0, "float addition");
static_assert(2.5 - 1.5 == 1.0, "float subtraction");
static_assert(0.5 * 0.5 == 0.25, "float multiplication");
static_assert(0.5 / 0.25 == 2.0, "float division");
static_assert(1.5 < 2.5 && 2.5 >= 2.5, "float relational comparisons");
static_assert(2 == 2.0, "integer and float compare by value");
static_assert(0.1 + 0.2 != 0.3, "double arithmetic keeps binary64 precision");
static_assert((float)0.1f == 0.1f, "cast to float keeps a float literal");
static_assert((1.5 ? 3 : 4) == 3, "float condition selects the true branch");
static_assert((0.0 ? 3 : 4) == 4, "zero float condition selects the false branch");
static_assert((bool)1e400, "out-of-range literal is an infinity, nonzero");
static_assert(1e400 > 0 && -1e400 < 0, "infinities compare with the right signs");

// `if constexpr` conditions are contextually converted bool constant
// expressions, so a floating constant is valid there as well.
int constexpr_float_true() {
    if constexpr (0.5) {
        return 1;
    } else {
        return 2;
    }
}

int constexpr_float_false() {
    if constexpr (0.0) {
        return 2;
    } else {
        return 1;
    }
}

int constexpr_float_zero() {
    if constexpr (0.0 + 0.0) {
        return 2;
    } else {
        return 1;
    }
}

int constexpr_float_discard() {
    if constexpr (0.0) {
        static_assert(false, "a discarded float branch is not analysed");
    }
    return 1;
}

static bool global_bool_false = (bool)0.0;
static bool global_bool_true = (bool)1.5;

int main() {
    bool local_false = (bool)0.0;
    bool local_true = (bool)1.5;
    if (local_false || !local_true) {
        return 1;
    }
    if (global_bool_false || !global_bool_true) {
        return 2;
    }
    if (constexpr_float_true() != 1 || constexpr_float_false() != 1 ||
        constexpr_float_zero() != 1 || constexpr_float_discard() != 1) {
        return 3;
    }
    return 0;
}
