/* RT-03: input_pending() on the direct keyboard page must return the queued
 * event count (STATUS bits 8-15), matching the kernel's SYS 24 path, rather
 * than the raw STATUS word that also carries AVAILABLE/OVERRUN bits. The row
 * queues two keys and expects a count of 2. */
#include <kr232/input.h>

int main(void) {
    return input_pending() == 2u ? 0 : 1;
}
