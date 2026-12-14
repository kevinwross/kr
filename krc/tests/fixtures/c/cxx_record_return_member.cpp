// Data member access on a record returned by a call reads the returned value's
// temporary, not a pointer reconstructed from its first word (G-227). A direct
// call, a member call, a member call on a call-result base, a reference-returning
// call, and a nested record member are covered, including a member store through
// a returned record's address. Returns 42 when every check holds and a distinct
// nonzero code for the first failure.

struct Pair {
    int first;
    int second;
};

struct Inner {
    int x;
    int y;
};

struct Outer {
    Inner inner;
    Pair pair;
};

struct Box {
    Pair get() {
        Pair p;
        p.first = 7;
        p.second = 8;
        return p;
    }
    int value() {
        return 9;
    }
};

typedef Pair (*Maker)();
typedef Pair& (*RefMaker)();

Pair stored = {10, 11};

Pair make_pair() {
    Pair p;
    p.first = 5;
    p.second = 6;
    return p;
}

Box make_box() {
    Box box;
    return box;
}

Pair& pair_ref() {
    return stored;
}

Outer make_outer() {
    Outer outer;
    outer.inner.x = 21;
    outer.inner.y = 22;
    outer.pair.first = 23;
    outer.pair.second = 24;
    return outer;
}

int main() {
    // Direct function call returning a record.
    if (make_pair().first != 5 || make_pair().second != 6) {
        return 1;
    }

    // Member call returning a record (the base is an object).
    Box box;
    if (box.get().first != 7 || box.get().second != 8) {
        return 2;
    }

    // Member call returning a record, on a call-result base.
    if (make_box().get().first != 7 || make_box().get().second != 8) {
        return 3;
    }

    // Member call on a call-result base returning a scalar.
    if (make_box().value() != 9) {
        return 4;
    }

    // A reference-returning call names its referent: reading and writing a
    // member goes to the stored object and must not copy it.
    if (pair_ref().first != 10 || pair_ref().second != 11) {
        return 5;
    }
    pair_ref().second = 12;
    if (stored.first != 10 || stored.second != 12) {
        return 6;
    }
    if (pair_ref().second != 12) {
        return 7;
    }

    // Calls through function pointers: a record value is materialised for the
    // member read, and a record reference still names the stored object.
    Maker maker = make_pair;
    if (maker().first != 5 || maker().second != 6) {
        return 11;
    }
    RefMaker ref_maker = pair_ref;
    if (ref_maker().second != 12) {
        return 12;
    }
    ref_maker().second = 13;
    if (stored.second != 13 || pair_ref().second != 13) {
        return 13;
    }

    // A nested record member of a call-returned aggregate, and a member below a
    // member call on a call-result base.
    if (make_outer().inner.x != 21 || make_outer().inner.y != 22) {
        return 8;
    }
    if (make_outer().pair.first != 23 || make_outer().pair.second != 24) {
        return 9;
    }

    // A member store through a returned temporary writes the temporary, not
    // some address taken from its first word.
    make_pair().second = 60;
    if (make_pair().second != 6) {
        return 10;
    }

    return 42;
}
