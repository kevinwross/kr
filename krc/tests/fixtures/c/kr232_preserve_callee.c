/* Callees for the kr232 register-preservation audit (fixtures/asm/
 * kr232_preserve_direct_call.s and kr232_preserve_far_call.s).
 *
 * These live in their own translation unit so the audit crosses the external
 * boundary, and they are ordinary C compiled by krc at its default level: the
 * allocator is what gives a value a callee-saved home, so the leaf and the
 * nested call below are where R9 and R10 are written. Each callee that writes
 * one must save it in its prologue and restore it at every return, which is the
 * contract the assembly caller checks by keeping sentinels in R9/R10.
 *
 * The counters are read back by the assembly caller, so a row cannot pass
 * against a call that was optimised away or never reached.
 */

int preserve_leaf_calls;
int preserve_nested_calls;

int preserve_leaf(int seed) {
    int total = seed * 3 + 7;
    total ^= total >> 3;
    total += total & 0x0f;
    ++preserve_leaf_calls;
    return total;
}

static int preserve_helper(int value) {
    return value * 5 - 2;
}

int preserve_nested(int seed) {
    int first = seed + 1;
    int second = seed + 2;
    int third = seed + 3;
    int sum = preserve_helper(first) + preserve_helper(second) + preserve_helper(third);
    int mixed = sum ^ (first * 7);
    int total = preserve_helper(mixed) + second * third;
    ++preserve_nested_calls;
    return total ^ sum;
}
