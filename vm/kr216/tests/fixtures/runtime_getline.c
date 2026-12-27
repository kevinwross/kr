/* RT-02 KR216 runtime API: getline reads a console line into an allocated
 * buffer. The row feeds "hello\n" and expects the line back with its newline. */
#include <stdio.h>
#include <string.h>

int main(void) {
    char *line = 0;
    size_t capacity = 0;
    const int length = getline(&line, &capacity, 0);
    if (length != 6) {
        return 1;
    }
    if (line == 0 || strcmp(line, "hello\n") != 0) {
        return 2;
    }
    return 0;
}
