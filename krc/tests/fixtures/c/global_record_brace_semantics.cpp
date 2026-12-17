// Main translation unit for the C++ global record brace/default-member-init
// fixture. It checks globals defined here (including a user-constructor global
// that necessarily stays on the main TU's constructor path) and drives the
// data-only translation unit whose pointer-free record globals must initialize
// without main's __krc_init_globals.
//
// Expected: exit 42; no output.

struct Brace {
    int x;
    int y;
};

struct WithDefault {
    int x = 5;
    int y;
};

struct Ctor {
    int value;
    Ctor() : value(9) {}
};

// Same-arity constructors must keep distinct symbols (KR216 rejects a duplicate
// label) and select the overload by argument type, both inline and out-of-line.
struct SameArity {
    int tag;
    constexpr SameArity(int) : tag(1) {}
    constexpr SameArity(double) : tag(2) {}
};

struct OutOfLineSame {
    int tag;
    constexpr OutOfLineSame(int);
    constexpr OutOfLineSame(double);
};

constexpr OutOfLineSame::OutOfLineSame(int) : tag(1) {}
constexpr OutOfLineSame::OutOfLineSame(double) : tag(2) {}

int probe_globals(void);

Brace main_brace{21, 22};
WithDefault main_defaulted;
WithDefault main_one{23};
constexpr Brace main_constexpr{24, 25};
Brace main_array[2]{{26, 27}, {28, 29}};
int main_scalar_zero{};
int main_scalar_zero_eq = {};
int main_scalar_one{31};
int main_scalar_one_eq = {32};
int *main_pointer_zero{};
Ctor main_ctor;
SameArity main_same_int(1);
SameArity main_same_double(1.0);
OutOfLineSame main_ool_int(1);
OutOfLineSame main_ool_double(1.0);

int main() {
    int failures = probe_globals();
    SameArity local_same_int(1);
    SameArity local_same_double(1.0);
    OutOfLineSame local_ool_int(1);
    OutOfLineSame local_ool_double(1.0);
    SameArity temp_same = SameArity(2.0);
    if (main_same_int.tag != 1 || main_same_double.tag != 2 ||
        main_ool_int.tag != 1 || main_ool_double.tag != 2 ||
        local_same_int.tag != 1 || local_same_double.tag != 2 ||
        local_ool_int.tag != 1 || local_ool_double.tag != 2 ||
        temp_same.tag != 2)
        failures |= 1 << 28;
    int local_scalar_zero{};
    int local_scalar_zero_eq = {};
    int local_scalar_one{33};
    int local_scalar_one_eq = {34};
    int *local_pointer_zero{};
    if (local_scalar_zero != 0 || local_scalar_zero_eq != 0 ||
        local_scalar_one != 33 || local_scalar_one_eq != 34 ||
        local_pointer_zero != 0)
        failures |= 1 << 26;
    if (main_scalar_zero != 0 || main_scalar_zero_eq != 0 ||
        main_scalar_one != 31 || main_scalar_one_eq != 32 ||
        main_pointer_zero != 0)
        failures |= 1 << 27;
    if (main_brace.x != 21 || main_brace.y != 22) failures |= 1 << 20;
    if (main_defaulted.x != 5 || main_defaulted.y != 0) failures |= 1 << 21;
    if (main_one.x != 23 || main_one.y != 0) failures |= 1 << 22;
    if (main_constexpr.x != 24 || main_constexpr.y != 25) failures |= 1 << 23;
    if (main_array[0].x != 26 || main_array[0].y != 27 ||
        main_array[1].x != 28 || main_array[1].y != 29)
        failures |= 1 << 24;
    if (main_ctor.value != 9) failures |= 1 << 25;
    return failures == 0 ? 42 : 1;
}
