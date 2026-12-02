// <vector> element insertion and removal.
//
// `insert` shifts the elements at and after the position one place right by
// assignment, default-constructs the new slot and assigns the value into it,
// and grows the storage with `reserve` when it is full. `erase` shifts the
// survivors left by assignment and destroys each removed element exactly once;
// its range form is the same declaration with the second parameter given.
//
// The record section makes the observable contract explicit: the shift must run
// the element's own copy assignment (a raw field copy would be wrong for a type
// that owns a resource), each erased element must be destroyed exactly once,
// and a growth reallocation must preserve every value.

#include <vector>

int constructions = 0;
int assignments = 0;
int destructions = 0;

struct Item {
    int value;
    Item() : value(0) { ++constructions; }
    explicit Item(int v) : value(v) { ++constructions; }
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
        std::vector<int> values;
        values.push_back(1);
        values.push_back(3);
        values.push_back(4);

        // Insert into the middle: the values after the position shift right.
        int* inserted = values.insert(values.begin() + 1, 2);
        if (inserted != values.begin() + 1 || *inserted != 2) return 1;
        if (values.size() != 4) return 2;
        if (values[0] != 1 || values[1] != 2 || values[2] != 3 || values[3] != 4) {
            return 3;
        }

        // Erase returns the position that follows the removed element.
        int* following = values.erase(values.begin());
        if (following != values.begin() || *following != 2) return 4;
        if (values.size() != 3 || values[0] != 2 || values[1] != 3 || values[2] != 4) {
            return 5;
        }

        // Inserting at `end()` appends without shifting, and erasing there
        // again removes the last element.
        values.insert(values.end(), 5);
        if (values.size() != 4 || values.back() != 5) return 6;
        values.erase(values.end() - 1);
        if (values.size() != 3 || values.back() != 4) return 7;

        // The inserted value is a by-value copy, so inserting an element of the
        // vector itself is safe even when the insert reallocates.
        values.insert(values.begin(), values[2]);
        if (values.size() != 4) return 8;
        if (values[0] != 4 || values[1] != 2 || values[2] != 3 || values[3] != 4) {
            return 9;
        }

        // Insert into a full vector: reserve grows the block and the order and
        // every value survive the move to it.
        std::vector<int> full;
        full.push_back(10);
        full.push_back(11);
        full.push_back(12);
        full.push_back(20);
        if (full.size() != full.capacity()) return 10;
        const size_t old_capacity = full.capacity();
        full.insert(full.begin() + 3, 15);
        if (full.capacity() <= old_capacity) return 11;
        if (full.size() != 5) return 12;
        if (full[0] != 10 || full[1] != 11 || full[2] != 12 || full[3] != 15 ||
            full[4] != 20) {
            return 13;
        }

        // Erase is also the range form: [first, last). The empty range is a
        // no-op, and erasing [begin, end) leaves a reusable empty vector.
        std::vector<int> range;
        range.push_back(1);
        range.push_back(2);
        range.push_back(3);
        range.push_back(4);
        int* after_range = range.erase(range.begin() + 1, range.begin() + 3);
        if (after_range != range.begin() + 1 || *after_range != 4) return 14;
        if (range.size() != 2 || range[0] != 1 || range[1] != 4) return 15;
        int* empty_range = range.erase(range.begin(), range.begin());
        if (empty_range != range.begin() || *empty_range != 1) return 16;
        if (range.size() != 2) return 17;
        range.erase(range.begin(), range.end());
        if (!range.empty()) return 18;

        std::vector<int> empty_vector;
        empty_vector.erase(empty_vector.begin(), empty_vector.end());
        if (!empty_vector.empty()) return 19;

        // A vector erased empty is still usable.
        std::vector<int> one;
        one.push_back(7);
        one.erase(one.begin());
        if (!one.empty()) return 20;
        one.push_back(8);
        if (one.size() != 1 || one[0] != 8) return 21;
    }

    {
        std::vector<Item> items;
        items.push_back(Item(1));
        items.push_back(Item(3));
        items.push_back(Item(4));

        // The shift runs the element's own assignment operator.
        const int before_insert = assignments;
        items.insert(items.begin() + 1, Item(2));
        if (assignments <= before_insert) return 22;
        if (items.size() != 4) return 23;
        if (items[0].value != 1 || items[1].value != 2 || items[2].value != 3 ||
            items[3].value != 4) {
            return 24;
        }

        // Erasing one element destroys exactly that element.
        const int before_erase = destructions;
        items.erase(items.begin() + 1);
        if (destructions != before_erase + 1) return 25;
        if (items.size() != 3) return 26;
        if (items[0].value != 1 || items[1].value != 3 || items[2].value != 4) {
            return 27;
        }

        // A range erase destroys each removed element exactly once.
        const int before_range = destructions;
        items.erase(items.begin(), items.begin() + 2);
        if (destructions != before_range + 2) return 28;
        if (items.size() != 1 || items[0].value != 4) return 29;
    }

    {
        // Inserting into a full record vector reallocates: reserve copies the
        // live elements into the new block and the insert then shifts them.
        std::vector<Item> grown;
        grown.push_back(Item(1));
        grown.push_back(Item(2));
        grown.push_back(Item(3));
        grown.push_back(Item(4));
        if (grown.size() != grown.capacity()) return 30;
        const size_t old_capacity = grown.capacity();
        grown.insert(grown.begin() + 2, Item(99));
        if (grown.capacity() <= old_capacity) return 31;
        if (grown.size() != 5) return 32;
        if (grown[0].value != 1 || grown[1].value != 2 || grown[2].value != 99 ||
            grown[3].value != 3 || grown[4].value != 4) {
            return 33;
        }
    }

    // Every element constructed by the three scopes was destroyed exactly once.
    if (constructions != destructions) return 34;
    return 42;
}
