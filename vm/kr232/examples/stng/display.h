#ifndef STNG_DISPLAY_H
#define STNG_DISPLAY_H

// Abstract display (output) interface.
//
// The game logic writes through this interface so the display can be
// swapped (terminal, GUI, log file, test harness) without touching the
// game. Implementations own the actual rendering technology.
class Display {
public:
    virtual ~Display() {}

    // Write text without a trailing newline.
    virtual void write(const char* text) = 0;

    // Write text followed by a newline.
    virtual void writeln(const char* text) = 0;

    // Clear the screen.
    virtual void clear() = 0;
};

#endif
