/* Guest evidence for the family millisecond sleep service (SYS 64, ADR 0081).
 *
 * Built for KR32, KR216 and KR232's full runtime, so one program exercises the
 * guest API on every machine: `sleep` is declared by <stdlib.h>, millisecond
 * units, and the linked runtime forwards it to SYS 64. On KR216 and KR232 the
 * phase check rides on the retired-instruction counter: the host releases the
 * CPU, so the guest retires only the call path, while a guest-side delay loop
 * would retire far more instructions than the budget below. KR32's cycle
 * counter is the timer page, which a plain guest image does not map, so the
 * host timing test carries the no-spin evidence for that target.
 *
 * Prints "sleep ok" and returns 0 when both calls return and the delay did not
 * spin; the return code names the failed check.
 */
#include <krc/cycles.h>
#include <stdio.h>
#include <stdlib.h>

/* Generous for any runtime's wrapper and the two cycle reads. A 20 ms guest
 * busy-wait would retire hundreds of thousands of instructions. */
#define SLEEP_SPIN_LIMIT 20000u

int main(void) {
    /* sleep(0) returns immediately and execution continues. */
    sleep(0);

#if !defined(__kr32__)
    const unsigned started = krc_cycles();
    sleep(20);
    if (krc_cycles() - started > SLEEP_SPIN_LIMIT) {
        puts("sleep spun");
        return 1;
    }
#else
    sleep(20);
#endif
    puts("sleep ok");
    return 0;
}
