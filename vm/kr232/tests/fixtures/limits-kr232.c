/* R2 regression: <limits.h> must describe the KR232 profile, not a 32-bit
 * long-long-capable target. KR232 has 8-bit char, 16-bit short, 32-bit int and
 * long, and no long long type at all (target.cpp long_long_bits = 0).
 *
 * The row compiles this file with krc -fsyntax-only --target=kr232; every wrong
 * value fails the preprocessor here, and the LLONG_* and ULLONG_MAX limits
 * must be absent
 * because spelling them would name a type this target does not have.
 */
#include <limits.h>

#if CHAR_BIT != 8
#error "KR232 CHAR_BIT must be 8"
#endif
#if SCHAR_MIN != (-128)
#error "KR232 SCHAR_MIN must be -128"
#endif
#if SCHAR_MAX != 127
#error "KR232 SCHAR_MAX must be 127"
#endif
#if UCHAR_MAX != 255
#error "KR232 UCHAR_MAX must be 255"
#endif
#if CHAR_MIN != (-128) || CHAR_MAX != 127
#error "KR232 char is signed: CHAR_MIN/CHAR_MAX must be -128/127"
#endif
#if SHRT_MIN != (-32767 - 1) || SHRT_MAX != 32767
#error "KR232 short must be 16 bits"
#endif
#if USHRT_MAX != 65535
#error "KR232 USHRT_MAX must be 65535"
#endif
#if INT_MIN != (-2147483647 - 1) || INT_MAX != 2147483647
#error "KR232 int must be 32 bits"
#endif
#if UINT_MAX != 4294967295U
#error "KR232 UINT_MAX must be 4294967295"
#endif
#if LONG_MIN != (-2147483647L - 1) || LONG_MAX != 2147483647L
#error "KR232 long must be 32 bits"
#endif
#if ULONG_MAX != 4294967295UL
#error "KR232 ULONG_MAX must be 4294967295"
#endif

#ifdef LLONG_MIN
#error "KR232 has no long long: LLONG_MIN must not be defined"
#endif
#ifdef LLONG_MAX
#error "KR232 has no long long: LLONG_MAX must not be defined"
#endif
#ifdef ULLONG_MAX
#error "KR232 has no long long: ULLONG_MAX must not be defined"
#endif

int limits_kr232_ok(void) {
    return 1;
}
