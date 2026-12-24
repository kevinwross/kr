// Default member initializers that are not scalar integer constants: a pointer
// DMI bound to one object's address, and bit-field DMIs. Explicit brace
// elements must win over the DMI while omitted elements keep it, for locals,
// static locals, globals and arrays.
//
// Expected: exit 0; no output.

int target = 7;
int other = 8;

struct PtrD {
    int* p = &target;
    int tail = 4;
};

struct Bits {
    int a : 4 = 3;
    int b : 4 = 2;
    int tail = 8;
};

PtrD global_ptr{&other};
PtrD global_ptr_default{};
PtrD global_ptr_array[2]{{&other}, {}};

Bits global_bits{5, 6, 7};
Bits global_bits_partial{6};
Bits global_bits_default{};
Bits global_bits_array[2]{{1, 2, 3}, {4}};

int main() {
    PtrD local_ptr{&other};
    PtrD local_ptr_default;
    static PtrD static_ptr{&other};
    PtrD local_ptr_array[2] = {{&other}, {}};

    Bits local_bits{5, 6, 7};
    Bits local_bits_partial{6};
    Bits local_bits_default;
    static Bits static_bits_partial{6};
    Bits local_bits_array[2] = {{1, 2, 3}, {4}};

    if (global_ptr.p != &other || *global_ptr.p != 8 || global_ptr.tail != 4) return 1;
    if (global_ptr_default.p != &target || *global_ptr_default.p != 7 ||
        global_ptr_default.tail != 4) return 2;
    if (global_ptr_array[0].p != &other || global_ptr_array[0].tail != 4) return 3;
    if (global_ptr_array[1].p != &target || global_ptr_array[1].tail != 4) return 4;

    if (local_ptr.p != &other || *local_ptr.p != 8 || local_ptr.tail != 4) return 5;
    if (local_ptr_default.p != &target || local_ptr_default.tail != 4) return 6;
    if (static_ptr.p != &other || *static_ptr.p != 8 || static_ptr.tail != 4) return 7;
    if (local_ptr_array[0].p != &other || local_ptr_array[0].tail != 4) return 8;
    if (local_ptr_array[1].p != &target || local_ptr_array[1].tail != 4) return 9;

    if (global_bits.a != 5 || global_bits.b != 6 || global_bits.tail != 7) return 10;
    if (global_bits_partial.a != 6 || global_bits_partial.b != 2 ||
        global_bits_partial.tail != 8) return 11;
    if (global_bits_default.a != 3 || global_bits_default.b != 2 ||
        global_bits_default.tail != 8) return 12;
    if (global_bits_array[0].a != 1 || global_bits_array[0].b != 2 ||
        global_bits_array[0].tail != 3) return 13;
    if (global_bits_array[1].a != 4 || global_bits_array[1].b != 2 ||
        global_bits_array[1].tail != 8) return 14;

    if (local_bits.a != 5 || local_bits.b != 6 || local_bits.tail != 7) return 15;
    if (local_bits_partial.a != 6 || local_bits_partial.b != 2 ||
        local_bits_partial.tail != 8) return 16;
    if (local_bits_default.a != 3 || local_bits_default.b != 2 ||
        local_bits_default.tail != 8) return 17;
    if (static_bits_partial.a != 6 || static_bits_partial.b != 2 ||
        static_bits_partial.tail != 8) return 18;
    if (local_bits_array[0].a != 1 || local_bits_array[0].b != 2 ||
        local_bits_array[0].tail != 3) return 19;
    if (local_bits_array[1].a != 4 || local_bits_array[1].b != 2 ||
        local_bits_array[1].tail != 8) return 20;
    return 0;
}
