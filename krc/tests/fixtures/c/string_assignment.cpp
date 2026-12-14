// `<string>` assignment from a string literal runs the declared
// `operator=(const char*)`. Assignment used to select only the copy or move
// assignment from the operand's value category, so a `const char*` operand was
// never converted and the header's declaration was unreachable.
//
// Returns 42 only if the literal is assigned, the length follows the assigned
// text, and a shorter assignment shrinks the string.

#include <string>

int main() {
    std::string text;
    text = "hello";
    if (text.size() != 5) {
        return 1;
    }
    if (text[0] != 'h' || text[4] != 'o') {
        return 2;
    }
    if (text.c_str()[2] != 'l') {
        return 3;
    }

    text = "hi";
    if (text.size() != 2 || text[1] != 'i') {
        return 4;
    }

    // clear() takes the same store-only path as the constructor's data_[0] = 0.
    // A folded-store base must not share a register with the stored value.
    text.clear();
    if (text.size() != 0) {
        return 5;
    }
    return 42;
}
