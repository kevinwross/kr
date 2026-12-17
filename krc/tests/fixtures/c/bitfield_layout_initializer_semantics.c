/*
 * Bit-field record layout and initializer path.
 *
 * A bit-field record's IR type must follow Sema's packed layout, not give each
 * bit-field a whole word. Before the fix: `sizeof(array)` was computed from the
 * inflated IR layout, a non-bit-field member after bit-fields was initialized
 * through a mismatched IR field index (reading back zero), and global bit-field
 * records stayed on a run-time initializer that a non-main TU never runs. The
 * record is now a byte-coverage IR type of Sema's size; member writes and reads
 * both use Sema's byte offsets, and constant initializers pack bits into the
 * object's data image. Union bit-field members also start at bit zero and set
 * only their own bits.
 *
 * Expected transcript: bfl 42 6 77 22 7 6
 * A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stddef.h>
#include <stdio.h>

struct S {
    unsigned a : 3;
    unsigned b : 5;
    unsigned c : 8;
};

struct M {
    unsigned a : 3;
    unsigned b : 5;
    int x;
};

struct P {
    unsigned char c;
    struct S s;
};

struct Outer {
    int before;
    struct M m;
    int after;
};

union U {
    unsigned a : 3;
    unsigned b : 5;
    int x;
};

union V {
    signed a : 3;
    int x;
};

struct S gs = {5, 17, 0xAB};
struct M gm = {5, 17, 42};
struct M garr[2] = {{1, 2, 3}, {4, 5, 6}};
struct P gp = {0x7F, {5, 17, 0xAB}};
struct Outer go = {11, {5, 17, 42}, 22};
union U gu = {.a = 5};
union V gv = {.a = -1};

static int failures;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}
#define CHECK(expression, id) check((expression), (id))

static int sum_m(struct M m) {
    return (int)m.a * 100 + (int)m.b * 10 + m.x;
}

static int static_local_m(void) {
    static struct M sm = {5, 17, 42};
    static union V sv = {.a = -1};
    static struct M sa[2] = {{1, 2, 3}, {4, 5, 6}};
    return (sm.x == 42 && sv.x == 7 && sa[1].x == 6) ? 0 : 1;
}

int main(void) {
    /* Packed layout agrees with the types Sema lays out. */
    CHECK(sizeof(struct S) == sizeof(unsigned int), 1);
    CHECK(sizeof(struct M) == sizeof(struct S) + sizeof(int), 2);
    CHECK(sizeof(struct M[2]) == sizeof(struct M) * 2, 3);
    CHECK(sizeof(garr) == sizeof(struct M[2]), 4);
    CHECK(sizeof(garr) / sizeof(garr[0]) == 2, 5);
    CHECK(sizeof(struct P) == sizeof(unsigned int) + sizeof(struct S), 6);
    CHECK(sizeof(struct Outer) == sizeof(int) * 2 + sizeof(struct M), 7);
    CHECK(offsetof(struct M, x) == sizeof(struct S), 8);
    CHECK(sizeof(union U) == sizeof(int) && sizeof(union V) == sizeof(int), 9);

    /* Global constant initializers: bit-fields packed, mixed members kept at
       their Sema byte offsets. */
    CHECK((int)gs.a == 5 && (int)gs.b == 17 && (int)gs.c == 0xAB, 10);
    CHECK((int)gm.a == 5 && (int)gm.b == 17 && gm.x == 42, 11);
    CHECK((int)garr[0].a == 1 && (int)garr[0].b == 2 && garr[0].x == 3, 12);
    CHECK((int)garr[1].a == 4 && (int)garr[1].b == 5 && garr[1].x == 6, 13);
    CHECK((int)gp.c == 0x7F && (int)gp.s.a == 5 && (int)gp.s.b == 17 &&
              (int)gp.s.c == 0xAB,
          14);
    CHECK(go.before == 11 && go.after == 22, 15);
    CHECK((int)go.m.a == 5 && (int)go.m.b == 17 && go.m.x == 42, 16);

    /* Union bit-field members start at bit zero; a negative 3-bit field sets
       only its own bits over the zeroed union image. */
    CHECK((int)gu.a == 5 && (int)gu.b == 5 && gu.x == 5, 17);
    CHECK((int)gv.a == -1 && gv.x == 7, 18);
    CHECK(sum_m(gm) == 712, 19);
    CHECK(sum_m(garr[1]) == 456, 20);

    /* Automatic and designated runtime initializers. */
    struct M lm = {1, 2, 99};
    struct M ld = {.x = 77, .a = 3, .b = 4};
    struct M lz = {.x = 55};
    int runtime = 21;
    struct M lr = {runtime & 7, runtime & 31, runtime * 2};
    CHECK((int)lm.a == 1 && (int)lm.b == 2 && lm.x == 99, 21);
    CHECK((int)ld.a == 3 && (int)ld.b == 4 && ld.x == 77, 22);
    CHECK((int)lz.a == 0 && (int)lz.b == 0 && lz.x == 55, 23);
    CHECK((int)lr.a == 5 && (int)lr.b == 21 && lr.x == 42, 24);
    struct M la[2] = {{1, 2, 3}, {4, 5, 6}};
    CHECK((int)la[1].a == 4 && (int)la[1].b == 5 && la[1].x == 6, 25);
    struct Outer lo = {11, {5, 17, 42}, 22};
    struct Outer lod = {.before = 6, .m = {.b = 2, .x = 33}, .after = 5};
    CHECK(lo.before == 11 && (int)lo.m.a == 5 && lo.m.x == 42 &&
              lo.after == 22,
          26);
    CHECK(lod.before == 6 && (int)lod.m.a == 0 && (int)lod.m.b == 2 &&
              lod.m.x == 33 && lod.after == 5,
          27);
    CHECK(static_local_m() == 0, 28);

    /* Union runtime initializers set only the selected bit-field's bits. */
    union U lu = {.a = 6};
    union V lv = {.a = -1};
    CHECK((int)lu.a == 6 && (int)lu.b == 6 && lu.x == 6, 29);
    CHECK((int)lv.a == -1 && lv.x == 7, 30);

    printf("bfl %d %d %d %d %d %d\n", gm.x, garr[1].x, ld.x, go.after, gv.x,
           (int)lu.b);
    return failures == 0 ? 0 : 1;
}
