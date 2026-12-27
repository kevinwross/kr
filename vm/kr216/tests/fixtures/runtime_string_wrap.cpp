/* RT-02 container regression for KR216's 16-bit size_t: reserve(65535) cannot
 * leave room for the terminator, and the old doubling loop wrapped 32768 * 2 to
 * zero and spun forever. The fixed header aborts (134) immediately. */
#include <string>

int main() {
    std::string text;
    text.reserve(65535);
    return 0;
}
