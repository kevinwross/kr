#include "kr232_input.h"

#include <stdio.h>
#include <string.h>

Kr232Input::Kr232Input() {}

int Kr232Input::readLine(char* buffer, int capacity) {
    if (capacity <= 0) return -1;

    // fgets reads at most capacity-1 characters and NUL-terminates.
    // Strip the trailing newline if present so the buffer matches the
    // original BASIC INPUT semantics.
    if (fgets(buffer, capacity, stdin) == 0) {
        return -1; // end of input
    }

    int length = (int)strlen(buffer);
    if (length > 0 && buffer[length - 1] == '\n') {
        buffer[length - 1] = '\0';
        --length;
    }
    return length;
}
