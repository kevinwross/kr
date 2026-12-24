/*
 * G-261 nested arrays of records: default construction, braced construction,
 * DMI data images, destruction in reverse flattened leaf order, the >16 loop
 * path for both construction and cleanup, and a two-dynamic-index GEP read.
 * Global, local and static-local storage classes are covered.
 *
 * Prints `nested 70 78` from the first-declared reporter, which strict reverse
 * construction order destroys after every array element.
 */

#include <stdio.h>

int built = 0;
int destroyed = 0;

struct Reporter {
    ~Reporter() { printf("nested %d %d\n", built, destroyed); }
};

/* Constructed first, destroyed last: it observes the final counts. */
Reporter reporter;

struct Item {
    int value;
    Item() : value(7) { built++; }
    Item(int v) : value(v) { built++; }
    ~Item() { destroyed++; }
};

struct DmiItem {
    int value = 5;
    ~DmiItem() { destroyed++; }
};

Item g_default[2][3];
Item g_brace[2][2] = {{Item(1), Item(2)}, {Item(3), Item(4)}};
Item g_large[2][10];
DmiItem g_dmi[2][2] = {{{1}, {2}}, {{3}, {4}}};

int static_arrays() {
    static Item s_default[2][3];
    static Item s_brace[2][2] = {{Item(11), Item(12)}, {Item(13), Item(14)}};
    static DmiItem s_dmi[2][2] = {{{6}, {7}}, {{8}, {9}}};
    if (s_default[1][2].value != 7) return 1;
    if (s_brace[0][0].value != 11 || s_brace[1][1].value != 14) return 2;
    if (s_dmi[0][1].value != 7 || s_dmi[1][0].value != 8) return 3;
    return 0;
}

int main() {
    if (static_arrays() != 0) return 1;
    if (static_arrays() != 0) return 2; /* guards: no second construction */
    if (built != 40) return 3; /* 30 global + 10 static Items */

    {
        Item local_default[2][3];
        if (local_default[1][2].value != 7 || built != 46) return 4;

        Item local_brace[2][2] = {{Item(21), Item(22)},
                                  {Item(23), Item(24)}};
        if (local_brace[0][1].value != 22 || local_brace[1][0].value != 23 ||
            built != 50) {
            return 5;
        }

        Item local_large[2][10];
        if (local_large[1][9].value != 7 || built != 70) return 6;

        int row = 1;
        int column = 1;
        if (local_default[row][column].value != 7) return 7;
        if (local_brace[row][column].value != 24) return 8;
        if (local_large[row][column].value != 7) return 9;
    }

    /* Only the 6 + 4 + 20 local Items have been destroyed so far. */
    if (destroyed != 30) return 10;
    if (built != 70) return 11;

    if (g_default[1][2].value != 7) return 12;
    if (g_brace[0][0].value != 1 || g_brace[1][1].value != 4) return 13;
    if (g_large[1][9].value != 7) return 14;
    if (g_dmi[0][1].value != 2 || g_dmi[1][1].value != 4) return 15;
    if (g_default[1][2].value + g_brace[1][0].value + g_large[0][0].value !=
        17) {
        return 16;
    }
    return 0;
}
