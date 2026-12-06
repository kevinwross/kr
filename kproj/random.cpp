#include "random.h"

#include <stdlib.h>
#include <time.h>

// RAND_MAX is not declared in the guest stdlib.h; use the C minimum.
#ifndef RAND_MAX
#define RAND_MAX 32767
#endif

Random::Random(unsigned int s) {
    if (s == 0) {
        s = (unsigned int)time(0);
    }
    seed(s);
}

void Random::seed(unsigned int s) {
    srand(s);
}

int Random::next(int spread) {
    return (rand() % spread) + 1;
}

double Random::fraction() {
    // The guest rand() is the runtime's 15-bit generator, but a build can see a
    // different RAND_MAX definition than the implementation. Mask the value
    // explicitly so the game's damage/repair arithmetic always gets [0, 1).
    return (double)(rand() & 0x7FFF) / 32768.0;
}
