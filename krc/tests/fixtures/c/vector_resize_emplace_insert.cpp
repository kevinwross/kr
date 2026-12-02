// <vector> growth, bounds-checked access, in-place append, and the fill and
// range forms of `insert`.
//
// `at` returns the element and throws `std::out_of_range` on a bad index;
// `operator[]` stays unchecked. `resize(n)` value-initialises the new elements
// (a zero for a scalar), `resize(n, value)` assigns `value` into them, and
// shrinking destroys the trailing elements. `emplace_back()` constructs the new
// last element in place, so no copy assignment runs before it is usable. The
// fill form `insert(position, count, value)` and the range form
// `insert(position, first, last)` are checked against repeated single inserts,
// including the reallocation of a full vector.
//
// The record section counts constructions, assignments and destructions, so a
// raw field copy, a missing destructor or an out-of-place append fails it.
// Returns 42 when every check holds.

#include <vector>

static int constructions = 0;
static int assignments = 0;
static int destructions = 0;

struct Item {
    int value;
    Item() : value(0) { ++constructions; }
    explicit Item(int start) : value(start) { ++constructions; }
    Item(const Item& other) : value(other.value) { ++constructions; }
    Item& operator=(const Item& other) {
        value = other.value;
        ++assignments;
        return *this;
    }
    ~Item() { ++destructions; }
};

int main() {
    {
        // `at` is the checked accessor: a valid index reads and writes the
        // element, and `operator[]` stays the bounds-free spelling.
        std::vector<int> values;
        values.push_back(4);
        values.push_back(5);
        values.push_back(6);
        if (values.at(0) != 4 || values.at(2) != 6) return 1;
        values.at(1) = 50;
        if (values[1] != 50) return 2;
        if (values.at(0) != values[0]) return 3;
    }

    {
        // Growing resize value-initialises each new slot; shrinking destroys
        // the trailing elements.
        std::vector<int> values;
        values.push_back(4);
        values.push_back(5);
        values.push_back(6);
        values.resize(5);
        if (values.size() != 5) return 4;
        if (values.at(3) != 0 || values.at(4) != 0) return 5;
        if (values[0] != 4 || values[2] != 6) return 6;
        values.resize(2);
        if (values.size() != 2 || values[0] != 4 || values[1] != 5) return 7;

        // The fill form assigns its value into every new slot, and a resize
        // that mixes growth with existing elements keeps the existing ones.
        std::vector<int> filled;
        filled.resize(3, 7);
        if (filled.size() != 3 || filled[0] != 7 || filled[2] != 7) return 8;
        filled.push_back(9);
        filled.resize(5, 1);
        if (filled.size() != 5) return 9;
        if (filled[0] != 7 || filled[3] != 9) return 10;
        if (filled[4] != 1) return 11;
        filled.resize(1);
        if (filled.size() != 1 || filled[0] != 7) return 12;
        filled.resize(0);
        if (!filled.empty()) return 13;
    }

    {
        // `emplace_back()` constructs the element in place; its reference is
        // the new element, so the direct write reaches it.
        std::vector<int> emplaced;
        emplaced.emplace_back() = 3;
        emplaced.emplace_back() = 4;
        if (emplaced.size() != 2) return 14;
        if (emplaced[0] != 3 || emplaced[1] != 4) return 15;
        emplaced.emplace_back();
        if (emplaced.size() != 3 || emplaced[2] != 0) return 16;
    }

    {
        // Fill insert equals the same number of single inserts at the same
        // growing position, and returns the first inserted element.
        std::vector<int> single;
        single.push_back(10);
        single.push_back(20);
        single.insert(single.begin() + 1, 15);
        single.insert(single.begin() + 2, 15);

        std::vector<int> filled;
        filled.push_back(10);
        filled.push_back(20);
        int* first = filled.insert(filled.begin() + 1, 2, 15);
        if (first != filled.begin() + 1) return 17;
        if (filled.size() != single.size()) return 18;
        if (filled.size() != 4) return 19;
        if (filled[0] != 10 || filled[1] != 15) return 20;
        if (filled[2] != 15 || filled[3] != 20) return 21;

        // A zero count is a no-op that returns the position.
        int* none = filled.insert(filled.begin(), 0, 99);
        if (none != filled.begin()) return 22;
        if (filled.size() != 4) return 23;

        // Inserting at end() appends the count.
        filled.insert(filled.end(), 2, 30);
        if (filled.size() != 6) return 24;
        if (filled[4] != 30 || filled[5] != 30) return 25;

        // Inserting into a full vector reallocates and keeps every value.
        std::vector<int> grown;
        grown.push_back(1);
        grown.push_back(2);
        grown.push_back(3);
        grown.push_back(4);
        if (grown.size() != grown.capacity()) return 26;
        const size_t old_capacity = grown.capacity();
        grown.insert(grown.begin() + 2, 2, 9);
        if (grown.capacity() <= old_capacity) return 27;
        if (grown.size() != 6) return 28;
        if (grown[0] != 1 || grown[1] != 2) return 29;
        if (grown[2] != 9 || grown[3] != 9) return 30;
        if (grown[4] != 3 || grown[5] != 4) return 31;
    }

    {
        // Range insert equals the same number of single inserts, whether the
        // source is an array or another vector, and the empty range is a
        // no-op.
        int source[3];
        source[0] = 7;
        source[1] = 8;
        source[2] = 9;

        std::vector<int> single;
        single.push_back(1);
        single.push_back(4);
        single.insert(single.begin() + 1, 7);
        single.insert(single.begin() + 2, 8);
        single.insert(single.begin() + 3, 9);

        std::vector<int> ranged;
        ranged.push_back(1);
        ranged.push_back(4);
        int* first = ranged.insert(ranged.begin() + 1, source, source + 3);
        if (first != ranged.begin() + 1) return 32;
        if (ranged.size() != single.size()) return 33;
        if (ranged.size() != 5) return 34;
        if (ranged[0] != 1 || ranged[1] != 7) return 35;
        if (ranged[2] != 8 || ranged[3] != 9) return 36;
        if (ranged[4] != 4) return 37;

        int* empty_range = ranged.insert(ranged.begin(), ranged.begin(), ranged.begin());
        if (empty_range != ranged.begin()) return 38;
        if (ranged.size() != 5) return 39;

        std::vector<int> more;
        more.push_back(11);
        more.push_back(12);
        ranged.insert(ranged.end(), more.begin(), more.end());
        if (ranged.size() != 7) return 40;
        if (ranged[5] != 11 || ranged[6] != 12) return 41;
    }

    {
        // An in-place append runs the element's own default constructor once
        // and no assignment; push_back constructs a slot and assigns into it.
        std::vector<Item> items;
        const int before_constructions = constructions;
        const int before_assignments = assignments;
        items.emplace_back().value = 1;
        if (constructions != before_constructions + 1) return 42;
        if (assignments != before_assignments) return 43;
        if (items.size() != 1 || items[0].value != 1) return 44;

        // A growing resize default-constructs each new element and assigns
        // nothing.
        const int grown_constructions = constructions;
        const int grown_assignments = assignments;
        items.resize(4);
        if (constructions != grown_constructions + 3) return 45;
        if (assignments != grown_assignments) return 46;
        if (items.size() != 4 || items[1].value != 0 || items[3].value != 0) {
            return 47;
        }

        // Shrinking destroys exactly the trailing elements.
        const int before_shrink = destructions;
        items.resize(2);
        if (destructions != before_shrink + 2) return 48;
        if (items.size() != 2 || items[1].value != 0) return 49;

        // The fill resize assigns its value into each new element, so both a
        // construction and an assignment run for it.
        const int fill_constructions = constructions;
        const int fill_assignments = assignments;
        items.resize(4, Item(5));
        if (items.size() != 4 || items[2].value != 5 || items[3].value != 5) {
            return 50;
        }
        // The value parameter is constructed once (the prvalue initialises it
        // directly), the two new slots are default-constructed, so three
        // constructions ran; two fills assigned.
        if (constructions != fill_constructions + 3) return 51;
        if (assignments != fill_assignments + 2) return 52;
    }

    {
        // Fill and range insert on records shift by the element's own
        // assignment operator and construct each new slot, so a raw field copy
        // or a missing destructor shows up in the counters.
        std::vector<Item> items;
        items.push_back(Item(10));
        items.push_back(Item(20));

        const int fill_assignments = assignments;
        items.insert(items.begin() + 1, 2, Item(15));
        if (assignments <= fill_assignments) return 53;
        if (items.size() != 4) return 54;
        if (items[0].value != 10 || items[1].value != 15) return 55;
        if (items[2].value != 15 || items[3].value != 20) return 56;

        Item source[2];
        source[0].value = 30;
        source[1].value = 40;
        const int range_assignments = assignments;
        items.insert(items.begin(), source, source + 2);
        if (assignments <= range_assignments) return 57;
        if (items.size() != 6) return 58;
        if (items[0].value != 30 || items[1].value != 40) return 59;
        if (items[2].value != 10 || items[5].value != 20) return 60;

        // Inserting into a full record vector reallocates: reserve copies the
        // live elements into the new block and the shift then preserves order.
        std::vector<Item> grown;
        grown.push_back(Item(1));
        grown.push_back(Item(2));
        grown.push_back(Item(3));
        grown.push_back(Item(4));
        if (grown.size() != grown.capacity()) return 61;
        grown.insert(grown.begin() + 2, 2, Item(9));
        if (grown.size() != 6) return 62;
        if (grown[0].value != 1 || grown[1].value != 2) return 63;
        if (grown[2].value != 9 || grown[3].value != 9) return 64;
        if (grown[4].value != 3 || grown[5].value != 4) return 65;
    }

    // Every element constructed was destroyed exactly once.
    if (constructions != destructions) return 66;
    return 42;
}
