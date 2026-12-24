// G-255 member-pointer residuals: virtual member pointers dispatch through the
// dynamic object's vtable slot, a pure virtual slot works on a concrete object,
// data-member pointers carry a base-subobject offset, and dependent `T::*` data
// and function member pointers instantiate for a concrete class.
//
// Expected: exit 0; no output.

struct Base {
    virtual int f(int x) { return x + 1; }
    virtual int g(int x) const { return x + 10; }
    virtual ~Base() {}
};

struct Derived : Base {
    int f(int x) override { return x + 2; }
    int g(int x) const override { return x + 20; }
};

struct Pure {
    virtual int p(int x) = 0;
    virtual ~Pure() {}
};

struct Concrete : Pure {
    int p(int x) override { return x + 30; }
};

struct A {
    int a;
    int b;
};

struct E : A {
    int c;
};

struct Counter {
    int value;
    int add(int x) { return value + x; }
};

template <class T>
int read_data(T& object, int T::*member) {
    return object.*member;
}

template <class T>
int call_method(T& object, int (T::*method)(int), int argument) {
    return (object.*method)(argument);
}

template <class T>
struct MemberHolder {
    int T::*data;
    int (T::*method)(int);
};

int main() {
    int (Base::*pf)(int) = &Base::f;
    int (Derived::*pdf)(int) = &Derived::f;
    int (Base::*pg)(int) const = &Base::g;
    int (Pure::*pp)(int) = &Pure::p;
    Base base;
    Derived derived;
    Base* dynamic_base = &derived;
    if ((base.*pf)(1) != 2 || (dynamic_base->*pf)(1) != 3) return 1;
    if ((derived.*pdf)(2) != 4) return 2;
    if ((base.*pg)(1) != 11 || (dynamic_base->*pg)(1) != 21) return 3;
    Concrete concrete;
    Pure* dynamic_pure = &concrete;
    if ((concrete.*pp)(2) != 32 || (dynamic_pure->*pp)(2) != 32) return 4;

    E object;
    object.a = 4;
    object.b = 5;
    object.c = 6;
    int A::*pa = &A::a;
    int A::*pb = &A::b;
    int E::*pc = &E::c;
    if ((object.*pa) != 4 || (object.*pb) != 5 || (object.*pc) != 6) {
        return 5;
    }
    (object.*pb) = 9;
    if (object.b != 9) return 6;
    auto inherited = &E::a;
    if ((object.*inherited) != 4) return 7;

    Counter counter;
    counter.value = 30;
    MemberHolder<Counter> holder;
    holder.data = &Counter::value;
    holder.method = &Counter::add;
    if (read_data(counter, holder.data) != 30) return 8;
    if (call_method(counter, holder.method, 12) != 42) return 9;
    (counter.*(holder.data)) = 40;
    if (call_method(counter, holder.method, 2) != 42) return 10;
    return 0;
}
