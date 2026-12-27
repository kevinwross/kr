#ifndef KRC_MATH_H
#define KRC_MATH_H

#define M_PI 3.14159265358979323846
#define M_E 2.71828182845904523536
/* A floating literal that rounds to +infinity, rather than a zero divide: the
   constant is usable at file scope and in constant expressions on every
   profile with double. */
#define HUGE_VAL (1e309)

/* The IP16 profile has no floating-point type, so these declarations are
 * absent there and naming one is diagnosed. */
#ifndef __kr16__
double fabs(double value);
double fmin(double left, double right);
double fmax(double left, double right);
double sqrt(double value);
double floor(double value);
double ceil(double value);
#endif

#endif
