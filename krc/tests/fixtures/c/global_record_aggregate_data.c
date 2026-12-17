// C aggregate record globals in a non-main translation unit. C has no brace
// initializer without `=`; this pins that plain, nested, array, union and
// designated aggregate images still initialize in a translation unit that
// never runs main's __krc_init_globals.
//
// Returns zero when every global holds its expected value.

struct Pair {
    int x;
    int y;
};

struct Nested {
    struct Pair pair;
    int values[2];
};

union Choice {
    unsigned short word;
    unsigned char bytes[2];
};

struct Pair c_pair = {11, 22};
struct Pair c_pairs[2] = {{1, 2}, {3, 4}};
struct Nested c_nested = {{5, 6}, {7, 8}};
int c_matrix[2][2] = {{9, 10}, {11, 12}};
union Choice c_union = {.word = 0x0102};
struct Pair c_designated = {.y = 31, .x = 30};
static struct Pair c_internal = {32, 33};

int probe_c_globals(void) {
    int failures = 0;
    if (c_pair.x != 11 || c_pair.y != 22) failures |= 1;
    if (c_pairs[0].x != 1 || c_pairs[0].y != 2 || c_pairs[1].x != 3 ||
        c_pairs[1].y != 4)
        failures |= 2;
    if (c_nested.pair.x != 5 || c_nested.pair.y != 6 ||
        c_nested.values[0] != 7 || c_nested.values[1] != 8)
        failures |= 4;
    if (c_matrix[0][0] != 9 || c_matrix[0][1] != 10 ||
        c_matrix[1][0] != 11 || c_matrix[1][1] != 12)
        failures |= 8;
    if (c_union.bytes[0] != 0x02 || c_union.bytes[1] != 0x01)
        failures |= 16;
    if (c_designated.x != 30 || c_designated.y != 31) failures |= 32;
    if (c_internal.x != 32 || c_internal.y != 33) failures |= 64;
    return failures;
}
