/* Guest evidence for SYS 64 on KR232's minimal kernel-mode runtime (libc.c +
 * crt0.s). A kernel-mode image runs without the kr232 kernel, so the runtime's
 * sleep reaches the weak krc_sys_sleep in crt0.s and issues the host call with
 * `sys` directly.
 *
 * The phase check rides on the retired-instruction counter: a host sleep leaves
 * the guest with only the call path, while a guest-side delay loop would retire
 * far more instructions than the budget below.
 *
 * Prints "sleep ok" and returns 0 when both calls return and the delay did not
 * spin; the return code names the failed check.
 */
#include <krc/cycles.h>
#include <stdlib.h>

/* The minimal runtime defines puts_, not puts; stdio's puts is in libc_full. */
extern int puts_(const char *text);

#define SLEEP_SPIN_LIMIT 20000u

int main(void) {
    unsigned started;
    unsigned elapsed;

    /* sleep(0) returns immediately and execution continues. */
    sleep(0);

    started = krc_cycles();
    sleep(20);
    elapsed = krc_cycles() - started;
    if (elapsed > SLEEP_SPIN_LIMIT) {
        puts_("sleep spun");
        return 1;
    }
    puts_("sleep ok");
    return 0;
}
