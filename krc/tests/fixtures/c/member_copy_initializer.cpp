// An explicit member copy-initialiser runs the member's copy constructor
// through the hidden-pointer record boundary (ADR 0066).
//
// `Outer(const Outer& o) : inner(o.inner)` used to lower `o.inner` to a record
// value and hand it to a constructor selected without regard to the member's
// record type, so the IR verifier rejected the call with `call argument type
// mismatch`: the argument reached the constructor as a record value where the
// hidden pointer was expected. The member initialiser is now copy-initialisation
// of the member from `o.inner`, so the copy constructor runs exactly once per
// Outer copy and both objects are destroyed.
//
// Returns 42 only when every value and every count is exactly right.

static int inner_copies = 0;
static int inner_destroyed = 0;

struct Inner {
    int value;
    Inner() : value(1) {}
    Inner(const Inner &other) : value(other.value + 100) { ++inner_copies; }
    ~Inner() { ++inner_destroyed; }
};

struct Outer {
    Inner inner;
    Outer() {}
    Outer(const Outer &other) : inner(other.inner) {}
};

// The second shape that used to fail verification: a member type with only a
// converting constructor. The initialiser selected that constructor and passed
// `other.inner` as a record value where its `int` parameter (or a hidden pointer)
// belonged, so the IR verifier rejected the call. The initialiser is
// copy-initialisation of the member, not a constructor call.
struct PlainInner {
    int value;
    PlainInner(int start) : value(start) {}
};

struct PlainOuter {
    PlainInner inner;
    PlainOuter() : inner(5) {}
    PlainOuter(const PlainOuter &other) : inner(other.inner) {}
};

int main() {
    int status = 0;
    {
        Outer source;
        {
            // One copy construction for `copy.inner`, and `source` is untouched.
            Outer copy(source);
            if (copy.inner.value != 101) {
                status = 1;
            }
            if (source.inner.value != 1) {
                status = 2;
            }
            if (inner_copies != 1) {
                status = 3;
            }
        }
        // The inner object of the copy was destroyed at the end of its scope.
        if (inner_destroyed != 1) {
            status = 4;
        }
        Outer second(source);
        if (second.inner.value != 101) {
            status = 5;
        }
        if (inner_copies != 2) {
            status = 6;
        }
    }
    // `second.inner` and `source.inner` were destroyed at the end of the block.
    if (inner_destroyed != 3) {
        status = 7;
    }
    {
        // A member whose class has only a converting constructor is copied
        // member-wise: the copy-initialiser names the source object, so no
        // converting constructor is called with a record argument.
        PlainOuter plain_source;
        PlainOuter plain_copy(plain_source);
        if (plain_copy.inner.value != 5) {
            status = 8;
        }
    }
    return status == 0 ? 42 : status;
}
