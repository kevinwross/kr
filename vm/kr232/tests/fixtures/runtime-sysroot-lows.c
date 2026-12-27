/* RT-03 sysroot Low sweep: limits/stdint macros per target, va_copy, HUGE_VAL,
 * and the assert.h macro shape. (The failing-assert text is a separate row.)
 * Prints "sysroot lows ok" and returns 0 when every check holds. */
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#if defined(__kr216__)
#if SIZE_MAX != 65535U || PTRDIFF_MAX != 32767 || PTRDIFF_MIN != (-32767 - 1)
#error "KR216 SIZE_MAX/PTRDIFF limits do not match the profile"
#endif
#elif defined(__kr64__)
#if SIZE_MAX != 18446744073709551615UL || PTRDIFF_MAX != 9223372036854775807L
#error "KR64 SIZE_MAX/PTRDIFF limits do not match the profile"
#endif
#else
#if SIZE_MAX != 4294967295U || PTRDIFF_MAX != 2147483647L || PTRDIFF_MIN != (-2147483647L - 1)
#error "KR32/KR232 SIZE_MAX/PTRDIFF limits do not match the profile"
#endif
#endif

#if __STDC_VERSION__ >= 201112L
#if SIZE_MAX < 65535U
#error "SIZE_MAX is not visible from <stdint.h>"
#endif
#endif

static int sum_twice(int count, ...) {
    va_list original;
    va_start(original, count);
    va_list copy;
    va_copy(copy, original);
    int first = 0;
    int second = 0;
    for (int index = 0; index < count; index++) {
        first += va_arg(original, int);
    }
    for (int index = 0; index < count; index++) {
        second += va_arg(copy, int);
    }
    va_end(original);
    va_end(copy);
    return first == second ? first : -1;
}

int main(void) {
    assert(1);
    if (!(HUGE_VAL > 1e308)) {
        return 1;
    }
    if (!(-HUGE_VAL < -1e308)) {
        return 2;
    }
    if (sum_twice(3, 10, 20, 30) != 60) {
        return 3;
    }
    printf("sysroot lows ok\n");
    return 0;
}
