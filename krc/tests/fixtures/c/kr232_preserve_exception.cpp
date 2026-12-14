/* Throw/catch callee for the kr232 register-preservation audit
 * (fixtures/asm/kr232_preserve_exception.s).
 *
 * The function contains an Invoke and a landing pad, so the unwinder clobbers
 * R8/R9/R10 while it runs (they are its walk state). The callee saves the full
 * callee-saved set in its prologue and restores it at its return, which is what
 * lets the assembly caller keep sentinels in R9/R10 across the whole throw and
 * catch. extern "C" so the assembly can name it directly.
 */

struct Signal {
    int code;
};

static int throw_and_catch_impl() {
    int total = 0;
    for (int index = 0; index < 4; ++index) {
        try {
            if (index % 2 == 1) {
                Signal signal;
                signal.code = index;
                throw signal;
            }
            total += index;
        } catch (Signal& signal) {
            total += signal.code + 1;
        }
    }
    return total;
}

extern "C" int throw_and_catch() {
    return throw_and_catch_impl();
}
