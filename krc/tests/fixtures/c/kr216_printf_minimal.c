/*
 * KR216 minimal printf runtime unit (catalog printf group, item
 * printf-minimal). Only %d, %i, %u, %x, %X, %s, %c and %% are interpreted.
 * Everything else is literal and consumes no argument, including flags,
 * width, precision, length modifiers and floating conversions. The public
 * printf family entry points are all available.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int call_vsnprintf(char *buffer, unsigned int size, const char *format,
                          ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
    return written;
}

static int call_vsprintf(char *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vsprintf(buffer, format, arguments);
    va_end(arguments);
    return written;
}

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
    if (printf("min=[%d][%i][%u][%x][%X][%s][%c][%%]\n", -42, 7, 65535u, 255u,
               255u, "ok", 'z') !=
        (int)strlen("min=[-42][7][65535][ff][FF][ok][z][%]\n")) {
        return 1;
    }
    if (printf("edge=[%d][%i][%u]\n", -32767 - 1, 32767, 65535u) !=
        (int)strlen("edge=[-32768][32767][65535]\n")) {
        return 2;
    }
    /* Unsupported forms are literal and consume no argument. */
    if (printf("lit=[%f][%e][%g][%a][%o][%p][%ld][%llu]\n") !=
        (int)strlen("lit=[%f][%e][%g][%a][%o][%p][%ld][%llu]\n")) {
        return 3;
    }
    if (printf("lit2=[%5d][%.2d][%#x][% d][%+d][%*d]\n") !=
        (int)strlen("lit2=[%5d][%.2d][%#x][% d][%+d][%*d]\n")) {
        return 4;
    }
    if (printf("snlit=[%05d][%ld][%s]\n", "q") !=
        (int)strlen("snlit=[%05d][%ld][q]\n")) {
        return 5;
    }
    if (printf("tail%") != (int)strlen("tail%")) {
        return 6;
    }
    printf("\n");
    char buffer[32];
    int written = snprintf(buffer, sizeof buffer, "s=%d,%s,%%", 7, "ok");
    if (written != (int)strlen("s=7,ok,%") ||
        strcmp(buffer, "s=7,ok,%") != 0) {
        return 7;
    }
    printf("sn=[%s] ret=%d\n", buffer, written);
    written = snprintf(buffer, 6, "%s", "abcdefgh");
    if (written != 8 || strcmp(buffer, "abcde") != 0) {
        return 8;
    }
    written = call_vsnprintf(buffer, sizeof buffer, "v=%d,%s,%%", 9, "hi");
    if (written != (int)strlen("v=9,hi,%") || strcmp(buffer, "v=9,hi,%") != 0) {
        return 9;
    }
    written = sprintf(buffer, "sp=%x,%X", 255u, 255u);
    if (written != (int)strlen("sp=ff,FF") || strcmp(buffer, "sp=ff,FF") != 0) {
        return 10;
    }
    written = call_vsprintf(buffer, "vsp=%c,%s", 'k', "ok");
    if (written != (int)strlen("vsp=k,ok") || strcmp(buffer, "vsp=k,ok") != 0) {
        return 11;
    }
    if (fprintf(stdout, "f=[%d]\n", 42) != (int)strlen("f=[42]\n") ||
        call_vfprintf(stdout, "vf=[%s]\n", "ok") !=
            (int)strlen("vf=[ok]\n") ||
        call_vprintf("v=[%c]\n", 'x') != (int)strlen("v=[x]\n")) {
        return 12;
    }
    /* Keep the descriptor entry points linked; filesystem execution is
     * covered by the catalog builder and the standard FILE fixture. */
    int (*dprintf_reference)(int, const char *, ...) = dprintf;
    int (*vdprintf_reference)(int, const char *, char *) = vdprintf;
    if (dprintf_reference == 0 || vdprintf_reference == 0) {
        return 13;
    }
    printf("ok\n");
    return 0;
}
