// Constructor calls apply omitted default arguments exactly like ordinary
// calls: default construction, trailing defaults, defaults that name earlier
// parameters or call a function, defaults on an out-of-line definition,
// overloaded constructors, defaulted copy construction, and construction in
// local, global, static, array, member, base and temporary expressions.
//
// Expected: exit 0; no output.

struct A {
    int v;
    A(int x = 5) : v(x) {}
};

struct B {
    int v;
    B(int a, int b = a * 2) : v(a * 100 + b) {}
};

struct C {
    int v;
    C(int a, int b = 10, int c = 20) : v(a * 10000 + b * 100 + c) {}
};

int make() { return 42; }

struct Called {
    int v;
    Called(int x = make()) : v(x) {}
};

struct Out {
    int v;
    Out(int x = 8);
};

Out::Out(int x) : v(x) {}

struct Picker {
    int v;
    Picker(int a = 1) : v(a) {}
    Picker(int a, int b) : v(a * 10 + b) {}
};

struct Over {
    int v;
    Over() : v(70) {}
    Over(int a, int b = 2) : v(a * 10 + b) {}
};

struct CopyTag {
    int v;
    CopyTag(int x = 1) : v(x) {}
    CopyTag(const CopyTag& other, int add = 100) : v(other.v + add) {}
};

struct Conv {
    int v;
    Conv(int a, int b = 2) : v(a * 10 + b) {}
};

struct Outer {
    A a;
};

struct Base {
    int v;
    Base(int x = 3) : v(x) {}
};

struct Derived : Base {
    int w;
    Derived() : w(9) {}
};

struct ExplicitBase : Base {
    int w;
    ExplicitBase() : Base(), w(1) {}
};

Conv return_conv() { return 3; }

A global_a;
A global_arg(11);

int main() {
    A a;
    if (a.v != 5) return 1;
    A a2(7);
    if (a2.v != 7) return 2;

    B b(3);
    if (b.v != 306) return 3;

    C c1(1);
    if (c1.v != 11020) return 4;
    C c2(1, 2);
    if (c2.v != 10220) return 5;
    C c3(1, 2, 3);
    if (c3.v != 10203) return 6;

    Called called;
    if (called.v != 42) return 7;

    Out out;
    if (out.v != 8) return 8;
    Out out2(12);
    if (out2.v != 12) return 9;

    Picker picker;
    if (picker.v != 1) return 10;
    Picker picked(7);
    if (picked.v != 7) return 11;
    Picker pair(4, 5);
    if (pair.v != 45) return 12;

    Over over;
    if (over.v != 70) return 13;
    Over over1(3);
    if (over1.v != 32) return 14;
    Over over2(3, 4);
    if (over2.v != 34) return 15;

    CopyTag tag1(5);
    CopyTag tag2(tag1);
    if (tag2.v != 105) return 16;

    Conv converted = 3;
    if (converted.v != 32) return 17;
    if (return_conv().v != 32) return 19;

    if (global_a.v != 5) return 20;
    if (global_arg.v != 11) return 21;

    static A static_a;
    if (static_a.v != 5) return 22;
    static A static_arg(12);
    if (static_arg.v != 12) return 23;

    A array[2];
    if (array[0].v != 5 || array[1].v != 5) return 24;

    Outer outer;
    if (outer.a.v != 5) return 25;
    Derived derived;
    if (derived.v != 3 || derived.w != 9) return 26;
    ExplicitBase explicit_base;
    if (explicit_base.v != 3 || explicit_base.w != 1) return 27;

    if (A().v != 5) return 31;
    if (A(13).v != 13) return 32;
    A braced{};
    if (braced.v != 5) return 33;
    A braced_arg{14};
    if (braced_arg.v != 14) return 34;
    return 0;
}
