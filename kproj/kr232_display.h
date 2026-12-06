#ifndef STNG_KR232_DISPLAY_H
#define STNG_KR232_DISPLAY_H

#include "display.h"

// kr232 implementation of Display using the host text display
// (<krc/display.h>) and the console (<kr232/cons.h>).
class Kr232Display : public Display {
public:
    Kr232Display();

    void write(const char* text) override;
    void writeln(const char* text) override;
    void clear() override;
};

#endif
