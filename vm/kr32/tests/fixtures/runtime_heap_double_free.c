/* RT-03: a double free must not push the same block onto the free list twice
 * (which made its next link point at itself and corrupted later allocations).
 * After free(a) twice, the next malloc(32) must return the same block. */
#include <stdlib.h>

int main(void) {
    char *first = (char *)malloc(32);
    char *second = (char *)malloc(32);
    if (first == 0 || second == 0) return 1;
    free(first);
    free(first);
    char *again = (char *)malloc(32);
    if (again != first) return 2;
    free(second);
    free(again);
    return 0;
}
