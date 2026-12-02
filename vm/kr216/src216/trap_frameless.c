// A fault with no usable frame pointer: main calls an assembly helper that zeroes
// R13 before reading through a null pointer. The FP chain cannot name the caller,
// so the report's stack scan has to recover it from the words above SP.
#include <stdio.h>

extern int asm_boom(void);

int main(void) {
    puts("before");
    return asm_boom();
}
