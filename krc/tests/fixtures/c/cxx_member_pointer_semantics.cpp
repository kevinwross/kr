// Member-function pointers: explicit pointer-to-member declarators, typedef
// and auto deduction, `&C::method` addresses, `.*` and `->*` calls, a
// base-class member reached through a derived class, null comparison and
// assignment, and copying a member pointer.
//
// Expected: exit 0; no output.

struct C {
    int add(int x) { return x + 1; }
    int twice(int x) { return x * 2; }
    static int helper(int x) { return x + 3; }
};

struct D : C {};

typedef int (C::*PMF)(int);

int main() {
    C c;
    C* cp = &c;
    PMF p = &C::add;
    auto q = &C::add;
    int (C::*r)(int) = &C::add;
    PMF null_pointer = nullptr;
    if (p == nullptr || !q || p != r || null_pointer != nullptr) {
        return 1;
    }
    PMF doubler = &C::twice;
    D d;
    auto inherited = &D::add;
    C* base_object = &d;
    auto static_pointer = &C::helper;
    auto inherited_static_pointer = &D::helper;
    const int sum = (c.*p)(1) + (cp->*q)(2) + (c.*r)(3) +
                    (d.*inherited)(4) + (base_object->*inherited)(5) +
                    (c.*doubler)(4) + static_pointer(1) +
                    inherited_static_pointer(2);
    // 2 + 3 + 4 + 5 + 6 + 8 + 4 + 5
    if (sum != 37) {
        return 2;
    }
    p = nullptr;
    if (p != nullptr || bool(p)) {
        return 3;
    }
    p = &C::add;
    int (C::*copy)(int) = p;
    if ((c.*copy)(10) != 11) {
        return 4;
    }
    return 0;
}
