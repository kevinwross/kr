// Copy and move assignment are distinct overloads, and an implicit assignment
// recurses into a member array element-wise rather than copying its bytes.
//
// 1. A class whose copy assignment and move assignment are both defined out of
//    line selects the move assignment for an rvalue and the copy assignment for
//    an lvalue; they must be two functions, not one name redefined.
// 2. A move constructor declared beside a user copy assignment does not delete
//    the copy assignment, and moving from an rvalue constructs.
// 3. `to = from` on a class with an array member calls the element's own
//    assignment operator once per element.
//
// Returns 42 only when every count and value is exactly right.

static int copy_assignments = 0;
static int move_assignments = 0;
static int element_assignments = 0;

struct Element {
    int value;
    Element() : value(0) {}
    Element &operator=(const Element &other) {
        value = other.value + 1;
        element_assignments = element_assignments + 1;
        return *this;
    }
};

struct Boxed {
    Element items[2];
};

struct Tracked {
    int value;
    Tracked() : value(0) {}
    Tracked(Tracked &&other) : value(other.value) {}
    Tracked &operator=(const Tracked &other);
    Tracked &operator=(Tracked &&other);
};

Tracked &Tracked::operator=(const Tracked &other) {
    value = other.value + 1;
    copy_assignments = copy_assignments + 1;
    return *this;
}

Tracked &Tracked::operator=(Tracked &&other) {
    value = other.value + 2;
    move_assignments = move_assignments + 1;
    return *this;
}

int main() {
    int status = 0;
    {
        Tracked source;
        source.value = 10;
        Tracked copy_target;
        copy_target = source;
        if (copy_target.value != 11) {
            status = 1;
        }
        if (copy_assignments != 1 || move_assignments != 0) {
            status = 2;
        }
        Tracked move_target;
        move_target = std::move(source);
        if (move_target.value != 12) {
            status = 3;
        }
        if (move_assignments != 1 || copy_assignments != 1) {
            status = 4;
        }
        Tracked constructed(std::move(source));
        if (constructed.value != 10) {
            status = 5;
        }
    }
    {
        Boxed from;
        from.items[0].value = 1;
        from.items[1].value = 2;
        Boxed to;
        to.items[0].value = 0;
        to.items[1].value = 0;
        to = from;
        // Each element ran its own operator=, which adds one; a byte copy would
        // leave the original values (1 and 2).
        if (to.items[0].value != 2) {
            status = 6;
        }
        if (to.items[1].value != 3) {
            status = 7;
        }
        if (element_assignments != 2) {
            status = 8;
        }
    }
    return status == 0 ? 42 : status;
}
