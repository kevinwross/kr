/* RT-02 container regression: an impossible std::string reserve must stop the
 * program instead of writing through a null allocation. The old reserve let
 * malloc return 0 and then stored the terminator at buffer[0]; this row expects
 * the fail-fast abort status (134). */
#include <string>

int main() {
    std::string text;
    text.reserve(1000000000u);
    return 0;
}
