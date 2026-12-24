// Explicit brace initializers for aggregate records that declare default member
// initializers: a non-constant explicit element must win, and omitted members
// still take their DMI. Covers file-scope, block-scope, static-local and array
// objects, plus the direct-list (`T x{...}`) and equals-brace (`T x = {...}`)
// forms.
//
// Expected: exit 0; no output.

int make_value(int value) { return value; }

struct WithDefault {
    int x = 5;
    int y = 6;
};

WithDefault global_direct{make_value(9)};
WithDefault global_equal = {make_value(10)};
WithDefault global_partial{make_value(11), make_value(12)};
WithDefault global_empty{};
WithDefault global_array[2]{{make_value(13)}, {make_value(14)}};

int touch_static() {
    static WithDefault s{make_value(15)};
    return s.x * 100 + s.y;
}

int main() {
    WithDefault local_direct{make_value(1)};
    WithDefault local_equal = {make_value(2)};
    WithDefault local_partial{make_value(3), make_value(4)};
    WithDefault local_array[2] = {{make_value(5)}, {make_value(6)}};
    WithDefault local_array_direct[2]{{make_value(7)}, {make_value(8)}};
    static WithDefault static_array[2] = {{make_value(16)}, {make_value(17)}};

    if (global_direct.x != 9 || global_direct.y != 6) return 1;
    if (global_equal.x != 10 || global_equal.y != 6) return 2;
    if (global_partial.x != 11 || global_partial.y != 12) return 3;
    if (global_empty.x != 5 || global_empty.y != 6) return 4;
    if (global_array[0].x != 13 || global_array[0].y != 6) return 5;
    if (global_array[1].x != 14 || global_array[1].y != 6) return 6;

    if (local_direct.x != 1 || local_direct.y != 6) return 7;
    if (local_equal.x != 2 || local_equal.y != 6) return 8;
    if (local_partial.x != 3 || local_partial.y != 4) return 9;
    if (local_array[0].x != 5 || local_array[0].y != 6) return 10;
    if (local_array[1].x != 6 || local_array[1].y != 6) return 11;
    if (local_array_direct[0].x != 7 || local_array_direct[0].y != 6) return 12;
    if (local_array_direct[1].x != 8 || local_array_direct[1].y != 6) return 13;

    if (touch_static() != 1506) return 14;
    if (static_array[0].x != 16 || static_array[0].y != 6) return 15;
    if (static_array[1].x != 17 || static_array[1].y != 6) return 16;
    return 0;
}
