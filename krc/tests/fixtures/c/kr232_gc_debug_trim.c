/*
 * KR232 debug-weight fixture. main prints a result through the full C runtime
 * while an unreachable static helper, its static data and its private struct
 * type sit in the same program object. Under --gc-sections:
 *
 *   - the helper's text, V/W records and line records are collected;
 *   - `unused_data` is unreferenced local data, so its G record is dropped;
 *   - `UnusedType` is named only by collected records, so it is dropped;
 *   - `used_data`, `UsedType`, `main.total` and main's lines stay;
 *   - redundant per-instruction line records on one source line coalesce.
 *
 * The no-GC control keeps everything, so the dump rows pin both halves.
 */
#include <stdio.h>

struct UnusedType {
    int first;
    int second;
};

struct UsedType {
    int value;
};

static struct UsedType used_data = {7};
/* Zero-initialized: no run-time initializer in the main wrapper references it,
 * so only the collected helper does. */
static struct UnusedType unused_data;

static int unused_helper(struct UnusedType *value) {
    int unused_local = value->first;
    return unused_local + value->second;
}

int main(void) {
    int total = used_data.value;
    total = total + 1;
    total = total + 2;
    total = total + 3;
    printf("trim ok %d\n", total);
    return 0;
}
