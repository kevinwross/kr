/*
 * C++ functional casts through pointer, function-pointer, enum and
 * cv-qualified typedefs, `void(x)`, and typedef names hidden by parameters or
 * locals.
 *
 * Pointer/enum typedef casts were lowered through the call-expression path and
 * zero-argument `P()`/`E()` was rejected as a parenthesized initializer; a
 * typedef shadowed by a parameter or local was still parsed as a cast, so
 * `T(1)` returned a constant instead of calling through T.
 *
 * Expected: exit 0; no output.
 */

typedef int* IntPtr;
typedef int (*Fn)(int);
typedef enum Color { Red = 1, Green = 2, Blue = 4 } Color;
typedef const int ConstInt;

struct Pair {
    int a;
    int b;
    Pair(int x, int y) : a(x), b(y) {}
};

/* The constructor parameter Fn hides the function-pointer typedef in its
   member initializer; Fn(1) calls through the parameter, not a cast. */
struct Holder {
    int value;
    Holder(Fn Fn) : value(Fn(1)) {}
};

int add_one(int value) { return value + 1; }

/* The parameter named Shadow hides the typedef in this scope. */
int call_through_parameter(int (*Shadow)(int)) { return Shadow(10); }

/* A local function-pointer variable named Shadow hides the typedef too. */
int call_through_local() {
    int (*Shadow)(int) = add_one;
    return Shadow(20);
}

/* A scalar parameter named Shadow is a value, not the typedef name. */
int use_parameter_name(int Shadow) { return Shadow + 1; }

int use_local_name() {
    int Shadow = 4;
    return Shadow + 1;
}

int main() {
    int x = 5;
    IntPtr p = IntPtr(&x);
    *p = 7;
    IntPtr empty = IntPtr();
    int (*raw)(int) = add_one;
    Fn from_variable = Fn(raw);
    Fn from_decay = Fn(add_one);
    Fn from_address = Fn(&add_one);
    Fn direct_address = &add_one;
    Color c = Color(2);
    Color zero = Color();
    ConstInt ci = ConstInt(3);
    Pair pair = Pair(4, 5);
    Holder holder(add_one);

    /* `void(x)` is an expression that evaluates x and yields void. */
    int z = 0;
    int y = (void(z = 5), z);
    int w = 0;
    (void(w = 9), 0);
    int v = (void(), 4);

    return (x == 7 && p == &x && empty == 0 && from_variable(2) == 3 &&
            from_decay(3) == 4 && from_address(4) == 5 &&
            direct_address(5) == 6 &&
            (int)c == 2 && (int)zero == 0 && ci == 3 && pair.a == 4 &&
            pair.b == 5 && holder.value == 2 && y == 5 && z == 5 && w == 9 && v == 4 &&
            call_through_parameter(add_one) == 11 &&
            call_through_local() == 21 && use_parameter_name(1) == 2 &&
            use_local_name() == 5)
               ? 0
               : 1;
}
