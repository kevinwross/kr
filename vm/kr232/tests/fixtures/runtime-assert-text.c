/* RT-03: assert must name the failed expression, not the literal word
 * "assertion". A test interposer captures __krc_assert_fail's arguments so the
 * string can be checked on the display without relying on a failing assert. */
#include <stdio.h>

void capture_assert(const char *expression, const char *file, int line);

#define __krc_assert_fail capture_assert
#include <assert.h>

void capture_assert(const char *expression, const char *file, int line) {
    (void)file;
    (void)line;
    printf("captured:%s\n", expression);
}

int main(void) {
    assert(1);
    assert(2 + 2 == 5);
    return 0;
}
