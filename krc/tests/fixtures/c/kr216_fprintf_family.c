/*
 * KR216 fprintf family: fprintf, vfprintf and vprintf (G-241).
 *
 * KR216 exposes only the display console. stdout/stderr both name that console
 * and there are no open FILE streams, so fprintf/vfprintf send their output to
 * the display and ignore the FILE pointer. dprintf/vdprintf remain outside the
 * subset. The transcript is:
 *   f=[42]
 *   vf=[ok]
 *   v=[x]
 *   e=[7]
 *   ret=7,8,6,6
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int call_vprintf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vprintf(format, arguments);
    va_end(arguments);
    return written;
}

static int call_vfprintf(FILE *stream, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vfprintf(stream, format, arguments);
    va_end(arguments);
    return written;
}

int main(void) {
    const int r1 = fprintf(stdout, "f=[%d]\n", 42);
    const int r2 = call_vfprintf(stdout, "vf=[%s]\n", "ok");
    const int r3 = call_vprintf("v=[%c]\n", 'x');
    const int r4 = fprintf(stderr, "e=[%u]\n", 7u);
    if (r1 != (int)strlen("f=[42]\n") || r2 != (int)strlen("vf=[ok]\n") ||
        r3 != (int)strlen("v=[x]\n") || r4 != (int)strlen("e=[7]\n")) {
        return 1;
    }
    if (printf("ret=%d,%d,%d,%d\n", r1, r2, r3, r4) !=
        (int)strlen("ret=7,8,6,6\n")) {
        return 2;
    }
    return 0;
}
