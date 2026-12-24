/*
 * KR216 minimal printf family (catalog group "printf", item "printf-minimal").
 *
 * Public symbols are the same as printf_standard.c:
 *   printf, vprintf, fprintf, vfprintf, snprintf, sprintf, vsnprintf,
 *   vsprintf, dprintf, vdprintf
 * Supported conversions are only %d, %i, %u, %x, %X, %s, %c and %%. There is
 * no flag, width, precision or length-modifier parsing and no floating-point
 * conversion. Any other `%` form is emitted literally and consumes no
 * argument, so a call such as printf("%05d", 7) prints `%05d` and a trailing
 * bare `%` prints one `%`. The standard item is the default.
 */
#include <stdarg.h>
#include <stdio.h>

#include "printf_internal.h"

int __krc_file_write(int descriptor, const void *buffer, int count);

static char *minimal_buffer;
static char minimal_discard;
static unsigned int minimal_limit;
static unsigned int minimal_count;
static int minimal_descriptor = -1;
static int minimal_sink_error;

static void minimal_emit(int character) {
    if (minimal_buffer != 0) {
        if (minimal_count < minimal_limit) {
            minimal_buffer[minimal_count] = (char)character;
        }
        minimal_count++;
        return;
    }
    if (minimal_descriptor >= 0) {
        const char byte = (char)character;
        if (__krc_file_write(minimal_descriptor, &byte, 1) < 0) {
            minimal_sink_error = 1;
        }
        minimal_count++;
        return;
    }
    putchar(character);
    minimal_count++;
}

static void minimal_emit_unsigned(unsigned int value, unsigned int base,
                                  int uppercase) {
    char digits[6];
    unsigned int count = 0;
    if (value == 0) {
        digits[count++] = '0';
    }
    while (value != 0) {
        const unsigned int digit = value % base;
        digits[count++] = (char)(digit < 10u
                                     ? '0' + digit
                                     : (uppercase ? 'A' : 'a') + digit - 10u);
        value /= base;
    }
    while (count > 0) {
        count--;
        minimal_emit(digits[count]);
    }
}

static void minimal_emit_signed(int value) {
    unsigned int magnitude;
    if (value < 0) {
        minimal_emit('-');
        magnitude = 0u - (unsigned int)value;
    } else {
        magnitude = (unsigned int)value;
    }
    minimal_emit_unsigned(magnitude, 10u, 0);
}

static const char minimal_null_text[] = {'(', 'n', 'u', 'l', 'l', ')', 0};

static void minimal_emit_text(const char *text) {
    if (text == 0) {
        text = minimal_null_text;
    }
    while (*text != 0) {
        minimal_emit(*text);
        text++;
    }
}

static int minimal_format(const char *format, va_list arguments) {
    const char *cursor = format;
    while (*cursor != 0) {
        if (*cursor != '%') {
            minimal_emit(*cursor);
            cursor++;
            continue;
        }
        cursor++;
        if (*cursor == '%') {
            minimal_emit('%');
            cursor++;
            continue;
        }
        if (*cursor == 'd' || *cursor == 'i') {
            minimal_emit_signed(va_arg(arguments, int));
            cursor++;
            continue;
        }
        if (*cursor == 'u') {
            minimal_emit_unsigned(va_arg(arguments, unsigned int), 10u, 0);
            cursor++;
            continue;
        }
        if (*cursor == 'x' || *cursor == 'X') {
            minimal_emit_unsigned(va_arg(arguments, unsigned int), 16u,
                                  *cursor == 'X');
            cursor++;
            continue;
        }
        if (*cursor == 's') {
            minimal_emit_text(va_arg(arguments, const char *));
            cursor++;
            continue;
        }
        if (*cursor == 'c') {
            minimal_emit(va_arg(arguments, int));
            cursor++;
            continue;
        }
        if (*cursor == 0) {
            minimal_emit('%');
            break;
        }
        /* Unsupported form: emit the '%' and leave the cursor on the next
         * character; the rest of the specifier is copied literally. */
        minimal_emit('%');
    }
    return (int)minimal_count;
}

static int minimal_format_into(char *buffer, unsigned int size, int bounded,
                               const char *format, va_list arguments) {
    char *saved_buffer = minimal_buffer;
    unsigned int saved_limit = minimal_limit;
    unsigned int saved_count = minimal_count;
    int saved_descriptor = minimal_descriptor;
    int saved_error = minimal_sink_error;
    const unsigned int limit =
        bounded ? (size > 0u ? size - 1u : 0u) : 0xFFFFu;
    minimal_limit = limit;
    minimal_buffer = bounded && size == 0u ? &minimal_discard : buffer;
    minimal_descriptor = -1;
    minimal_count = 0;
    minimal_sink_error = 0;
    const int written = minimal_format(format, arguments);
    const unsigned int count = minimal_count;
    minimal_buffer = saved_buffer;
    minimal_limit = saved_limit;
    minimal_count = saved_count;
    minimal_descriptor = saved_descriptor;
    minimal_sink_error = saved_error;
    if (bounded) {
        if (size > 0u) {
            buffer[count < limit ? count : limit] = 0;
        }
    } else if (count < limit) {
        buffer[count] = 0;
    }
    return written;
}

static int minimal_format_sink(int descriptor, const char *format,
                               va_list arguments) {
    char *saved_buffer = minimal_buffer;
    unsigned int saved_limit = minimal_limit;
    unsigned int saved_count = minimal_count;
    int saved_descriptor = minimal_descriptor;
    int saved_error = minimal_sink_error;
    minimal_buffer = 0;
    minimal_limit = 0;
    minimal_descriptor = descriptor;
    minimal_count = 0;
    minimal_sink_error = 0;
    const int written = minimal_format(format, arguments);
    const int failed = minimal_sink_error;
    minimal_buffer = saved_buffer;
    minimal_limit = saved_limit;
    minimal_count = saved_count;
    minimal_descriptor = saved_descriptor;
    minimal_sink_error = saved_error;
    return failed != 0 ? -1 : written;
}

int vsnprintf(char *buffer, unsigned int size, const char *format,
              va_list arguments) {
    return minimal_format_into(buffer, size, 1, format, arguments);
}

int vsprintf(char *buffer, const char *format, va_list arguments) {
    return minimal_format_into(buffer, 0u, 0, format, arguments);
}

int snprintf(char *buffer, unsigned int size, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = minimal_format_into(buffer, size, 1, format, arguments);
    va_end(arguments);
    return written;
}

int sprintf(char *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = minimal_format_into(buffer, 0u, 0, format, arguments);
    va_end(arguments);
    return written;
}

int vprintf(const char *format, va_list arguments) {
    return minimal_format_sink(-1, format, arguments);
}

int printf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = minimal_format_sink(-1, format, arguments);
    va_end(arguments);
    return written;
}

int vdprintf(int descriptor, const char *format, va_list arguments) {
    return minimal_format_sink(descriptor, format, arguments);
}

int dprintf(int descriptor, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = minimal_format_sink(descriptor, format, arguments);
    va_end(arguments);
    return written;
}

int vfprintf(struct FILE *stream, const char *format, va_list arguments) {
    if (stream == 0) {
        return minimal_format_sink(-1, format, arguments);
    }
    const int written =
        minimal_format_sink(stream->descriptor, format, arguments);
    if (written < 0) {
        stream->error = 1;
    }
    return written;
}

int fprintf(struct FILE *stream, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vfprintf(stream, format, arguments);
    va_end(arguments);
    return written;
}
