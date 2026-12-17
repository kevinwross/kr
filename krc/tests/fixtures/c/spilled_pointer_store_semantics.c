// Expected: exit 42; no output.

// A pointer store whose base and value sit in far KR232 frame homes.
// Regression for the folded-GEP store fallback: materializing the value used
// R7 as an address scratch and clobbered the target address already in R7.
#include <stdlib.h>

struct H { unsigned int size; struct H *next; };

static int sink;

static void set_next(struct H *end, struct H *value, int n) {
    // These locals keep both operands live across the allocation calls and push
    // their homes beyond the direct KR232 frame displacement.
    struct H *p0 = end, *p1 = end, *p2 = end, *p3 = end;
    struct H *p4 = end, *p5 = end, *p6 = end, *p7 = end;
    struct H *p8 = end, *p9 = end, *p10 = end, *p11 = end;
    struct H *p12 = end, *p13 = end, *p14 = end, *p15 = end;
    struct H *p16 = end, *p17 = end, *p18 = end, *p19 = end;
    struct H *p20 = end, *p21 = end, *p22 = end, *p23 = end;
    struct H *p24 = end, *p25 = end;
    int a0 = n + 1, a1 = n + 2, a2 = n + 3, a3 = n + 4;
    int a4 = n + 5, a5 = n + 6, a6 = n + 7, a7 = n + 8;
    int a8 = n + 9, a9 = n + 10, a10 = n + 11, a11 = n + 12;
    int a12 = n + 13, a13 = n + 14, a14 = n + 15, a15 = n + 16;
    int a16 = n + 17, a17 = n + 18, a18 = n + 19, a19 = n + 20;
    int a20 = n + 21, a21 = n + 22, a22 = n + 23, a23 = n + 24;
    int a24 = n + 25, a25 = n + 26;
    void *q0 = malloc(8);
    void *q1 = malloc(8);
    struct H *e = (struct H *)((unsigned char *)end + (n & 1));
    struct H *v = (struct H *)((unsigned char *)value + (n & 1));
    e->next = v;
    int ok = e->next == v;
    sink += (unsigned int)p0 + (unsigned int)p1 + (unsigned int)p2 + (unsigned int)p3 + (unsigned int)p4 + (unsigned int)p5 + (unsigned int)p6 + (unsigned int)p7 + (unsigned int)p8 + (unsigned int)p9 + (unsigned int)p10 + (unsigned int)p11 + (unsigned int)p12 + (unsigned int)p13 + (unsigned int)p14 + (unsigned int)p15 + (unsigned int)p16 + (unsigned int)p17 + (unsigned int)p18 + (unsigned int)p19 + (unsigned int)p20 + (unsigned int)p21 + (unsigned int)p22 + (unsigned int)p23 + (unsigned int)p24 + (unsigned int)p25;
    sink += a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10 + a11 + a12 + a13 + a14 + a15 + a16 + a17 + a18 + a19 + a20 + a21 + a22 + a23 + a24 + a25;
    free(q0);
    free(q1);
    if (!ok) sink = 1;
}

int main(void) {
    struct H a;
    struct H b;
    a.size = 1; a.next = 0;
    b.size = 2; b.next = 0;
    void (*fn)(struct H *, struct H *, int) = set_next;
    fn(&a, &b, 4);
    return a.next == &b ? 42 : 18;
}
