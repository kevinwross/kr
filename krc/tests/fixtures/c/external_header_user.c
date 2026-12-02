// A translation unit that includes a header from an "external SDK": a tree the
// build reaches through an absolute -I and that is no part of the checkout. The
// recorded-path policy rows in tests/CMakeLists.txt copy it under two absolute
// locations and require either identical bytes (with a --root-map) or a refusal
// naming the unmapped header path (without one). The header's inline function
// guarantees code is attributed to it, so its path reaches .debug_info and, on
// KR232, the assembly text the assembler hashes. Returns 42.

#include <sdk/mathx.h>

int main(void) {
    return sdk_answer();
}
