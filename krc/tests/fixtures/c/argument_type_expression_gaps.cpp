/*
 * Sema argument_type() reports the value type of an expression for constructor
 * overload ranking and deleted-constructor diagnostics. This fixture covers the
 * forms added for G-231: unary +, - and ~ applied to binary and conditional
 * expressions, direct non-unary member arguments (including bit-fields), and
 * member paths through `this->`, pointers, subscripts and nested members.
 *
 * A bit-field contributes its width-promoted type: an unsigned field narrower
 * than int promotes to int everywhere, a 16-bit unsigned field promotes to
 * unsigned int on KR216 (16-bit int) and to int on KR32/KR232, and unsigned
 * short binary/conditional expressions follow the same target split. The live
 * constructor in each probe sets `which` to 1 and its wrong alternative is
 * deleted; the run-time total must equal the number of constructions (29).
 */

struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};

struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(1) {}
};

struct B3 {
    unsigned int ub : 3;
};

struct B16 {
    unsigned int ub : 16;
};

struct Fields {
    int i;
    unsigned int u;
    unsigned short us;
    int sb3 : 3;
    unsigned int ub3 : 3;
    unsigned int ub16 : 16;
};

struct Outer {
    B16 inner;
    unsigned int ub16 : 16;
};

struct Holder {
    unsigned int ub16 : 16;
    int pick() {
#if defined(__kr216__)
        Pick2 a(this->ub16);
        Pick2 b(~this->ub16);
#else
        Pick a(this->ub16);
        Pick b(~this->ub16);
#endif
        return a.which + b.which;
    }
};

int main() {
    unsigned short us = 0x8000;
    B3 b3;
    b3.ub = 5;
    B16 b16;
    b16.ub = 5;
    Fields f;
    f.i = 1;
    f.u = 2;
    f.us = 3;
    f.sb3 = -1;
    f.ub3 = 4;
    f.ub16 = 5;
    B16 arr[2];
    arr[0].ub = 5;
    B16 *ptr = arr;
    Outer o;
    o.inner.ub = 5;
    o.ub16 = 5;
    Holder holder;
    holder.ub16 = 5;
    int total = 0;

#if defined(__kr216__)
    // unsigned short promotes to unsigned int; unary over binary and conditional.
    total += Pick2(~(us + 0)).which;
    total += Pick2(+(us * 2)).which;
    total += Pick2(-(1 ? us : (unsigned short)1)).which;
    total += Pick2(us + 0).which;
    total += Pick2(1 ? us : (unsigned short)1).which;
    total += Pick2(~(us >> 1)).which;
    total += Pick2(us).which;

    // A 3-bit field promotes to int on every target.
    total += Pick(b3.ub).which;
    total += Pick(~b3.ub).which;
    total += Pick(~(b3.ub + 1)).which;
    total += Pick(~(1 ? b3.ub : b3.ub)).which;

    // A 16-bit unsigned field and the members of Fields/Outer/Holder promote
    // to unsigned int on KR216.
    total += Pick2(b16.ub).which;
    total += Pick2(~b16.ub).which;
    total += Pick2(~(b16.ub + 1)).which;
    total += Pick2(~(1 ? b16.ub : b16.ub)).which;
    total += Pick2(f.u).which;
    total += Pick2(f.us).which;
    total += Pick2(f.ub16).which;
    total += Pick(f.i).which;
    total += Pick(f.ub3).which;
    total += Pick(f.sb3).which;
    total += Pick2(arr[0].ub).which;
    total += Pick2(ptr->ub).which;
    total += Pick2(o.inner.ub).which;
    total += Pick2(o.ub16).which;
    total += Pick2(~(o.inner.ub + 1)).which;
    total += Pick2(~(1 ? o.inner.ub : o.ub16)).which;
    total += holder.pick();
    return total == 29 ? 0 : 1;
#else
    // unsigned short and 16-bit unsigned fields promote to int on KR32/KR232.
    total += Pick(~(us + 0)).which;
    total += Pick(+(us * 2)).which;
    total += Pick(-(1 ? us : (unsigned short)1)).which;
    total += Pick(us + 0).which;
    total += Pick(1 ? us : (unsigned short)1).which;
    total += Pick(~(us >> 1)).which;
    total += Pick(us).which;

    total += Pick(b3.ub).which;
    total += Pick(~b3.ub).which;
    total += Pick(~(b3.ub + 1)).which;
    total += Pick(~(1 ? b3.ub : b3.ub)).which;

    total += Pick(b16.ub).which;
    total += Pick(~b16.ub).which;
    total += Pick(~(b16.ub + 1)).which;
    total += Pick(~(1 ? b16.ub : b16.ub)).which;
    total += Pick(f.i).which;
    total += Pick(f.ub3).which;
    total += Pick(f.sb3).which;
    total += Pick(f.us).which;
    total += Pick(f.ub16).which;
    total += Pick2(f.u).which;
    total += Pick(arr[0].ub).which;
    total += Pick(ptr->ub).which;
    total += Pick(o.inner.ub).which;
    total += Pick(o.ub16).which;
    total += Pick(~(o.inner.ub + 1)).which;
    total += Pick(~(1 ? o.inner.ub : o.ub16)).which;
    total += holder.pick();
    return total == 29 ? 0 : 1;
#endif
}
