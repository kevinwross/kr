// Base-subobject aggregate initialization combined with default member
// initializers and bit-fields: explicit base/derived clauses override DMIs,
// omitted clauses use them, and bit-field members (in the base or derived)
// remain packed correctly for globals, locals, static locals and arrays.
//
// Expected: exit 0; no output.

int target = 24;
int other = 25;

struct BaseD {
    int a = 5;
    int b = 6;
};

struct DerivedD : BaseD {
    int c = 7;
};

struct BaseP {
    int* p = &target;
    int tail = 4;
};

struct DerivedP : BaseP {
    int c = 5;
};

struct BaseI {
    int a;
};

struct DerivedBits : BaseI {
    int b : 4;
    int c;
};

struct BaseBits {
    int a : 4;
    int b : 4;
};

struct DerivedFromBits : BaseBits {
    int c;
};

struct BaseDmiBits {
    int a : 4 = 1;
    int b : 4 = 2;
};

struct DerivedDmiBits : BaseDmiBits {
    int c = 3;
};

DerivedD dmi_g1{1};
DerivedD dmi_g2{{2}, 3};
DerivedD dmi_g3{{}, 4};
DerivedD dmi_g4{};
DerivedD dmi_ga[2]{{}, {8}};
DerivedP ptr_g{&other, 9, 10};
DerivedBits bits_g{1, 2, 3};
DerivedBits bits_g2{4};
DerivedBits bits_ga[2]{{2, 3, 4}, {5, 6, 7}};
DerivedFromBits base_bits_g{1, 2, 3};
DerivedFromBits base_bits_nested{{2, 3}, 4};
DerivedFromBits base_bits_ga[2]{{1, 2, 3}, {4, 5, 6}};
DerivedDmiBits base_dmi_bits_g{2, 3, 4};
DerivedDmiBits base_dmi_bits_g2{5};

int main() {
    DerivedD dmi_l1{1};
    DerivedD dmi_l2{{2}, 3};
    DerivedD dmi_l3{{}, 4};
    DerivedD dmi_l4{};
    static DerivedD dmi_static{{6}, 7};
    DerivedD dmi_la[2] = {{8}, {}};
    DerivedP ptr_l{&other, 9, 10};
    static DerivedP ptr_static{&other, 11, 12};
    DerivedBits bits_l{1, 2, 3};
    DerivedBits bits_l2{4};
    DerivedBits bits_la[2] = {{5, 6, 7}, {2, 3, 4}};
    static DerivedBits bits_static{3, 4, 5};
    DerivedFromBits base_bits_l{1, 2, 3};
    DerivedFromBits base_bits_l_nested{{2, 3}, 4};
    static DerivedFromBits base_bits_static{5, 6, 7};
    DerivedDmiBits base_dmi_bits_l{2, 3, 4};
    DerivedDmiBits base_dmi_bits_l2{5};

    if (dmi_g1.a != 1 || dmi_g1.b != 6 || dmi_g1.c != 7) return 1;
    if (dmi_g2.a != 2 || dmi_g2.b != 6 || dmi_g2.c != 3) return 2;
    if (dmi_g3.a != 5 || dmi_g3.b != 6 || dmi_g3.c != 4) return 3;
    if (dmi_g4.a != 5 || dmi_g4.b != 6 || dmi_g4.c != 7) return 4;
    if (dmi_ga[0].a != 5 || dmi_ga[0].b != 6 || dmi_ga[0].c != 7) return 5;
    if (dmi_ga[1].a != 8 || dmi_ga[1].b != 6 || dmi_ga[1].c != 7) return 6;
    if (ptr_g.p != &other || *ptr_g.p != 25 || ptr_g.tail != 9 || ptr_g.c != 10) return 7;
    if (bits_g.a != 1 || bits_g.b != 2 || bits_g.c != 3) return 8;
    if (bits_g2.a != 4 || bits_g2.b != 0 || bits_g2.c != 0) return 9;
    if (bits_ga[0].a != 2 || bits_ga[0].b != 3 || bits_ga[0].c != 4) return 10;
    if (bits_ga[1].a != 5 || bits_ga[1].b != 6 || bits_ga[1].c != 7) return 11;
    if (base_bits_g.a != 1 || base_bits_g.b != 2 || base_bits_g.c != 3) return 12;
    if (base_bits_nested.a != 2 || base_bits_nested.b != 3 || base_bits_nested.c != 4) return 13;
    if (base_bits_ga[0].a != 1 || base_bits_ga[0].b != 2 || base_bits_ga[0].c != 3) return 14;
    if (base_bits_ga[1].a != 4 || base_bits_ga[1].b != 5 || base_bits_ga[1].c != 6) return 15;
    if (base_dmi_bits_g.a != 2 || base_dmi_bits_g.b != 3 || base_dmi_bits_g.c != 4) return 16;
    if (base_dmi_bits_g2.a != 5 || base_dmi_bits_g2.b != 2 || base_dmi_bits_g2.c != 3) return 17;

    if (dmi_l1.a != 1 || dmi_l1.b != 6 || dmi_l1.c != 7) return 18;
    if (dmi_l2.a != 2 || dmi_l2.b != 6 || dmi_l2.c != 3) return 19;
    if (dmi_l3.a != 5 || dmi_l3.b != 6 || dmi_l3.c != 4) return 20;
    if (dmi_l4.a != 5 || dmi_l4.b != 6 || dmi_l4.c != 7) return 21;
    if (dmi_static.a != 6 || dmi_static.b != 6 || dmi_static.c != 7) return 22;
    if (dmi_la[0].a != 8 || dmi_la[0].b != 6 || dmi_la[0].c != 7) return 23;
    if (dmi_la[1].a != 5 || dmi_la[1].b != 6 || dmi_la[1].c != 7) return 24;
    if (ptr_l.p != &other || *ptr_l.p != 25 || ptr_l.tail != 9 || ptr_l.c != 10) return 25;
    if (ptr_static.p != &other || *ptr_static.p != 25 || ptr_static.tail != 11 || ptr_static.c != 12) return 26;
    if (bits_l.a != 1 || bits_l.b != 2 || bits_l.c != 3) return 27;
    if (bits_l2.a != 4 || bits_l2.b != 0 || bits_l2.c != 0) return 28;
    if (bits_la[0].a != 5 || bits_la[0].b != 6 || bits_la[0].c != 7) return 29;
    if (bits_la[1].a != 2 || bits_la[1].b != 3 || bits_la[1].c != 4) return 30;
    if (bits_static.a != 3 || bits_static.b != 4 || bits_static.c != 5) return 31;
    if (base_bits_l.a != 1 || base_bits_l.b != 2 || base_bits_l.c != 3) return 32;
    if (base_bits_l_nested.a != 2 || base_bits_l_nested.b != 3 || base_bits_l_nested.c != 4) return 33;
    if (base_bits_static.a != 5 || base_bits_static.b != 6 || base_bits_static.c != 7) return 34;
    if (base_dmi_bits_l.a != 2 || base_dmi_bits_l.b != 3 || base_dmi_bits_l.c != 4) return 35;
    if (base_dmi_bits_l2.a != 5 || base_dmi_bits_l2.b != 2 || base_dmi_bits_l2.c != 3) return 36;
    return 0;
}
