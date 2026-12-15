#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int i;

    for(i=0;i<1001;i+=100)
    {
        sleep(i);
        printf("Slept for %d milliseconds\n", i);
    }
    return 0;
}