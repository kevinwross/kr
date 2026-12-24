// Aggregate initialization of records with a base subobject: the base
// subobject is initialized before the derived members, both by brace elision
// (`Derived d{1, 2, 3}`) and by a braced base (`Derived d{{1, 2}, 3}`). Covers
// globals, locals, static locals, arrays and a recursively derived record.
//
// Expected: exit 0; no output.

struct Base {
    int a;
    int b;
};

struct Derived : Base {
    int c;
};

struct Mid : Base {
    int mid;
};

struct Leaf : Mid {
    int leaf;
};

Derived global_direct{1, 2, 3};
Derived global_equal = {4, 5, 6};
Derived global_partial{7};
Derived global_nested{{10, 11}, 12};
Derived global_short_base{{13}, 14};
Derived global_array[2]{{15, 16, 17}, {18, 19, 20}};
Derived global_array_equal[2] = {{21, 22, 23}, {24, 25, 26}};
Leaf global_leaf{1, 2, 3, 4};

int main() {
    Derived local_direct{30, 31, 32};
    Derived local_equal = {33, 34, 35};
    Derived local_partial{36};
    Derived local_nested{{37, 38}, 39};
    Derived local_short_base{{40}, 41};
    static Derived static_direct{42, 43, 44};
    static Derived static_nested{{45, 46}, 47};
    Derived local_array[2] = {{48, 49, 50}, {51, 52, 53}};
    Derived local_array_direct[2]{{54, 55, 56}, {57, 58, 59}};
    static Derived static_array[2] = {{60, 61, 62}, {63, 64, 65}};
    Leaf local_leaf{10, 20, 30, 40};
    Leaf local_leaf_nested{{11, 21, 31}, 41};

    if (global_direct.a != 1 || global_direct.b != 2 || global_direct.c != 3) return 1;
    if (global_equal.a != 4 || global_equal.b != 5 || global_equal.c != 6) return 2;
    if (global_partial.a != 7 || global_partial.b != 0 || global_partial.c != 0) return 3;
    if (global_nested.a != 10 || global_nested.b != 11 || global_nested.c != 12) return 4;
    if (global_short_base.a != 13 || global_short_base.b != 0 || global_short_base.c != 14) return 5;
    if (global_array[0].a != 15 || global_array[0].b != 16 || global_array[0].c != 17) return 6;
    if (global_array[1].a != 18 || global_array[1].b != 19 || global_array[1].c != 20) return 7;
    if (global_array_equal[0].a != 21 || global_array_equal[0].b != 22 || global_array_equal[0].c != 23) return 8;
    if (global_array_equal[1].a != 24 || global_array_equal[1].b != 25 || global_array_equal[1].c != 26) return 9;
    if (global_leaf.a != 1 || global_leaf.b != 2 || global_leaf.mid != 3 || global_leaf.leaf != 4) return 10;

    if (local_direct.a != 30 || local_direct.b != 31 || local_direct.c != 32) return 11;
    if (local_equal.a != 33 || local_equal.b != 34 || local_equal.c != 35) return 12;
    if (local_partial.a != 36 || local_partial.b != 0 || local_partial.c != 0) return 13;
    if (local_nested.a != 37 || local_nested.b != 38 || local_nested.c != 39) return 14;
    if (local_short_base.a != 40 || local_short_base.b != 0 || local_short_base.c != 41) return 15;
    if (static_direct.a != 42 || static_direct.b != 43 || static_direct.c != 44) return 16;
    if (static_nested.a != 45 || static_nested.b != 46 || static_nested.c != 47) return 17;
    if (local_array[0].a != 48 || local_array[0].b != 49 || local_array[0].c != 50) return 18;
    if (local_array[1].a != 51 || local_array[1].b != 52 || local_array[1].c != 53) return 19;
    if (local_array_direct[0].a != 54 || local_array_direct[0].b != 55 || local_array_direct[0].c != 56) return 20;
    if (local_array_direct[1].a != 57 || local_array_direct[1].b != 58 || local_array_direct[1].c != 59) return 21;
    if (static_array[0].a != 60 || static_array[0].b != 61 || static_array[0].c != 62) return 22;
    if (static_array[1].a != 63 || static_array[1].b != 64 || static_array[1].c != 65) return 23;
    if (local_leaf.a != 10 || local_leaf.b != 20 || local_leaf.mid != 30 || local_leaf.leaf != 40) return 24;
    if (local_leaf_nested.a != 11 || local_leaf_nested.b != 21 || local_leaf_nested.mid != 31 || local_leaf_nested.leaf != 41) return 25;
    return 0;
}
