// C++ bit-field class with ordinary member functions. Implicit member names,
// `this->member`, and member writes inside a method must all carry the
// bit-field width/sign metadata; the layout is Sema's packed size, so an array
// stride is sizeof(C), not the sum of whole-word fields. Records with a user
// constructor or destructor keep the legacy layout and are not exercised here.
//
// Expected transcript: bfm 64 6 12 2
// A failure prints FAIL <id> and makes main return 1.

#include <stdio.h>

struct C {
    unsigned a : 3;
    unsigned b : 5;
    int x;
    unsigned sum() const { return a + b + (unsigned)x; }
    unsigned via_this() const { return this->a + this->b + (unsigned)this->x; }
    void set(unsigned a_, unsigned b_, int x_) {
        a = a_;
        b = b_;
        x = x_;
    }
};

struct C g = {5, 17, 42};

int main() {
    struct C l = {1, 2, 3};
    struct C m = {0, 0, 0};
    m.set(3, 4, 5);
    const unsigned gv = g.sum();
    const unsigned lv = l.sum();
    const unsigned lthis = l.via_this();
    const unsigned mv = m.sum();
    const unsigned ratio =
        static_cast<unsigned>(sizeof(struct C[2]) / sizeof(struct C));
    printf("bfm %u %u %u %u\n", gv, lv, mv, ratio);
    if (gv != 64u || lv != 6u || lthis != 6u || mv != 12u || ratio != 2u) {
        printf("FAIL 1\n");
        return 1;
    }
    if (sizeof(struct C) != sizeof(unsigned int) + sizeof(int)) {
        printf("FAIL 2\n");
        return 1;
    }
    return 0;
}
