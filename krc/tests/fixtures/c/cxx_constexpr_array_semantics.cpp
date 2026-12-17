// constexpr arrays: braced and zero-braced initializers, string arrays, nested
// arrays, arrays of records, default-initialised array members, array decay
// into constexpr parameters, pointer arithmetic on arrays, and local array
// mutation in a constexpr function.
//
// Expected: exit 0; no output.

constexpr int table[3] = {4, 5, 6};
constexpr int zeroed[3]{};
constexpr char letters[] = "ab";
constexpr int grid[2][2] = {{1, 2}, {3, 4}};

struct Point {
    int x;
    int y;
};

constexpr Point points[2] = {{7, 8}, {9, 10}};

struct Holder {
    int values[3] = {11, 12, 13};
    constexpr int sum() const { return values[0] + values[1] + values[2]; }
};

constexpr int total(const int* values, int count) {
    int sum = 0;
    for (int i = 0; i < count; ++i) {
        sum += values[i];
    }
    return sum;
}

constexpr int local_mutation() {
    int values[4] = {1, 2, 3, 4};
    int sum = 0;
    for (int i = 0; i < 4; ++i) {
        sum += values[i];
    }
    values[0] = 10;
    ++values[1];
    return sum + values[0] + values[1];
}

static_assert(table[2] == 6, "array element");
static_assert(zeroed[0] == 0 && zeroed[2] == 0, "zero-braced array");
static_assert(letters[1] == 98 && letters[2] == 0, "string array");
static_assert(grid[1][0] == 3, "nested array");
static_assert(points[1].y == 10, "array of records");
static_assert(Holder().sum() == 36, "array member");
static_assert(total(table, 3) == 15, "decayed array argument");
static_assert(total(table + 1, 2) == 11, "array pointer argument");
static_assert(*table == 4 && (table + 2) - table == 2, "array pointer operations");
static_assert(local_mutation() == 23, "local array mutation");

int main() {
    int local[3] = {1, 2, 3};
    int sum = 0;
    for (int i = 0; i < 3; ++i) {
        sum += local[i];
    }
    if (sum != 6 || table[2] != 6 || zeroed[1] != 0 || letters[2] != 0 ||
        grid[1][0] != 3 || points[1].y != 10 || Holder().sum() != 36 ||
        total(table, 3) != 15 || total(table + 1, 2) != 11 ||
        local_mutation() != 23 || *table != 4) {
        return 1;
    }
    int zeros[4]{};
    if (zeros[3] != 0) {
        return 2;
    }
    return 0;
}
