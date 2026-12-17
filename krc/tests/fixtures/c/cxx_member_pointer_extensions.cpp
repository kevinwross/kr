// Member-pointer extensions: overloaded `&C::f` selected by the target type
// (including static overloads), data member pointers with `.*` and `->*`,
// null/copy comparison, a data member that holds a function pointer, and
// template-qualified function and data member pointers.
//
// Expected: exit 0; no output.

struct C {
    int x;
    int y;
    int add(int v) { return v + x; }
    int add(double v) { return 0; }
    static int pick(int v) { return v; }
    static int pick(double v) { return 0; }
};

typedef int (C::*PMI)(int);
typedef int (C::*PMD)(double);
typedef int (*SFI)(int);
typedef int (*SFD)(double);
typedef int C::*DataMember;

int C::*global_member = &C::y;

struct Pair {
    int a;
    int b;
};

struct Holder {
    Pair pair;
};

template <class T>
struct Box {
    T value;
    int get() { return value; }
};

int main() {
    C c;
    c.x = 1;
    c.y = 2;
    PMI pi = &C::add;
    PMD pd = &C::add;
    pi = &C::add;
    pd = &C::add;
    SFI si = &C::pick;
    SFD sd = &C::pick;
    DataMember py = &C::y;
    DataMember px = &C::x;
    auto auto_member = &C::y;
    c.*py = 9;
    C* cp = &c;
    (cp->*py) = 11;
    int total = (c.*pi)(10) + (c.*pd)(1.0) + si(3) + sd(2.0) + (c.*py) +
                (c.*px) + (c.*auto_member) + (c.*global_member);
    if (total != 11 + 0 + 3 + 0 + 11 + 1 + 11 + 11) {
        return 1;
    }
    DataMember none = nullptr;
    if (none != nullptr || none == py || !py || py == px) {
        return 2;
    }

    Holder holder;
    holder.pair.a = 0;
    holder.pair.b = 0;
    Pair Holder::*pair_member = &Holder::pair;
    (holder.*pair_member).a = 5;
    int pair_a = (holder.*pair_member).a;
    int pair_b = (holder.*pair_member).b;
    if (pair_a != 5 || pair_b != 0 || holder.pair.a != 5) {
        return 3;
    }

    Box<int> box;
    box.value = 7;
    int Box<int>::*data_member = &Box<int>::value;
    int (Box<int>::*method_member)() = &Box<int>::get;
    if ((box.*data_member) != 7 || (box.*method_member)() != 7) {
        return 4;
    }
    (box.*data_member) = 12;
    if ((box.*method_member)() != 12) {
        return 5;
    }

    struct FunctionHolder {
        int (*call)(int);
    };
    FunctionHolder functions;
    functions.call = &C::pick;
    int (*FunctionHolder::*function_member)(int) = &FunctionHolder::call;
    if ((functions.*function_member)(4) != 4) {
        return 6;
    }
    return 0;
}
