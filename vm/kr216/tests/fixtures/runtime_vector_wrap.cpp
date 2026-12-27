/* RT-02 container regression for KR216's 16-bit size_t: reserve(65535) of int
 * elements cannot be represented and the old doubling loop wrapped to zero.
 * The fixed header aborts (134) immediately. */
#include <vector>

int main() {
    std::vector<int> values;
    values.reserve(65535);
    return 0;
}
