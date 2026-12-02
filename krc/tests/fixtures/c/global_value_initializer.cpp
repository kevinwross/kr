// A file-scope direct-initialisation with an argument list calls the
// constructor that matches the arguments: `S by_value(5);` runs `S(int)`, not
// the default constructor the implicit-construction path used to register for
// any class that had one. `S braced{7};` takes the same path.
//
// The counters prove which constructor ran: a default construction of either
// argument-initialised object would make `defaults` three and `valued` zero,
// and the objects would hold 1 instead of 5 and 7.
//
// The shapes this fix must not disturb are here too: a plain default
// construction, a copy-initialisation from a same-type lvalue (which still
// selects the copy constructor, not the constructor that happens to match the
// argument count), and an aggregate initialiser for a record with no
// constructor.
//
// Returns 42 only when every object holds its value and each constructor ran
// exactly the expected number of times.

static int defaults = 0;
static int valued = 0;
static int copies = 0;

struct S {
    int value;
    S() : value(1) { ++defaults; }
    S(int v) : value(v) { ++valued; }
    S(const S &other) : value(other.value + 100) { ++copies; }
};

struct P {
    int a;
    int b;
};

struct P aggregate = { 3, 4 };

S by_default;
S by_value(5);
S braced{ 7 };
S original;
S copied(original);

int main() {
    int status = 0;
    if (by_default.value != 1) {
        status |= 1;
    }
    if (by_value.value != 5) {
        status |= 2;
    }
    if (braced.value != 7) {
        status |= 4;
    }
    if (original.value != 1) {
        status |= 8;
    }
    if (copied.value != 101) {
        status |= 16;
    }
    if (defaults != 2) {
        status |= 32;
    }
    if (valued != 2) {
        status |= 64;
    }
    if (copies != 1) {
        status |= 128;
    }
    if (aggregate.a != 3 || aggregate.b != 4) {
        status |= 256;
    }
    return status == 0 ? 42 : status;
}
