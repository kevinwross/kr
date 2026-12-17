// Main translation unit for the C global aggregate record fixture. It checks
// globals defined here and drives the data-only translation unit whose
// pointer-free aggregates must initialize without main's __krc_init_globals.
//
// Expected: exit 42; no output.

struct Pair {
    int x;
    int y;
};

struct Nested {
    struct Pair pair;
    int values[2];
};

int probe_c_globals(void);

struct Pair main_pair = {41, 42};
struct Nested main_nested = {{43, 44}, {45, 46}};
int main_values[2] = {47, 48};

int main(void) {
    int failures = probe_c_globals();
    if (main_pair.x != 41 || main_pair.y != 42) failures |= 1 << 8;
    if (main_nested.pair.x != 43 || main_nested.pair.y != 44 ||
        main_nested.values[0] != 45 || main_nested.values[1] != 46)
        failures |= 1 << 9;
    if (main_values[0] != 47 || main_values[1] != 48) failures |= 1 << 10;
    return failures == 0 ? 42 : 1;
}
