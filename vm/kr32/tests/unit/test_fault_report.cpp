#include "doctest.h"

#include "kr32/debug/fault_report.h"

#include <cstdio>
#include <fstream>
#include <string>

TEST_CASE("fault symbols parse and label a listing") {
    const std::string path = "fault_report_test.sym";
    {
        std::ofstream out(path);
        out << "function boom 0x00010054-0x00010080 frame=24 type=i32\n";
        out << "function main 0x0001008C-0x000100A8 frame=24 result=i32\n";
        out << "variable not-a-function 0x00010000-0x00010004\n";
    }
    const auto symbols = kr32::debug::load_fault_symbols(path);
    std::remove(path.c_str());

    REQUIRE(symbols.size() == 2);
    CHECK(symbols[0].name == "boom");
    CHECK(symbols[0].start == 0x00010054);
    CHECK(symbols[0].end == 0x00010080);
    CHECK(symbols[0].frame == 24);
    CHECK(symbols[1].name == "main");
    CHECK(symbols[1].frame == 24);

    CHECK(kr32::debug::fault_label(symbols, 0x00010054) == "boom");
    CHECK(kr32::debug::fault_label(symbols, 0x00010058) == "boom+0x0004");
    CHECK(kr32::debug::fault_label(symbols, 0x00010080).empty());
    CHECK(kr32::debug::fault_label(symbols, 0x0001008C) == "main");
}

TEST_CASE("a missing symbol file yields no symbols") {
    const auto symbols = kr32::debug::load_fault_symbols("fault_report_missing.sym");
    CHECK(symbols.empty());
}
