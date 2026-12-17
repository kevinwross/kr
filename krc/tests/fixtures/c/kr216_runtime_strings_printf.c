#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Focused coverage for the Batch 2 KR216 runtime additions: strdup/strcat,
 * the wider string surface, and printf flags/width/precision/`*`. */
int main(void) {
    char* copy = strdup("hello");
    char joined[64];
    joined[0] = '\0';
    strcat(joined, "ab");
    strcat(joined, "cde");
    char clipped[8];
    strncpy(clipped, "xyz", 3);
    clipped[3] = '\0';
    char appended[8];
    appended[0] = '\0';
    strncat(appended, "wxyz", 2);

    if (copy == NULL || strcmp(copy, "hello") != 0 ||
        strcmp(joined, "abcde") != 0 || strcmp(clipped, "xyz") != 0 ||
        strcmp(appended, "wx") != 0) {
        return 1;
    }
    printf("copy=%s cat=%s n=%s n2=%s\n", copy, joined, clipped, appended);
    printf("fmt=%02d|%-6s|%5d|%*d|%-*s|%.3s\n", 7, "xy", 9, 4, 9, 6, "z",
           "abcdef");

    char tokenized[] = "a,b,c";
    char* first = strtok(tokenized, ",");
    char* second = strtok(NULL, ",");
    if (first == NULL || second == NULL || strcmp(first, "a") != 0 ||
        strcmp(second, "b") != 0 || strchr(joined, 'c') == NULL ||
        strrchr(joined, 'd') == NULL || strstr(joined, "bcd") == NULL ||
        memcmp("abc", "abd", 2) != 0 || memchr("abc", 'b', 3) == NULL) {
        return 2;
    }
    free(copy);
    return 0;
}
