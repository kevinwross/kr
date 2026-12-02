// <vector> `at`: the bounds-checked accessor throws `std::out_of_range` on a
// bad index, on both the mutable and the const receiver, and the vector stays
// usable after the handler runs. `operator[]` stays the unchecked spelling, so
// no out-of-range result is observable from it.
//
// A handler catches `out_of_range` directly, as its `logic_error` base and as
// `std::exception`, which is the hierarchy the header ships. The handler does
// not read `what()`: a virtual call on a standard exception caught by reference
// is a separate open defect (docs/stdlib.md), and it is not part of this
// fixture's contract. Returns 42.

#include <vector>
#include <stdexcept>
#include <exception>

int main() {
    // An empty vector has no valid index at all, so index 0 is out of range.
    std::vector<int> values;
    bool caught = false;
    try {
        values.at(0);
    } catch (std::out_of_range&) {
        caught = true;
    }
    if (!caught) return 1;

    // The vector is unchanged and still usable after the throw.
    if (!values.empty()) return 2;
    values.push_back(4);
    values.push_back(5);
    values.push_back(6);
    if (values.size() != 3) return 3;

    // The bound is size(), not capacity(): reserving extra storage does not
    // make the slot past the last element valid.
    values.reserve(16);
    caught = false;
    try {
        values.at(3);
    } catch (std::out_of_range&) {
        caught = true;
    }
    if (!caught) return 4;
    caught = false;
    try {
        values.at(16);
    } catch (std::out_of_range&) {
        caught = true;
    }
    if (!caught) return 5;

    // A const receiver selects the const overload and throws the same way.
    const std::vector<int>& view = values;
    caught = false;
    try {
        view.at(view.size());
    } catch (const std::out_of_range&) {
        caught = true;
    }
    if (!caught) return 6;

    // A handler for the `logic_error` base catches the derived exception.
    caught = false;
    try {
        view.at(99);
    } catch (std::logic_error&) {
        caught = true;
    }
    if (!caught) return 7;

    // A handler for `std::exception` catches it too, and after unwinding the
    // object is intact.
    caught = false;
    try {
        values.at(5);
    } catch (std::exception&) {
        caught = true;
    }
    if (!caught) return 8;
    if (values.size() != 3 || values[0] != 4 || values[2] != 6) return 9;

    // A valid index on both receivers reads the element and runs no handler.
    if (values.at(1) != 5) return 10;
    if (view.at(2) != 6) return 11;

    return 42;
}
