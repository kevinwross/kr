// `new T[n]()` value-initialises the allocated elements. The trailing `()`
// belongs to the new expression, not to an abstract function declarator around
// the array, so `new int[4]()` allocates four elements and clears them rather
// than allocating `sizeof(int) * 0` bytes.
//
// Expected: exit 0; no output.

struct S {
    int x;
    int y;
};

int main() {
    int* values = new int[4]();
    if (values == nullptr) {
        return 1;
    }
    for (int i = 0; i < 4; ++i) {
        if (values[i] != 0) {
            return 2;
        }
    }
    values[3] = 7;
    if (values[3] != 7) {
        return 3;
    }
    delete[] values;

    S* records = new S[2]();
    if (records == nullptr) {
        return 4;
    }
    if (records[0].x != 0 || records[0].y != 0 || records[1].x != 0 ||
        records[1].y != 0) {
        return 5;
    }
    records[1].y = 9;
    if (records[1].y != 9) {
        return 6;
    }
    delete[] records;
    return 0;
}
