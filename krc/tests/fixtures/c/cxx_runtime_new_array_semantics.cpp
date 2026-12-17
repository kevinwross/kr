// `new T[n]` with a run-time element count. The count is read from the
// expression, the byte size is validated before it is narrowed to the target's
// size type, and an oversized or failed allocation yields a null pointer
// rather than writing a cookie through null.
//
// Expected: exit 0; no output.

struct S {
    int x;
    int y;
};

int runtime_count() { return 4; }

int main() {
    int n = runtime_count();
    int* values = new int[n];
    if (values == nullptr) {
        return 1;
    }
    for (int i = 0; i < n; ++i) {
        values[i] = i + 1;
    }
    for (int i = 0; i < n; ++i) {
        if (values[i] != i + 1) {
            return 2;
        }
    }
    delete[] values;

    int* zeroed = new int[n]();
    if (zeroed == nullptr) {
        return 3;
    }
    for (int i = 0; i < n; ++i) {
        if (zeroed[i] != 0) {
            return 4;
        }
    }
    delete[] zeroed;

    S* records = new S[n]();
    if (records == nullptr) {
        return 5;
    }
    for (int i = 0; i < n; ++i) {
        if (records[i].x != 0 || records[i].y != 0) {
            return 6;
        }
    }
    records[2].y = 8;
    if (records[2].y != 8) {
        return 7;
    }
    delete[] records;

    // A 16-bit size type cannot describe this allocation. The count is checked
    // before scaling, so the failed allocation is a defined null result; both
    // a constant bound and a run-time bound take that path.
    if (sizeof(int*) == 2) {
        int* too_large = new int[65535];
        if (too_large != nullptr) {
            delete[] too_large;
            return 8;
        }
        int count = 65535;
        int* too_large_runtime = new int[count];
        if (too_large_runtime != nullptr) {
            delete[] too_large_runtime;
            return 9;
        }
    }
    return 0;
}
