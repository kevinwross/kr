// Expected: exit 0; transcript "0" (no trailing newline).
// A zero integer takes print_integer's large-frame digits[count++] = '0' path.
// On KR232 that path once reused the base GEP's frame slot for the digit value
// and emitted stb [r6], r6 (writing 0x30) when the folded address was
// rematerialized from the reused slot.
#include <stdio.h>

int main(void) {
    printf("%d", 0);
    return 0;
}
