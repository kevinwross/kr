/*
 * Prefix/postfix ++ and -- on bit-fields and C _Bool, plus unary +, - and ~ on
 * bit-field operands.
 *
 * ++/-- on a bit-field is E1 += 1 / E1 -= 1: the field promotes by its width,
 * the operation runs in that type, and the result converts back to the field.
 * On _Bool the conversion back is a truth test, so true++ stays true and
 * false-- becomes true. Unary operators likewise promote a bit-field by its
 * width: on KR216 `~(x.ub:3)` with x.ub = 5 is the int -6, not the unsigned
 * 16-bit 65530.
 *
 * A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stdio.h>

static int failures;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}
#define CHECK(expression, id) check((expression), (id))

static volatile long vlong;
static long rt_long(long value) {
    vlong = value;
    return vlong;
}

struct small_bits {
    unsigned int ub : 3;
    int sb : 4;
};

struct wide16_bits {
    unsigned int u : 16;
};

struct bool_bits {
    _Bool a : 1;
    _Bool b : 1;
    unsigned int c : 3;
};

#if defined(__kr216__)
#define INT_FULL_BITS 16
#define FULL_MAX 0xFFFFu
#else
#define INT_FULL_BITS 32
#define FULL_MAX 0xFFFFFFFFu
#endif

struct full_bits {
    unsigned int u : INT_FULL_BITS;
};

static struct bool_bits global_initialized = {1, 0, 6};

int main(void) {
    struct small_bits x;
    x.ub = 0;
    x.sb = 0;

    /* Postfix yields the old field value; prefix yields the new one. */
    x.ub = 3;
    x.sb = -2;
    int post = x.ub++;
    CHECK(post == 3, 1);
    CHECK(x.ub == 4, 2);
    CHECK(x.sb == -2, 3);
    int pre = ++x.ub;
    CHECK(pre == 5, 4);
    CHECK(x.ub == 5, 5);
    CHECK(x.sb == -2, 6);

    /* Wrapping happens in the field width, not in a whole storage word. */
    x.ub = 7;
    post = x.ub++;
    CHECK(post == 7, 7);
    CHECK(x.ub == 0, 8);
    CHECK(x.sb == -2, 9);
    pre = ++x.ub;
    CHECK(pre == 1, 10);
    CHECK(x.ub == 1, 11);
    CHECK(x.sb == -2, 12);

    /* Signed field: in-range values and the four-bit wrap. */
    x.sb = -2;
    int spost = x.sb++;
    CHECK(spost == -2, 13);
    CHECK(x.sb == -1, 14);
    CHECK(x.ub == 1, 15);
    int spre = ++x.sb;
    CHECK(spre == 0, 16);
    CHECK(x.sb == 0, 17);
    CHECK(x.ub == 1, 18);
    x.sb = -1;
    spost = x.sb--;
    CHECK(spost == -1, 19);
    CHECK(x.sb == -2, 20);
    spre = --x.sb;
    CHECK(spre == -3, 21);
    CHECK(x.sb == -3, 22);
    x.sb = 7;
    spre = ++x.sb;
    CHECK(spre == -8, 23);
    CHECK(x.sb == -8, 24);
    CHECK(x.ub == 1, 25);
    x.sb = 7;
    spost = x.sb++;
    CHECK(spost == 7, 26);
    CHECK(x.sb == -8, 27);
    x.sb = -8;
    spre = --x.sb;
    CHECK(spre == 7, 28);
    CHECK(x.sb == 7, 29);
    x.sb = -8;
    spost = x.sb--;
    CHECK(spost == -8, 30);
    CHECK(x.sb == 7, 31);

    /* Full-width unsigned field wraps at the target's int width. */
    struct full_bits full;
    full.u = 0;
    unsigned int full_pre = --full.u;
    CHECK(full_pre == FULL_MAX, 32);
    CHECK(full.u == FULL_MAX, 33);
    full.u = FULL_MAX;
    unsigned int full_post = full.u++;
    CHECK(full_post == FULL_MAX, 34);
    CHECK(full.u == 0, 35);
    full_pre = ++full.u;
    CHECK(full_pre == 1, 36);
    CHECK(full.u == 1, 37);

    /* C _Bool: the incremented/decremented int converts back as a truth test. */
    _Bool b = 1;
    int bpost = b++;
    CHECK(bpost == 1, 38);
    CHECK((int)b == 1, 39);
    int bpre = ++b;
    CHECK(bpre == 1, 40);
    CHECK((int)b == 1, 41);
    b = 1;
    bpost = b--;
    CHECK(bpost == 1, 42);
    CHECK((int)b == 0, 43);
    b = 1;
    bpre = --b;
    CHECK(bpre == 0, 44);
    CHECK((int)b == 0, 45);
    b = 0;
    bpost = b++;
    CHECK(bpost == 0, 46);
    CHECK((int)b == 1, 47);
    b = 0;
    bpost = b--;
    CHECK(bpost == 0, 48);
    CHECK((int)b == 1, 49);
    b = 0;
    bpre = --b;
    CHECK(bpre == 1, 50);
    CHECK((int)b == 1, 51);
    b = 0;
    bpre = ++b;
    CHECK(bpre == 1, 52);
    CHECK((int)b == 1, 53);

    /* _Bool bit-fields follow the same truth test and preserve neighbours. */
    struct bool_bits bb;
    bb.a = 0;
    bb.b = 0;
    bb.c = 0;
    bb.a = 1;
    bb.b = 1;
    bb.c = 5;
    int pba = bb.a++;
    CHECK(pba == 1, 54);
    CHECK((int)bb.a == 1, 55);
    CHECK((int)bb.b == 1, 56);
    CHECK((unsigned)bb.c == 5, 57);
    int pbb = ++bb.b;
    CHECK(pbb == 1, 58);
    CHECK((int)bb.b == 1, 59);
    bb.a = 0;
    int mba = bb.a--;
    CHECK(mba == 0, 60);
    CHECK((int)bb.a == 1, 61);
    CHECK((int)bb.b == 1, 62);
    bb.b = 1;
    int mbb = --bb.b;
    CHECK(mbb == 0, 63);
    CHECK((int)bb.b == 0, 64);
    CHECK((int)bb.a == 1, 65);
    bb.c = 7;
    int pbc = bb.c++;
    CHECK(pbc == 7, 66);
    CHECK((unsigned)bb.c == 0, 67);
    CHECK((int)bb.a == 1, 68);
    CHECK((int)bb.b == 0, 69);

    /* A _Bool bit-field initializer writes its shared byte without losing
       the neighbouring fields. */
    struct bool_bits initialized = {1, 1, 5};
    CHECK((int)initialized.a == 1, 89);
    CHECK((int)initialized.b == 1, 90);
    CHECK((unsigned)initialized.c == 5, 91);
    CHECK((int)global_initialized.a == 1, 92);
    CHECK((int)global_initialized.b == 0, 93);
    CHECK((unsigned)global_initialized.c == 6, 94);

    /* Unary operators use width-based promotion for bit-field operands. */
    struct small_bits y;
    y.ub = 5;
    y.sb = -5;
    long not_ub = (long)(~y.ub);
    long neg_ub = (long)(-y.ub);
    long pos_ub = (long)(+y.ub);
    long not_sb = (long)(~y.sb);
    long neg_sb = (long)(-y.sb);
    long pos_sb = (long)(+y.sb);
    CHECK(not_ub == -6, 70);
    CHECK(neg_ub == -5, 71);
    CHECK(pos_ub == 5, 72);
    CHECK(not_sb == 4, 73);
    CHECK(neg_sb == 5, 74);
    CHECK(pos_sb == -5, 75);
    long nested_not = (long)(~(-y.ub));
    long nested_neg = (long)(-(~y.ub));
    CHECK(nested_not == 4, 76);
    CHECK(nested_neg == 6, 77);

    /* The width promotion also applies when the bit-field value is an operand
       of a normal binary expression, not only to a unary operator. */
    y.ub = 5;
    long binary_div = (long)(y.ub / -1);
    long binary_add = (long)(y.ub + (-10));
    long binary_cmp = (long)((y.ub > -1) ? 1 : 0);
    CHECK(binary_div == -5, 78);
    CHECK(binary_add == -5, 79);
    CHECK(binary_cmp == 1, 80);

    /* A 16-bit unsigned field: on KR216 int is 16 bits, so the field promotes
       to unsigned int; on the 32-bit targets it promotes to int. */
    struct wide16_bits w;
    w.u = 5;
    long wnot = (long)(~w.u);
    long wneg = (long)(-w.u);
    long wpos = (long)(+w.u);
#if defined(__kr216__)
    CHECK(wnot == 65530, 81);
    CHECK(wneg == 65531, 82);
#else
    CHECK(wnot == -6, 81);
    CHECK(wneg == -5, 82);
#endif
    CHECK(wpos == 5, 83);

    w.u = (unsigned int)rt_long(0x8000);
    long wnot2 = (long)(~w.u);
    long wneg2 = (long)(-w.u);
#if defined(__kr216__)
    CHECK(wnot2 == 32767, 84);
    CHECK(wneg2 == 32768, 85);
#else
    CHECK(wnot2 == -32769, 84);
    CHECK(wneg2 == -32768, 85);
#endif

    /* Unary promotion also follows a _Bool bit-field's one-bit width. */
    bb.a = 1;
    bb.b = 1;
    bb.c = 5;
    long not_ba = (long)(~bb.a);
    long neg_bb = (long)(-bb.b);
    long not_bc = (long)(~bb.c);
    CHECK(not_ba == -2, 86);
    CHECK(neg_bb == -1, 87);
    CHECK(not_bc == -6, 88);

    /* Summary values are the same on every target. */
    y.ub = 5;
    y.sb = -5;
    x.ub = 3;
    int out_post = x.ub++;
    int out_pre = ++x.ub;
    printf("bitunary %ld %ld %ld %ld %d %d\n", (long)(~y.ub), (long)(-y.ub),
           (long)(~y.sb), (long)(-y.sb), out_post, out_pre);
    return failures == 0 ? 0 : 1;
}
