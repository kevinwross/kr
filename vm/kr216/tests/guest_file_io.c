/*
 * Guest evidence for the kr216 file API (gaps.md G-021): the C wrappers declared by
 * <unistd.h> must link against the runtime and reach the SYS 35-39 trampolines. The row
 * runs the image under a temporary --fs-root; the host-side runner also checks that the
 * file the wrappers wrote contains the expected bytes. The program prints "file ok" and
 * returns 42 when every call answers as documented in kr216-isa.md section 13.1.
 * The second half (G-262) exercises the runtime's unbuffered FILE streams and
 * dprintf/vdprintf over the descriptors opened here, all under the same fs-root.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define GUEST_FILE "guest-file-io.txt"

static int call_vdprintf(int descriptor, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vdprintf(descriptor, format, arguments);
    va_end(arguments);
    return written;
}

int main(void) {
    char buffer[8];
    int descriptor;
    int index;

    /* Create the file and write a known string through the wrapper. */
    descriptor = open(GUEST_FILE, O_CREAT | O_WRONLY | O_TRUNC);
    if (descriptor < 0) {
        return 1;
    }
    if (write(descriptor, "hello", 5) != 5) {
        return 2;
    }
    if (close(descriptor) != 0) {
        return 3;
    }

    /* Reopen it for reading: seek to a byte, read the tail, then prove EOF is 0. */
    descriptor = open(GUEST_FILE, O_RDONLY);
    if (descriptor < 0) {
        return 4;
    }
    if (seek(descriptor, 1, SEEK_SET) != 1) {
        return 5;
    }
    for (index = 0; index < 8; index++) {
        buffer[index] = 0;
    }
    if (read(descriptor, buffer, 4) != 4) {
        return 6;
    }
    if (buffer[0] != 'e' || buffer[1] != 'l' || buffer[2] != 'l' || buffer[3] != 'o') {
        return 7;
    }
    if (read(descriptor, buffer, 4) != 0) {
        return 8;
    }
    if (seek(descriptor, 0, SEEK_END) != 5) {
        return 9;
    }
    if (close(descriptor) != 0) {
        return 10;
    }

    /*
     * A missing file and a bad descriptor are the host's negative error codes, not a
     * trap: the wrapper passes the code through instead of aborting the program.
     */
    if (open("guest-file-io-absent.txt", O_RDONLY) >= 0) {
        return 11;
    }
    if (close(-1) >= 0) {
        return 12;
    }

    /* G-262: open FILE streams over the same descriptor API. */
    char text[32];
    FILE *stream = fopen("stdio-family.txt", "w+");
    if (stream == 0 || fileno(stream) < 0) {
        return 13;
    }
    if (fprintf(stream, "g=%d\n", 42) != 5 || fflush(stream) != 0) {
        return 14;
    }
    if (fwrite("abc", 1, 3, stream) != 3) {
        return 15;
    }
    if (fputc('!', stream) != '!' || putc('?', stream) != '?') {
        return 16;
    }
    if (fputs("tail", stream) != 0 || ftell(stream) != 14) {
        return 17;
    }
    if (fseek(stream, 0, SEEK_SET) != 0 ||
        fread(text, 1, 4, stream) != 4) {
        return 18;
    }
    text[4] = 0;
    if (strcmp(text, "g=42") != 0) {
        return 19;
    }
    if (fgetc(stream) != '\n' || ungetc('\n', stream) != '\n' ||
        fgetc(stream) != '\n') {
        return 20;
    }
    if (fseek(stream, 0, SEEK_SET) != 0 || fgets(text, 16, stream) == 0 ||
        strcmp(text, "g=42\n") != 0) {
        return 21;
    }
    long position = 0;
    if (fgetpos(stream, &position) != 0 || position != 5) {
        return 22;
    }
    if (fseek(stream, 0, SEEK_END) != 0 || ftell(stream) != 14 ||
        fsetpos(stream, &position) != 0 || ftell(stream) != 5) {
        return 23;
    }
    if (fseek(stream, 0, SEEK_END) != 0 || fgetc(stream) >= 0 ||
        feof(stream) == 0) {
        return 24;
    }
    clearerr(stream);
    if (feof(stream) != 0 || ferror(stream) != 0 || fclose(stream) != 0) {
        return 25;
    }

    /* fdopen wraps an open descriptor, and fileno reports it back. */
    descriptor = open("stdio-fdopen.txt", O_CREAT | O_WRONLY | O_TRUNC);
    if (descriptor < 0) {
        return 26;
    }
    stream = fdopen(descriptor, "w");
    if (stream == 0 || fileno(stream) != descriptor) {
        return 27;
    }
    if (fputs("fd+", stream) != 0 || fclose(stream) != 0) {
        return 28;
    }
    descriptor = open("stdio-fdopen.txt", O_RDONLY);
    stream = fdopen(descriptor, "r");
    if (stream == 0 || fgets(text, 8, stream) == 0 ||
        strcmp(text, "fd+") != 0 || fclose(stream) != 0) {
        return 29;
    }

    /* dprintf writes a formatted string directly to a descriptor. */
    descriptor = open("stdio-dprintf.txt", O_CREAT | O_WRONLY | O_TRUNC);
    if (descriptor < 0) {
        return 30;
    }
    if (dprintf(descriptor, "d=%d %s\n", 7, "ok") != 7 ||
        close(descriptor) != 0) {
        return 31;
    }
    descriptor = open("stdio-dprintf.txt", O_RDONLY);
    if (descriptor < 0 || read(descriptor, text, 16) != 7) {
        return 32;
    }
    text[7] = 0;
    if (strcmp(text, "d=7 ok\n") != 0 || close(descriptor) != 0) {
        return 33;
    }

    /* vdprintf is the va_list form of the same descriptor sink. */
    descriptor =
        open("stdio-vdprintf.txt", O_CREAT | O_WRONLY | O_TRUNC);
    if (descriptor < 0) {
        return 34;
    }
    if (call_vdprintf(descriptor, "v=%u\n", 9u) != 4 ||
        close(descriptor) != 0) {
        return 35;
    }
    descriptor = open("stdio-vdprintf.txt", O_RDONLY);
    if (descriptor < 0 || read(descriptor, text, 16) != 4) {
        return 36;
    }
    text[4] = 0;
    if (strcmp(text, "v=9\n") != 0 || close(descriptor) != 0) {
        return 37;
    }
    if (fopen("stdio-absent.txt", "r") != 0) {
        return 38;
    }

    puts("file ok");
    return 42;
}
