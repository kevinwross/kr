#include "harness.h"

int main(int argc, char** argv) {
    const std::string_view filter = argc > 1 ? std::string_view(argv[1]) : std::string_view();
    int cases = 0;
    for (const auto& test : kr232test::registry()) {
        if (!filter.empty() && test.name.rfind(filter, 0) != 0) {
            continue;
        }
        const int before = kr232test::failures();
        test.function();
        ++cases;
        if (kr232test::failures() != before) {
            std::fprintf(stderr, "FAIL %s\n", std::string(test.name).c_str());
        }
    }
    std::printf("kr232_tests: %d case(s), %d failed check(s)\n", cases, kr232test::failures());
    return kr232test::failures() == 0 ? 0 : 1;
}
