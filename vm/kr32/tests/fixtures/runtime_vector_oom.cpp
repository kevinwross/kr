/* RT-02 container regression: an impossible std::vector reserve must not wrap
 * sizeof(T) * next and install a null/tiny buffer with a huge capacity. The old
 * vector returned normally here; this row expects the fail-fast abort status
 * (134). */
#include <vector>

int main() {
    std::vector<int> values;
    values.reserve(1000000000u);
    return 0;
}
