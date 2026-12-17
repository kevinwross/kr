// The data half of nonfoldable_float_semantics.c. This TU defines no `main`,
// so nothing here runs a runtime global initializer: every floating constant
// expression below must already be folded into the object's data image. The
// old IRGen evaluator understood only literals, unary signs and casts, so
// `0.5 + 1.25`, a conditional, arithmetic over casts and `1e400` fell back to
// `__krc_init_globals` (which only the TU defining main runs) or hung.
//
// `float` is binary32 on KR32/KR216 and binary64 on KR232, so checks compare
// values converted to int or compare against an integer/double value.

#include <stdio.h>

double d_add = 0.5 + 1.25;
double d_div = 1.0 / 4.0;
double d_cond = (2.0 > 1.0) ? 2.5 : 3.5;
double d_neg = -(1.5 + 2.25);
double d_cast = (double)1.5f + 2.25;
double d_expr = (1.5 + 2.25) * (4.0 - 2.0) / 1.5;
float f_add = 0.5f + 1.25f;
double d_inf = 1e400;
double d_ninf = -1e400;
float f_inf = 1e400f;

int probe_nonfoldable_floats(void) {
    int status = 0;
    if ((int)d_add != 1 || d_add != 1.75) status |= 1;
    if (d_div != 0.25) status |= 2;
    if (d_cond != 2.5) status |= 4;
    if (d_neg != -3.75) status |= 8;
    if ((int)d_cast != 3 || d_cast != 3.75) status |= 16;
    if ((int)d_expr != 5 || d_expr != 5.0) status |= 32;
    if ((int)f_add != 1 || f_add != 1.75f) status |= 64;
    if (!(d_inf > 0.0)) status |= 128;
    if (!(d_ninf < 0.0)) status |= 256;
    if (!(f_inf > 0.0f)) status |= 512;
    printf("fexpr %d %d %d %d %d\n", (int)d_add, (int)f_add, (int)d_cond,
           (int)d_expr,
           (d_inf > 0.0 && d_ninf < 0.0 && f_inf > 0.0f) ? 1 : 0);
    return status;
}
