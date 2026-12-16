/*
 * Sema argument_type() reports the integer-promoted result type of unary +, -
 * and ~, which decides constructor overload ranking and deleted-constructor
 * diagnostics. C 6.5.3.3 / C++ [expr.unary] promote char, short, _Bool and
 * unsigned char to int, keep unsigned long and unsigned int unsigned, and
 * promote unsigned short to unsigned int on KR216 (16-bit int) but to int on
 * KR32/KR232 (32-bit int). A bit-field's promotion depends on its width: an
 * unsigned field narrower than int promotes to int, an int-wide unsigned field
 * to unsigned int, and a signed field up to int width to int.
 *
 * Pick(int) is live and Pick(unsigned int) is deleted; Pick2 is the inverse.
 * The deleted constructor is reached exactly when the promoted type matches
 * it, so a wrong promotion fails compilation (unit tests pin those negative
 * diagnostics on each target); this fixture is the positive selection matrix
 * and checks the chosen constructor's value at run time.
 */

struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};

struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};

struct B3 {
    unsigned int ub : 3;
};

struct B16 {
    unsigned int ub : 16;
};

struct BS {
    signed int sb : 3;
};

static_assert(~true == -2, "bool literal promotes to int");
static_assert(-true == -1, "bool literal negation");
static_assert(+false == 0, "bool literal plus");
static_assert(~'a' == -98, "char literal promotes to int");
#if defined(__kr216__)
static_assert(~(unsigned short)0x8000 == 32767, "unsigned short is unsigned int");
#else
static_assert(~(unsigned short)0x8000 == -32769, "unsigned short promotes to int");
#endif

static int choose_narrow() {
    B3 b3;
    b3.ub = 5;
    BS bs;
    bs.sb = -2;
    Pick a(~0);
    Pick b(~(unsigned char)0xFF);
    Pick c(~(signed short)0x7FFF);
    Pick d(~true);
    Pick e(~'a');
    Pick f(~b3.ub);
    Pick g(~bs.sb);
    return a.which + b.which + c.which + d.which + e.which + f.which + g.which;
}

static int choose_wide() {
    unsigned short us = 0x8000;
    B16 b16;
    b16.ub = 5;
#if defined(__kr216__)
    Pick2 a(~us);
    Pick2 b(~(unsigned short)0x8000);
    Pick2 c(~b16.ub);
    Pick2 d(~0u);
    Pick2 e(~(unsigned int)0);
    Pick2 f(~0x8000);
    return a.which + b.which + c.which + d.which + e.which + f.which;
#else
    Pick a(~us);
    Pick b(~(unsigned short)0x8000);
    Pick c(~b16.ub);
    Pick d(~0x8000);
    return a.which + b.which + c.which + d.which;
#endif
}

static int choose_unsigned_int() {
    Pick2 a(~0u);
    Pick2 b(~(unsigned int)0);
    Pick2 c(-(unsigned int)1);
    Pick2 d(+(unsigned int)0);
    return a.which + b.which + c.which + d.which;
}

struct Holder {
    unsigned int ub : 16;
    unsigned int u32;
    int pick() {
#if defined(__kr216__)
        Pick2 a(~this->ub);
#else
        Pick a(~this->ub);
#endif
        Pick2 b(~this->u32);
        return a.which + b.which;
    }
};

int main() {
    Holder holder;
    holder.ub = 5;
    holder.u32 = 7;
    const int result = choose_narrow() + choose_wide() + choose_unsigned_int() +
                       holder.pick();
#if defined(__kr216__)
    const int expected = 7 + 12 + 8 + 4;
#else
    const int expected = 7 + 4 + 8 + 3;
#endif
    return result == expected ? 0 : 1;
}
