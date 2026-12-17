/*
 * Regression for KR32 C++ calls lowered as Invoke: a variadic printf call
 * must reserve its outgoing argument area in the caller's frame. Without it
 * the varargs overlap a live local (here std::string) and free() faults after
 * the output is printed.
 *
 * Expected exit status: 42 (also on KR216 and KR232).
 */

#include <stdio.h>
#include <string>
#include <vector>

int main() {
    std::string text("kr216");
    std::vector<int> values;
    for (int index = 0; index < 4; ++index) {
        values.push_back(index * index);
    }
    text.append(" ready");
    printf("%s: %d values, last=%d\n", text.c_str(),
           static_cast<int>(values.size()), values.back());
    return text.size() == 11 && values.size() == 4 ? 42 : 1;
}
