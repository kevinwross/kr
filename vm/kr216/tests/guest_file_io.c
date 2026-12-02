/*
 * Guest evidence for the kr216 file API (gaps.md G-021): the C wrappers declared by
 * <unistd.h> must link against the runtime and reach the SYS 35-39 trampolines. The row
 * runs the image under a temporary --fs-root; the host-side runner also checks that the
 * file the wrappers wrote contains the expected bytes. The program prints "file ok" and
 * returns 42 when every call answers as documented in kr216-isa.md section 13.1.
 */

#include <stdio.h>
#include <unistd.h>

#define GUEST_FILE "guest-file-io.txt"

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

    puts("file ok");
    return 42;
}
