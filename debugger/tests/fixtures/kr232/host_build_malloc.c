/* A kr232 source-chain fixture that needs the full C runtime. */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int *values = (int *)malloc(4 * sizeof(int));
    if (values == 0) {
        return 2;
    }
    values[0] = 7;
    printf("full runtime %d\n", values[0]);
    free(values);
    return 0;
}