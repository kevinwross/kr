// Non-main C++ translation unit: pointer-free class/struct aggregates with
// constant initializers become data images, so they read correctly without a
// run-time initializer from the translation unit defining main.

struct Pair {
    int x;
    int y;
};

struct Nested {
    Pair pair;
    int values[3];
};

Pair g_pair_cpp = {101, 202};
Pair g_pairs_cpp[3] = {{1, 2}, {3, 4}, {5, 6}};
int g_matrix_cpp[2][3] = {{7, 8, 9}, {10, 11, 12}};
Nested g_nested_cpp = {{13, 14}, {15, 16, 17}};
Pair g_partial_cpp = {19};

static Pair s_file_pair_cpp = {23, 24};
static int s_file_values_cpp[2] = {25, 26};

int probe_aggregate_globals_cpp() {
    int failures = 0;
    if (g_pair_cpp.x != 101 || g_pair_cpp.y != 202) failures |= 1;
    if (g_pairs_cpp[0].x != 1 || g_pairs_cpp[1].y != 4 ||
        g_pairs_cpp[2].x != 5 || g_pairs_cpp[2].y != 6)
        failures |= 2;
    if (g_matrix_cpp[0][1] != 8 || g_matrix_cpp[1][0] != 10 ||
        g_matrix_cpp[1][2] != 12)
        failures |= 4;
    if (g_nested_cpp.pair.x != 13 || g_nested_cpp.pair.y != 14 ||
        g_nested_cpp.values[0] != 15 || g_nested_cpp.values[2] != 17)
        failures |= 8;
    if (g_partial_cpp.x != 19 || g_partial_cpp.y != 0) failures |= 16;
    if (s_file_pair_cpp.x != 23 || s_file_pair_cpp.y != 24 ||
        s_file_values_cpp[0] != 25 || s_file_values_cpp[1] != 26)
        failures |= 32;
    return failures;
}

int probe_static_aggregate_locals_cpp() {
    static Pair local_pair = {31, 32};
    static int local_values[2] = {33, 34};
    static Nested local_nested = {{35, 36}, {37, 38, 39}};
    int failures = 0;
    if (local_pair.x != 31 || local_pair.y != 32) failures |= 1;
    if (local_values[0] != 33 || local_values[1] != 34) failures |= 2;
    if (local_nested.pair.x != 35 || local_nested.pair.y != 36 ||
        local_nested.values[2] != 39)
        failures |= 4;
    return failures;
}
