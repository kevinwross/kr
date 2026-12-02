/* The size-tier fixture.
 *
 * `add_one` is a one-instruction leaf called from three sites. `-O2`'s inliner
 * only considers a callee with one call site, so it keeps the function and the
 * three calls; `-Os`'s no-growth budget inlines all three, removing the CALLs
 * and the callee's frame. `sum3` is a two-instruction leaf called twice, which
 * fits the same budget, and its result is computed in a scratch register and
 * copied to the return register -- the copy `-Os`'s producer coalescing folds
 * into the producer. The checks make a wrong `-Os` build fail rather than
 * shrinking silently.
 */
static int add_one(int value) { return value + 1; }

static int sum3(int a, int b, int c) { return a + b + c; }

int main(void) {
    int checks = 0;
    checks += add_one(1) == 2;
    checks += add_one(2) == 3;
    checks += add_one(3) == 4;
    if (checks != 3) {
        return 1;
    }
    if (sum3(1, 2, 3) != 6) {
        return 2;
    }
    if (sum3(4, 5, 6) != 15) {
        return 3;
    }
    return 0;
}
