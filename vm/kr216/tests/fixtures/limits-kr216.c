/* R2 regression: <limits.h> must describe the KR216 profile. KR216 has 16-bit
 * int and pointer, 32-bit long, and 64-bit long long. The common 32-bit int
 * limits made `x > INT_MAX` silently always false on this target.
 *
 * The row compiles this file with krc -fsyntax-only --target=kr216; every wrong
 * value fails the preprocessor here.
 */
#include <limits.h>

#if CHAR_BIT != 8
#error "KR216 CHAR_BIT must be 8"
#endif
#if SCHAR_MIN != (-128) || SCHAR_MAX != 127
#error "KR216 signed char must be 8 bits"
#endif
#if UCHAR_MAX != 255
#error "KR216 UCHAR_MAX must be 255"
#endif
#if CHAR_MIN != (-128) || CHAR_MAX != 127
#error "KR216 char is signed: CHAR_MIN/CHAR_MAX must be -128/127"
#endif
#if SHRT_MIN != (-32767 - 1) || SHRT_MAX != 32767
#error "KR216 short must be 16 bits"
#endif
#if USHRT_MAX != 65535
#error "KR216 USHRT_MAX must be 65535"
#endif
#if INT_MIN != (-32767 - 1) || INT_MAX != 32767
#error "KR216 int must be 16 bits: INT_MIN/INT_MAX are -32768/32767"
#endif
#if UINT_MAX != 65535U
#error "KR216 UINT_MAX must be 65535"
#endif
#if LONG_MIN != (-2147483647L - 1) || LONG_MAX != 2147483647L
#error "KR216 long must be 32 bits"
#endif
#if ULONG_MAX != 4294967295UL
#error "KR216 ULONG_MAX must be 4294967295"
#endif
#if LLONG_MIN != (-9223372036854775807LL - 1)
#error "KR216 LLONG_MIN must be the 64-bit minimum"
#endif
#if LLONG_MAX != 9223372036854775807LL
#error "KR216 LLONG_MAX must be the 64-bit maximum"
#endif
#if ULLONG_MAX != 18446744073709551615ULL
#error "KR216 ULLONG_MAX must be the 64-bit unsigned maximum"
#endif

int limits_kr216_ok(void) {
    return 1;
}
