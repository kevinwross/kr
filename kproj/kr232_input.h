#ifndef STNG_KR232_INPUT_H
#define STNG_KR232_INPUT_H

#include "input.h"

// kr232 implementation of Input using the C runtime's getchar(), which
// reads from the display's line editor (standard input).
class Kr232Input : public Input {
public:
    Kr232Input();

    int readLine(char* buffer, int capacity) override;
};

#endif
