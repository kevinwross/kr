// Default arguments and out-of-line constexpr members: a default that reads an
// earlier parameter, a default established by a prototype, constructor and
// method defaults, out-of-line constructor/method defaults and same-arity
// overloads, and same-arity constexpr constructor/method overload selection.
//
// Expected: exit 0; no output.

constexpr int add(int a, int b = a * 2) { return a + b; }
constexpr int declared(int a, int b = 3);
constexpr int declared(int a, int b) { return a * b; }

static_assert(add(3) == 9, "default reads earlier parameter");
static_assert(declared(4) == 12, "default from prototype");

struct Widget {
    int value;
    constexpr Widget(int a, int b = a + 1) : value(b) {}
    constexpr int scaled(int k = value) const { return value * k; }
};

static_assert(Widget(4).value == 5, "constructor default");
static_assert(Widget(4).scaled() == 25, "method default reads a member");

struct OutOfLine {
    int value;
    constexpr OutOfLine(int a, int b = 2);
    constexpr int bump(int k = 3) const;
    constexpr int pick(int x) const;
    constexpr int pick(double x) const;
};

constexpr OutOfLine::OutOfLine(int a, int b) : value(a * b) {}
constexpr int OutOfLine::bump(int k) const { return value + k; }
constexpr int OutOfLine::pick(int x) const { return x + value; }
constexpr int OutOfLine::pick(double x) const {
    return (int)x + value + 10;
}

static_assert(OutOfLine(5).value == 10, "out-of-line constructor default");
static_assert(OutOfLine(5).bump() == 13, "out-of-line method default");
static_assert(OutOfLine(5).pick(2) == 12, "out-of-line int overload");
static_assert(OutOfLine(5).pick(2.0) == 22, "out-of-line double overload");

struct SameArity {
    int tag;
    constexpr SameArity(int) : tag(1) {}
    constexpr SameArity(double) : tag(2) {}
    constexpr int pick(int x) const { return x; }
    constexpr int pick(double x) const { return (int)x + 20; }
};

static_assert(SameArity(1).tag == 1, "int constructor overload");
static_assert(SameArity(1.0).tag == 2, "double constructor overload");
static_assert(SameArity(0).pick(2) == 2, "int method overload");
static_assert(SameArity(0).pick(2.0) == 22, "double method overload");

int main() {
    // Constructor and method defaults are checked in the static assertions
    // above; the runtime calls supply those arguments explicitly.
    Widget widget(4, 5);
    Widget sized(4, 8);
    OutOfLine out(5, 2);
    SameArity same(0);
    SameArity same_int(1);
    SameArity same_double(1.0);
    if (add(3) != 9 || declared(4) != 12 || widget.value != 5 ||
        widget.scaled(5) != 25 || sized.value != 8 || sized.scaled(2) != 16 ||
        out.value != 10 || out.bump(3) != 13 || out.pick(2) != 12 ||
        out.pick(2.0) != 22 || same.pick(2) != 2 ||
        same.pick(2.0) != 22 || same_int.tag != 1 ||
        same_double.tag != 2) {
        return 1;
    }
    return 0;
}
