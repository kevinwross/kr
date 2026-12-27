#include <kr232/input.h>

#define KEYBOARD_NEXT (*(volatile unsigned*)0xFFF06000u)
#define KEYBOARD_COUNT (*(volatile unsigned*)0xFFF06004u)

unsigned input_next(void) { return KEYBOARD_NEXT; }

/* STATUS bits 8-15 are the queued-event count; bits 0 and 1 are AVAILABLE and
 * OVERRUN. The kernel's SYS 24 path extracts the count byte, so the direct
 * device read must do the same or kernel-mode and syscall-mode callers see
 * different values as soon as an event waits. */
unsigned input_pending(void) { return (KEYBOARD_COUNT >> 8) & 0xFFu; }
