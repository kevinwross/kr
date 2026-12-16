// C++ allocation through the KR216 heap: delete returns the scalar block and
// delete[] the array block to the family free list, and repeated container
// allocation frees and reuses the same storage instead of consuming the 64 KiB
// heap. Returns 42 when every check holds.
#include <string>
#include <vector>

int main() {
    // A deleted scalar is reused by the next new of the same size.
    int *first = new int;
    if (first == 0) {
        return 1;
    }
    *first = 7;
    delete first;
    int *second = new int;
    if (second == 0) {
        return 2;
    }
    if (second != first) {
        return 3;
    }
    *second = 11;
    if (*second != 11) {
        return 4;
    }
    delete second;

    // The same holds for an array, whose cookie and elements share one block.
    char *array = new char[16];
    if (array == 0) {
        return 5;
    }
    array[0] = 'a';
    array[15] = 'z';
    delete[] array;
    char *array_again = new char[16];
    if (array_again == 0) {
        return 6;
    }
    if (array_again != array) {
        return 7;
    }
    delete[] array_again;

    // 600 vector rounds, each reserving 64 ints and freeing them at scope exit.
    // The old bump cursor would consume about 79 KiB of a 64 KiB machine.
    for (int round = 0; round < 600; round++) {
        std::vector<int> values;
        values.reserve(64);
        for (int index = 0; index < 64; index++) {
            values.push_back(index);
        }
        if (values.size() != 64) {
            return 8;
        }
        for (int index = 0; index < 64; index++) {
            if (values[index] != index) {
                return 9;
            }
        }
    }

    // A growing string frees each reserve's old buffer; 600 rounds of a
    // 64-byte reservation likewise depends on free returning storage.
    for (int round = 0; round < 600; round++) {
        std::string text;
        text.reserve(64);
        for (int index = 0; index < 20; index++) {
            text.append("bc");
        }
        if (text.size() != 40) {
            return 10;
        }
        if (text[0] != 'b' || text[39] != 'c') {
            return 11;
        }
    }
    return 42;
}
