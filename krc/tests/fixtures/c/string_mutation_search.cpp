// <string> mutation, search and comparison.
//
// `push_back` appends one byte and keeps the NUL terminator, `pop_back` removes
// the last byte, `find` reports the first occurrence (or `npos`), and `compare`
// reports `strcmp`'s sign for a byte sequence and for another string.
//
// The fixture compares expected bytes through `strcmp` rather than through a
// string temporary: comparing a string with a prvalue `std::string` operand is
// a separate open IRGen defect (docs/stdlib.md). Returns 42.

#include <string>
#include <string.h>

int main() {
    // push_back appends the byte and keeps the sequence NUL-terminated.
    std::string text;
    text.push_back('a');
    text.push_back('b');
    text.push_back('c');
    if (text.size() != 3 || text.length() != 3) return 1;
    if (strcmp(text.c_str(), "abc") != 0) return 2;
    if (text.c_str()[3] != 0) return 3;

    // pop_back removes the last byte and restores the terminator.
    text.pop_back();
    if (text.size() != 2) return 4;
    if (strcmp(text.c_str(), "ab") != 0) return 5;
    if (text.c_str()[2] != 0) return 6;

    // A long run of appends crosses a reallocation and keeps every byte.
    std::string grown;
    int index = 0;
    while (index < 40) {
        grown.push_back(static_cast<char>('a' + (index % 26)));
        ++index;
    }
    if (grown.size() != 40) return 7;
    if (grown.c_str()[0] != 'a' || grown.c_str()[25] != 'z') return 8;
    if (grown.c_str()[26] != 'a' || grown.c_str()[39] != 'n') return 9;
    if (grown.c_str()[40] != 0) return 10;

    // Pop everything back to empty, one byte at a time.
    index = 0;
    while (index < 40) {
        grown.pop_back();
        ++index;
    }
    if (!grown.empty() || grown.size() != 0) return 11;
    if (grown.c_str()[0] != 0) return 12;

    // A byte appended after the sequence is empty starts a new sequence.
    grown.push_back('z');
    if (grown.size() != 1 || strcmp(grown.c_str(), "z") != 0) return 13;

    // find(char) reports the first hit at or after the position, and npos on a
    // miss.
    std::string phrase("hello world");
    if (phrase.find('o') != 4) return 14;
    if (phrase.find('o', 5) != 7) return 15;
    if (phrase.find('z') != std::string::npos) return 16;
    if (phrase.find('h', 1) != std::string::npos) return 17;
    size_t position = phrase.find('z');
    if (position != std::string::npos) return 18;
    size_t marker = std::string::npos;
    if (marker != phrase.find("absent")) return 19;

    // find(const char*) and find(const string&) report a substring position.
    if (phrase.find("world") != 6) return 20;
    if (phrase.find("world", 7) != std::string::npos) return 21;
    if (phrase.find("") != 0) return 22;
    std::string needle("lo w");
    if (phrase.find(needle) != 3) return 23;
    if (phrase.find(needle, 4) != std::string::npos) return 24;

    // compare reports the sign of the byte order of two sequences.
    if (phrase.compare("hello world") != 0) return 25;
    if (phrase.compare("hello") <= 0) return 26;
    if (phrase.compare("zebra") >= 0) return 27;
    std::string equal("hello world");
    if (phrase.compare(equal) != 0) return 28;
    std::string shorter("hello");
    if (phrase.compare(shorter) <= 0) return 29;

    // The free equality compares two named strings.
    std::string other("hello world");
    if (!(phrase == other)) return 30;
    if (phrase != other) return 31;
    other = "hello there";
    if (phrase == other) return 32;
    if (!(phrase != other)) return 33;

    return 42;
}
