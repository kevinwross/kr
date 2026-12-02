/* The frame-aware size-tier fixture.
 *
 * `read_value` is a one-load leaf called from three sites in `main`, whose frame
 * is small. `-O2`'s policy only considers a callee with one call site, so it
 * keeps the function and the three calls; `-Os`'s no-growth budget inlines all
 * three and removes the calls and the callee's frame. On KR216 and KR232 the
 * body also spills a slot into `main`'s frame, so `-Os` inlines it only when the
 * caller's frame stays inside the target's direct address range: the fixture
 * pins that the frame-aware budget accepts this shape and that the program still
 * returns the value it read.
 *
 * `large_caller` has a frame well past that range. Its single call site of the
 * larger `sum_five` leaf is exactly the shape that widened an address encoding
 * and grew text before the budget priced frame growth, so the same fixture pins
 * that the inliner refuses it rather than duplicating measure it cannot price.
 * The function is never called; it is compiled so the decision is exercised.
 */
static int global_value = 3;

static int read_value(void) { return global_value; }

static int sum_five(int a, int b, int c, int d, int e) {
    return a + b + c + d + e;
}

static int large_caller(int seed) {
    int values[32];
    int total = 0;
    for (int index = 0; index < 32; ++index) {
        values[index] = seed + index;
        total += values[index];
    }
    return total + sum_five(1, 2, 3, 4, 5);
}

int main(void) {
    int checks = 0;
    checks += read_value() == 3;
    checks += read_value() == 3;
    checks += read_value() == 3;
    if (checks != 3) {
        return 1;
    }
    return 0;
}
