// A 32-bit field that follows a `char` starts on a four-byte boundary: `long`
// is 32 bits on this target, and the front end aligns a scalar by its width,
// capped at eight (`min(sizeof, 8)`), so `l` is at offset 4 and the record is
// eight bytes. The back end's field offset and record stride must name the same
// bytes.
//
// An aggregate initialiser stores each member through a struct-index
// getelementptr, whose offset the back end computes, while a member read uses
// the byte offset the front end computed. The initialised global and local below
// therefore pass only when the back end's field offset is 4.
//
// The backing object is a data image the front end lays out: four `long`s at
// bytes 0, 4, 8 and 12, which is the record layout above written as longs. The
// reads below address it through the back end: `records[0].l` uses the field
// offset and `records[1]` adds the record stride, so the program passes only
// when the back end's record size is 8.
//
// Returns 42 when every check passes; otherwise the failing bit is the exit
// status.

struct PaddedLong {
    char c;
    long l;
};

struct PaddedLong initialised = { 5, 6 };

long backing[4] = { 1, 2, 3, 4 };

int main(void) {
    struct PaddedLong local = { 7, 8 };
    struct PaddedLong *records = (struct PaddedLong *)backing;
    int status = 0;
    if (sizeof(struct PaddedLong) != 8) {
        status |= 1;
    }
    if (initialised.c != 5) {
        status |= 2;
    }
    if (initialised.l != 6) {
        status |= 4;
    }
    if (local.c != 7) {
        status |= 8;
    }
    if (local.l != 8) {
        status |= 16;
    }
    if (records[0].c != 1) {
        status |= 32;
    }
    if (records[0].l != 2) {
        status |= 64;
    }
    if (records[1].c != 3) {
        status |= 128;
    }
    if (records[1].l != 4) {
        status |= 256;
    }
    return status == 0 ? 42 : status;
}
