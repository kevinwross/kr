/*
 * Regression for the cross-block CSE dangling-use bug in copy_propagation().
 *
 * `eliminate_redundant_loads` forwards the later-block comparison's load to
 * the entry-block value; `copy_propagation` then found the entry-block `~u`
 * and `+u` promotions share their widened operand (and the two loads of `u`
 * were forwarded to one value) and merged the duplicate `zext`. Removing that
 * duplicate while only rewriting operands in its own block left the second
 * short-circuit comparison pointing at a dead instruction: the O1 verifier
 * reported "icmp has invalid operand or result types" and O2 crashed.
 *
 * This file is compiled at -O1 and -O2 on all three targets; it needs no
 * runtime, so it is a compile-only regression. The unary fixture covers the
 * result values.
 */

static volatile unsigned char cse_input;

static int cross_block_cse_constant(void) {
    unsigned char value = 0;
    int inverted = ~value;
    int promoted = +value;
    return inverted == -1 && promoted == 0 ? 1 : 0;
}

static int cross_block_cse_runtime(void) {
    unsigned char value = cse_input;
    int inverted = ~value;
    int promoted = +value;
    return inverted == -1 && promoted == 0 ? 1 : 0;
}

int main(void) {
    cse_input = 0;
    return cross_block_cse_constant() == 1 &&
                   cross_block_cse_runtime() == 1
               ? 0
               : 1;
}
