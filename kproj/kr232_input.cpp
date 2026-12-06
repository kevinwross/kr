#include "kr232_input.h"

#include <stdio.h>
#include <string.h>

#if defined(STNG_DISPLAY_INPUT)
#include <krc/display.h>
#endif

Kr232Input::Kr232Input() {}

int Kr232Input::readLine(char* buffer, int capacity) {
    if (buffer == 0 || capacity <= 0) return -1;

#if defined(STNG_DISPLAY_INPUT)
    // kr32's stdio stdin is not the display input queue; read the display line
    // editor directly so the command loop receives the same input the debugger
    // feeds to the window.
    if (display_rows() >= 0) {
        for (;;) {
            const int length = display_read_line(buffer, capacity, 0);
            if (length == DISPLAY_NOT_READY) {
                // The first call arms the host editor; later calls poll it.
                continue;
            }
            if (length < 0) {
                return -1;
            }
            return length;
        }
    }
#endif

    // kr232's stdio stdin is the display line editor; this is also the fallback
    // when no display is available.
    if (fgets(buffer, capacity, stdin) == 0) {
        return -1;
    }

    int length = (int)strlen(buffer);
    if (length > 0 && buffer[length - 1] == '\n') {
        buffer[length - 1] = '\0';
        --length;
    }
    return length;
}
