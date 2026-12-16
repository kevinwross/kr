/*
 * Floating scalar constant expressions in C integer constant contexts.
 * Sema must fold a floating constant used directly in a cast to an integer
 * type, and comparisons/arithmetic over those results, so a _Static_assert,
 * enum constant, array bound or case label sees the value the executable
 * conversion produces. The reported reproducer was
 * `_Static_assert((_Bool)0.0 == 0)`, which Sema rejected as "not an integer
 * constant expression" while `(_Bool)0.0` folded and ran in executable code.
 *
 * The checks also pin `_Bool` conversion (zero and negative zero false, every
 * other value true, including a fraction and infinity), truncation toward
 * zero, float comparisons and arithmetic, and the float literal suffixes.
 * Negative cases (a non-integer final value, a non-constant operand, division
 * by zero, a NaN arithmetic result, an out-of-range float-to-integer
 * conversion) are rejected and pinned by Sema unit tests.
 *
 * main returns 0 only when every run-time check holds as well, so the same
 * source is meaningful as a link-and-run row on each KR target.
 */

_Static_assert((_Bool)0.0 == 0, "bool of +0.0 is false");
_Static_assert((_Bool)-0.0 == 0, "bool of -0.0 is false");
_Static_assert((_Bool)1.5 == 1, "bool of 1.5 is true");
_Static_assert((_Bool)0.5 == 1, "bool of a nonzero fraction is true");
_Static_assert((_Bool)-1.5 == 1, "bool of a negative nonzero is true");
_Static_assert(!(_Bool)0.0, "logical not of a false float conversion");
_Static_assert((_Bool)0.0 == 0 && (_Bool)1.5 == 1, "bool conversions combine");

_Static_assert((int)1.5 == 1, "int truncates 1.5 toward zero");
_Static_assert((int)-1.5 == -1, "int truncates -1.5 toward zero");
_Static_assert((int)2.999 == 2, "int discards the fraction");
_Static_assert((int)0.0 == 0, "int of zero");
_Static_assert((long)1.5 == 1, "long conversion of a float constant");
_Static_assert((signed char)-1.5 == -1, "signed char conversion of a float");
_Static_assert((unsigned)1.5 == 1, "unsigned conversion of a float");

_Static_assert((_Bool)(0.0 + 1.0) == 1, "bool of float addition");
_Static_assert((_Bool)(0.5 + 0.5 - 1.0) == 0, "bool of a zero float expression");
_Static_assert((_Bool)(1.0 / 0.25) == 1, "bool of float division");
_Static_assert((_Bool)(0.0 / 0.25) == 0, "bool of zero float division");
_Static_assert((_Bool)(2.0 * 0.0) == 0, "bool of a zero float product");
_Static_assert((int)(1.5 + 2.25) == 3, "int of a float sum");
_Static_assert((int)(1.5 * 2.0) == 3, "int of a float product");
_Static_assert((int)(1.5 / 0.5) == 3, "int of a float quotient");

_Static_assert(0.0 == 0.0, "zero equals zero");
_Static_assert(0.0 == -0.0, "zero equals negative zero");
_Static_assert(1.5 == 1.5, "equal float constants");
_Static_assert(1.5 != 2.5, "unequal float constants");
_Static_assert(1.5 < 2.5, "less than");
_Static_assert(1.5 <= 1.5, "less than or equal");
_Static_assert(2.5 > 1.5, "greater than");
_Static_assert(2.5 >= 2.5, "greater than or equal");
_Static_assert(2 == 2.0, "integer and float compare by value");
_Static_assert(2 < 2.5, "integer converted to float for comparison");
_Static_assert(2.0 > 1, "float compared with an integer");
_Static_assert(0.1 + 0.2 != 0.3, "double arithmetic keeps binary64 precision");
_Static_assert(-1.5 < 0.0 && +1.5 > 0.0, "unary signs on float constants");
_Static_assert(!0.0 && !(0.0 && 1.5), "logical not and and on floats");
_Static_assert(0.0 || 1.5, "logical or on floats");
_Static_assert((1.5 ? 3 : 4) == 3, "float condition selects the true branch");
_Static_assert((0.0 ? 3 : 4) == 4, "zero float condition selects the false branch");
_Static_assert((_Bool)(1.5 > 0.5) == 1, "bool of a float comparison");
_Static_assert((double)1 / 2 == 0.5, "a cast to double makes the division floating");
_Static_assert((float)1.5 == 1.5, "cast to float keeps an exact value");
_Static_assert((int)(float)2.75 == 2, "nested float casts truncate once");
_Static_assert((int)1.5f == 1, "float-suffixed literal cast to int");
_Static_assert((int)1.5L == 1, "long-double-suffixed literal cast to int");
_Static_assert((_Bool)1e400 == 1, "out-of-range literal is an infinity, nonzero");
_Static_assert(1e400 > 0 && -1e400 < 0, "infinities compare with the right signs");

enum FloatBoolConstant {
    FloatBoolFalse = (_Bool)0.0,
    FloatBoolTrue = (_Bool)1.5,
    FloatIntTruncated = (int)2.5
};
_Static_assert(FloatBoolFalse == 0, "enum constant folds a bool cast");
_Static_assert(FloatBoolTrue == 1, "enum constant folds a true bool cast");
_Static_assert(FloatIntTruncated == 2, "enum constant folds an int cast");

static char float_constant_bound[(_Bool)0.0 == 0 ? 1 : 2];
_Static_assert(sizeof(float_constant_bound) == 1,
               "array bound folds a bool cast and a comparison");

static _Bool global_bool_false = (_Bool)0.0;
static _Bool global_bool_true = (_Bool)1.5;
static int global_int_truncated = (int)2.5;

int main(void) {
    _Bool local_false = (_Bool)0.0;
    _Bool local_true = (_Bool)1.5;
    int local_truncated = (int)2.5;
    if (local_false || !local_true || local_truncated != 2) {
        return 1;
    }
    if (global_bool_false || !global_bool_true || global_int_truncated != 2) {
        return 2;
    }
    if (FloatBoolFalse != 0 || FloatBoolTrue != 1 || FloatIntTruncated != 2) {
        return 3;
    }
    if (sizeof(float_constant_bound) != 1) {
        return 4;
    }
    int selector = 2;
    switch (selector) {
    case (int)2.5:
        break;
    default:
        return 5;
    }
    return 0;
}
