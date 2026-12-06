#ifndef STNG_INPUT_H
#define STNG_INPUT_H

// Abstract input interface.
//
// The game logic reads through this interface so the input source can be
// swapped (terminal keyboard, GUI, script, test harness) without touching
// the game. Implementations own the actual input technology.
class Input {
public:
    virtual ~Input() {}

    // Read a line of input into buffer. Returns the number of characters
    // placed in buffer (not counting the terminating NUL), or a negative
    // value on end of input / error.
    virtual int readLine(char* buffer, int capacity) = 0;
};

#endif
