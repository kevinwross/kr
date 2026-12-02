/* The cycle counter's end-to-end row: two readings around a loop must differ.
   The absolute value is not reproducible, so the row asserts that the counter
   advanced, not what it read. */
#include <stdio.h>
#include <krc/cycles.h>

int main(void) {
    const unsigned start = krc_cycles();
    volatile unsigned sink = 0;
    unsigned index;
    for (index = 0; index < 1000; index++) {
        sink += index;
    }
    const unsigned elapsed = (unsigned)(krc_cycles() - start);
    printf("cycles elapsed %u sink %u\n", elapsed, sink);
    return elapsed != 0 ? 0 : 1;
}