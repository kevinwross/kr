#pragma once

// Guest input declarations, read by krc through the include path the OS build
// passes.

typedef struct kr32_event {
    unsigned char ascii;
    unsigned char modifiers;
    unsigned char scancode;
    unsigned char type;
} kr32_event;
int input_pending(void);
int input_poll(kr32_event *event);
