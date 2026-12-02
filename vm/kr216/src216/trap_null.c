// A fault the report can describe: the helper calls puts (so the display dump has
// content) and then reads a word through a null pointer. It stays a separate
// function so the FP chain has a caller to name.
#include <stdio.h>

static int boom(void) {
    puts("before");
    volatile unsigned short* p = (volatile unsigned short*)0;
    return *p;
}

int main(void) { return boom(); }
