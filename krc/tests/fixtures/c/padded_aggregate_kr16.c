// A record field is at the offset its layout gives it, not at the sum of the
// sizes of the fields before it: every field starts on its own alignment
// boundary, so a field that follows a narrower one is padded forward. The
// initialiser stores through a struct-field getelementptr and the reads below
// address the bytes the layout names, so a wrong offset shows up as a field that
// reads back zero. The reads go through a global, a run-time-loaded pointer, a
// run-time array index and a local, which covers the shapes the offset is used
// in. Returns 42 only when every check passes; otherwise the failing bit is the
// exit status.
//
// KR16's `short` and `int` are both two bytes, aligned to two, so
// `struct Small { char c; short s; }` pads `s` to offset 2.

struct Small {
    char c;
    short s;
};

struct Pair {
    char c;
    int i;
};

struct Nested {
    char tag;
    struct Small inner;
    short tail;
};

struct Small small = { 1, 2 };
struct Small smalls[3] = { { 3, 4 }, { 5, 6 }, { 7, 8 } };
struct Pair pair = { 9, 10 };
struct Nested nested = { 11, { 12, 13 }, 14 };

int read_small(struct Small *value) { return value->s; }

int read_pair(struct Pair *value) { return value->i; }

int read_nested(struct Nested *value) { return value->inner.s + value->tail; }

int main(void) {
    struct Small local = { 15, 16 };
    int index = 2;
    int status = 0;
    if (small.s != 2) {
        status |= 1;
    }
    if (read_small(&small) != 2) {
        status |= 2;
    }
    if (smalls[index].s != 8) {
        status |= 4;
    }
    if (read_small(&smalls[1]) != 6) {
        status |= 8;
    }
    if (pair.i != 10) {
        status |= 16;
    }
    if (read_pair(&pair) != 10) {
        status |= 32;
    }
    if (nested.inner.s != 13) {
        status |= 64;
    }
    if (nested.tail != 14) {
        status |= 128;
    }
    if (read_nested(&nested) != 27) {
        status |= 256;
    }
    if (local.s != 16) {
        status |= 512;
    }
    return status == 0 ? 42 : status;
}
