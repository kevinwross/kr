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
// KR216's `int` is two bytes, so `struct Small { char c; int i; }` pads `i` to
// offset 2.

struct Small {
    char c;
    int i;
};

struct Nested {
    char tag;
    struct Small inner;
    int tail;
};

struct Small small = { 1, 2 };
struct Small smalls[3] = { { 3, 4 }, { 5, 6 }, { 7, 8 } };
struct Nested nested = { 11, { 12, 13 }, 14 };

int read_small(struct Small *value) { return value->i; }

int read_nested(struct Nested *value) { return value->inner.i + value->tail; }

int main(void) {
    struct Small local = { 15, 16 };
    int index = 2;
    int status = 0;
    if (small.i != 2) {
        status |= 1;
    }
    if (read_small(&small) != 2) {
        status |= 2;
    }
    if (smalls[index].i != 8) {
        status |= 4;
    }
    if (read_small(&smalls[1]) != 6) {
        status |= 8;
    }
    if (nested.inner.i != 13) {
        status |= 16;
    }
    if (nested.tail != 14) {
        status |= 32;
    }
    if (read_nested(&nested) != 27) {
        status |= 64;
    }
    if (local.i != 16) {
        status |= 128;
    }
    return status == 0 ? 42 : status;
}
