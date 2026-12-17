// C++ record globals with constant brace initialization and default member
// initializers. `Brace g{2, 3}` and `constexpr Brace braced{4, 5}` are brace
// lists without `=`, which the parser represents as an ExpressionStatement;
// `WithDefault` has no user constructor but its first member has a default
// member initializer. All of these are pointer-free constant data images, so
// this non-main translation unit initializes them itself instead of relying on
// a __krc_init_globals function that only the translation unit defining main
// runs.
//
// Returns zero when every global holds its expected value.

struct Brace {
    int x;
    int y;
};

struct WithDefault {
    int x = 5;
    int y;
};

struct Outer {
    WithDefault w;
    int z = 3;
};

struct Nested {
    Brace b;
    WithDefault w;
    int tail;
};

Brace g_brace{2, 3};
constexpr Brace g_constexpr_brace{4, 5};
WithDefault g_defaulted;
WithDefault g_empty{};
WithDefault g_one{7};
WithDefault g_eq = {9};
constexpr WithDefault g_constexpr_defaulted;
Brace g_array[2]{{1, 2}, {3, 4}};
Nested g_nested{{6, 7}, {8}, 10};
WithDefault g_dmi_array[2]{{11}, {}};
WithDefault g_dmi_bare[2];
Outer g_outer;
Outer g_outer_brace{{13}, 14};
int g_plain[2]{15, 16};
int g_scalar_zero{};
int g_scalar_zero_eq = {};
int g_scalar_one{19};
int g_scalar_one_eq = {20};
int *g_pointer_zero{};
static Brace g_internal{17, 18};

int probe_globals(void) {
    int failures = 0;
    if (g_brace.x != 2 || g_brace.y != 3) failures |= 1;
    if (g_constexpr_brace.x != 4 || g_constexpr_brace.y != 5) failures |= 2;
    if (g_defaulted.x != 5 || g_defaulted.y != 0) failures |= 4;
    if (g_empty.x != 5 || g_empty.y != 0) failures |= 8;
    if (g_one.x != 7 || g_one.y != 0) failures |= 16;
    if (g_eq.x != 9 || g_eq.y != 0) failures |= 32;
    if (g_constexpr_defaulted.x != 5 || g_constexpr_defaulted.y != 0)
        failures |= 64;
    if (g_array[0].x != 1 || g_array[0].y != 2 || g_array[1].x != 3 ||
        g_array[1].y != 4)
        failures |= 128;
    if (g_nested.b.x != 6 || g_nested.b.y != 7 || g_nested.w.x != 8 ||
        g_nested.w.y != 0 || g_nested.tail != 10)
        failures |= 256;
    if (g_dmi_array[0].x != 11 || g_dmi_array[0].y != 0 ||
        g_dmi_array[1].x != 5 || g_dmi_array[1].y != 0)
        failures |= 512;
    if (g_dmi_bare[0].x != 5 || g_dmi_bare[0].y != 0 ||
        g_dmi_bare[1].x != 5 || g_dmi_bare[1].y != 0)
        failures |= 1024;
    if (g_outer.w.x != 5 || g_outer.w.y != 0 || g_outer.z != 3)
        failures |= 2048;
    if (g_outer_brace.w.x != 13 || g_outer_brace.w.y != 0 ||
        g_outer_brace.z != 14)
        failures |= 4096;
    if (g_plain[0] != 15 || g_plain[1] != 16) failures |= 8192;
    if (g_scalar_zero != 0 || g_scalar_zero_eq != 0) failures |= 16384;
    if (g_scalar_one != 19 || g_scalar_one_eq != 20) failures |= 32768;
    if (g_pointer_zero != 0) failures |= 65536;
    if (g_internal.x != 17 || g_internal.y != 18) failures |= 131072;
    return failures;
}
