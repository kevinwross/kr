#include "kr232_display.h"

#include <krc/display.h>
#include <kr232/cons.h>

#include <string.h>

Kr232Display::Kr232Display() {
    // Nothing to initialize: the host text display is ready at runtime.
}

void Kr232Display::write(const char* text) {
    display_puts(text);
}

void Kr232Display::writeln(const char* text) {
    display_puts(text);
    display_puts("\n");
}

void Kr232Display::clear() {
    display_clear();
}
