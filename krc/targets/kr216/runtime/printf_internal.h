#ifndef KRC_KR216_PRINTF_INTERNAL_H
#define KRC_KR216_PRINTF_INTERNAL_H

/* The shared layout of the opaque <stdio.h> FILE object. libc.c implements the
 * unbuffered stream operations; the selected printf source unit reads the
 * descriptor and records write errors through this definition. */
struct FILE {
    int descriptor;
    int eof;
    int error;
    int pushback;
};

#endif
