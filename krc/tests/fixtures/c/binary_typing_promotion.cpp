/*
 * Sema types binary and conditional expressions with the exact C usual
 * arithmetic conversions (C11 6.3.1.8), not the older "unsigned if either
 * operand is unsigned" rule. The mixed signed/unsigned cases differ by target:
 *
 *  - KR216 has a 16-bit int and a 32-bit long, so unsigned int + long is
 *    signed long (long represents all unsigned int values), and unsigned int +
 *    long long is signed long long;
 *  - KR32/KR232 have 32-bit int and long, so unsigned int + long is unsigned
 *    long; KR32's 64-bit long long still represents all unsigned int values,
 *    so unsigned int + long long there is signed long long;
 *  - KR232 has no long long, so the 64-bit cases are absent.
 *
 * `%`, `&`, `|` and `^` use the same common type; only `<<`/`>>` take the
 * promoted left operand. The long long probes avoid `/` and `%`, whose 64-bit
 * runtime helpers would require libc; the unit tests cover those argument types.
 * Each probe's live overload returns 1 and its wrong alternative is deleted, so
 * a wrong Sema type either fails compilation or makes the run-time count differ.
 */

#if defined(__kr216__)
struct LongProbe {
    int pick(long) { return 1; }
    int pick(unsigned long) = delete;
};
struct WideProbe {
    int pick(long long) { return 1; }
    int pick(unsigned long long) = delete;
};
#elif defined(__kr32__)
struct ULongProbe {
    int pick(unsigned long) { return 1; }
    int pick(long) = delete;
    int pick(unsigned int) = delete;
};
struct WideProbe {
    int pick(long long) { return 1; }
    int pick(unsigned long long) = delete;
};
#else
struct ULongProbe {
    int pick(unsigned long) { return 1; }
    int pick(long) = delete;
    int pick(unsigned int) = delete;
};
#endif

struct ShiftProbe {
    int pick(unsigned int) { return 1; }
    int pick(long) = delete;
};

int main() {
    unsigned int u = 0x8000;
    long l = 1;
    int cond = 1;
    int total = 0;

    ShiftProbe shifts;
    total += shifts.pick(u << l);
    total += shifts.pick(u >> l);

#if defined(__kr216__)
    LongProbe probe;
    total += probe.pick(u + l);
    total += probe.pick(u - l);
    total += probe.pick(u * l);
    total += probe.pick(u / l);
    total += probe.pick(u % l);
    total += probe.pick(u & l);
    total += probe.pick(u | l);
    total += probe.pick(u ^ l);
    total += probe.pick(cond ? u : l);
    long long ll = 1;
    WideProbe wide;
    total += wide.pick(u + ll);
    total += wide.pick(u - ll);
    total += wide.pick(u * ll);
    total += wide.pick(u & ll);
    total += wide.pick(u | ll);
    total += wide.pick(u ^ ll);
    total += wide.pick(cond ? u : ll);
    return total == 18 ? 0 : 1;
#elif defined(__kr32__)
    ULongProbe probe;
    total += probe.pick(u + l);
    total += probe.pick(u - l);
    total += probe.pick(u * l);
    total += probe.pick(u / l);
    total += probe.pick(u % l);
    total += probe.pick(u & l);
    total += probe.pick(u | l);
    total += probe.pick(u ^ l);
    total += probe.pick(cond ? u : l);
    long long ll = 1;
    WideProbe wide;
    total += wide.pick(u + ll);
    total += wide.pick(u - ll);
    total += wide.pick(u * ll);
    total += wide.pick(u & ll);
    total += wide.pick(u | ll);
    total += wide.pick(u ^ ll);
    total += wide.pick(cond ? u : ll);
    return total == 18 ? 0 : 1;
#else
    ULongProbe probe;
    total += probe.pick(u + l);
    total += probe.pick(u - l);
    total += probe.pick(u * l);
    total += probe.pick(u / l);
    total += probe.pick(u % l);
    total += probe.pick(u & l);
    total += probe.pick(u | l);
    total += probe.pick(u ^ l);
    total += probe.pick(cond ? u : l);
    return total == 11 ? 0 : 1;
#endif
}
