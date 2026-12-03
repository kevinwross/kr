/* E9 / G-215: a recorded loop counter kept in a callee-saved register over the
 * loop by the KR32 backend, with its frame home still maintained for the `V`
 * record. `accumulate` is the promoted shape: a linear counted loop whose
 * counter is a named local. Two call sites keep it from being inlined, so the
 * promoted function survives into the image. The exit status is 2*(0+1+2+3+4)
 * = 20, the same value an unpromoted build returns. */
int accumulate(int limit) {
    int total = 0;
    for (int index = 0; index < limit; ++index) {
        total += index + index;
    }
    return total;
}

int main(void) {
    return accumulate(5) + accumulate(0);
}
