// Non-main translation unit: pointer-free integer aggregates with constant
// initializers must be data images. A run-time initializer would only run in
// the translation unit defining main, so every global below would read as zero.

struct Pair {
    int x;
    int y;
};

struct Nested {
    struct Pair pair;
    int values[3];
    char tag;
};

union Overlay {
    int word;
    unsigned char bytes[4];
};

struct Pair g_pair = {11, 22};
struct Pair g_pairs[3] = {{1, 2}, {3, 4}, {5, 6}};
int g_matrix[2][3] = {{7, 8, 9}, {10, 11, 12}};
struct Nested g_nested = {{13, 14}, {15, 16, 17}, 'N'};
struct Pair g_partial = {19};
union Overlay g_overlay = {.word = 0x01020304};

static struct Pair s_file_pair = {23, 24};
static int s_file_values[2] = {25, 26};

int probe_aggregate_globals(void) {
    int failures = 0;
    if (g_pair.x != 11 || g_pair.y != 22) failures |= 1;
    if (g_pairs[0].x != 1 || g_pairs[0].y != 2 || g_pairs[1].x != 3 ||
        g_pairs[1].y != 4 || g_pairs[2].x != 5 || g_pairs[2].y != 6)
        failures |= 2;
    if (g_matrix[0][0] != 7 || g_matrix[0][2] != 9 ||
        g_matrix[1][0] != 10 || g_matrix[1][2] != 12)
        failures |= 4;
    if (g_nested.pair.x != 13 || g_nested.pair.y != 14 ||
        g_nested.values[0] != 15 || g_nested.values[2] != 17 ||
        g_nested.tag != 'N')
        failures |= 8;
    if (g_partial.x != 19 || g_partial.y != 0) failures |= 16;
    if (g_overlay.bytes[0] != 0x04 || g_overlay.bytes[1] != 0x03) failures |= 32;
    if (sizeof(int) == 4) {
        if (g_overlay.bytes[2] != 0x02 || g_overlay.bytes[3] != 0x01)
            failures |= 64;
    } else if (g_overlay.bytes[2] != 0 || g_overlay.bytes[3] != 0) {
        failures |= 64;
    }
    if (s_file_pair.x != 23 || s_file_pair.y != 24 ||
        s_file_values[0] != 25 || s_file_values[1] != 26)
        failures |= 128;
    return failures;
}

int probe_static_aggregate_locals(void) {
    static struct Pair local_pair = {31, 32};
    static int local_values[2] = {33, 34};
    static struct Nested local_nested = {{35, 36}, {37, 38, 39}, 'L'};
    int failures = 0;
    if (local_pair.x != 31 || local_pair.y != 32) failures |= 1;
    if (local_values[0] != 33 || local_values[1] != 34) failures |= 2;
    if (local_nested.pair.x != 35 || local_nested.pair.y != 36 ||
        local_nested.values[2] != 39 || local_nested.tag != 'L')
        failures |= 4;
    return failures;
}
