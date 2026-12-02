#ifndef KRC_CYCLES_H
#define KRC_CYCLES_H

/*
 * The VM's free-running cycle counter, low word.
 *
 * `krc_cycles` returns a value that advances with the machine's execution and
 * wraps at the width of the target's `unsigned`: 16 bits on KR16, 32 bits on
 * KR32, KR216 and KR232. Compare two readings by unsigned subtraction, never
 * with `<`:
 *
 *     unsigned start = krc_cycles();
 *     ...work...
 *     if ((unsigned)(krc_cycles() - start) > budget) { ... }
 *
 * Per target:
 *   KR232, KR216  RDCYCLE: one count per retired instruction.
 *   KR32          the timer page's TICKS register: one count per retired
 *                 instruction, the same counter the timer decrements from.
 *   KR16          timer 0's up-counter: one count per (prescale + 1) cycles.
 *                 The first call starts the timer with prescale 0 and its
 *                 interrupt off when it is stopped, so a program that needs
 *                 timer 0 for interrupts must configure it before the first
 *                 call.
 */

unsigned krc_cycles(void);

#endif