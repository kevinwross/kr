#include <doctest.h>

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "krc/debug/kdbg.h"
#include "krc/toolchain.h"

namespace {

krc::toolchain::Source source(std::string name, std::string_view text) {
    return krc::toolchain::Source{std::move(name), text};
}

krc::debug::KdbgImage decode(const std::vector<std::uint8_t>& container) {
    krc::debug::KdbgImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg_image(container, image, error), error);
    return image;
}

std::vector<std::string> bridge_records(std::string_view debug_info) {
    std::vector<std::string> records;
    std::size_t start = 0;
    while (start < debug_info.size()) {
        const std::size_t end = debug_info.find('\0', start);
        const std::size_t stop =
            end == std::string_view::npos ? debug_info.size() : end;
        records.emplace_back(debug_info.substr(start, stop - start));
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return records;
}

// The same shape as the KR232 cleanup fixture: a local Track lives inside a
// nested scope, the closing brace runs its destructor, and the return line runs
// the outer cleanup before returning.
constexpr std::string_view kCleanupSource =
    "void may_throw() {}\n"                // 1
    "volatile int sink;\n"                 // 2
    "struct Track {\n"                     // 3
    "    int value;\n"                     // 4
    "    Track() : value(42) {}\n"         // 5
    "    ~Track() { sink = value; }\n"     // 6
    "};\n"                                 // 7
    "int main() {\n"                       // 8
    "    {\n"                              // 9
    "        Track t;\n"                   // 10
    "        may_throw();\n"               // 11
    "    }\n"                              // 12
    "    return 0;\n"                      // 13
    "}\n";                                 // 14

} // namespace

TEST_CASE("kr32 keeps the closing-brace and return cleanup line entries") {
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.cxx = true;
    options.optimize = 0;
    // Keep the linked-image assertion independent of the EH runtime; the
    // exceptions-enabled compile below checks the non-breakable pad records.
    options.exceptions = false;
    const auto built = krc::toolchain::build(
        std::vector<krc::toolchain::Source>{
            source("cleanup.cpp", kCleanupSource)},
        options);
    REQUIRE_MESSAGE(built.ok, built.error);
    const krc::debug::KdbgImage image = decode(built.image);

    std::uint32_t source_id = 0;
    bool found_source = false;
    for (const auto& entry : image.sources) {
        if (entry.path.find("cleanup.cpp") != std::string::npos) {
            source_id = entry.id;
            found_source = true;
            break;
        }
    }
    REQUIRE(found_source);
    bool closing_brace_breakable = false;
    bool return_breakable = false;
    for (const auto& line : image.lines) {
        if (line.source != source_id) {
            continue;
        }
        if (line.line == 12 && line.breakable) {
            closing_brace_breakable = true;
        }
        if (line.line == 13 && line.breakable) {
            return_breakable = true;
        }
    }
    CHECK(closing_brace_breakable);
    CHECK(return_breakable);
}

TEST_CASE("kr32 marks exception-cleanup bridge line records non-breakable") {
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.cxx = true;
    options.optimize = 0;
    const auto compiled =
        krc::toolchain::compile(source("cleanup.cpp", kCleanupSource), options);
    REQUIRE_MESSAGE(compiled.ok, compiled.error);

    bool saw_nonbreakable = false;
    bool saw_breakable_brace = false;
    bool saw_breakable_return = false;
    for (const std::string& record : bridge_records(compiled.debug_info)) {
        if (record.rfind("L ", 0) != 0) {
            continue;
        }
        std::istringstream stream(record);
        std::string tag;
        std::string label;
        std::uint32_t source_id = 0;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        std::string breakable;
        stream >> tag >> label >> source_id >> line >> column >> breakable;
        CHECK_EQ(tag, std::string("L"));
        CHECK(!label.empty());
        (void)source_id;
        // Generated KR32 L records always carry the optional fifth field now;
        // an old reader that stops after the column still reads them.
        const bool has_explicit_flag =
            breakable == "0" || breakable == "1";
        CHECK(has_explicit_flag);
        const bool is_breakable = breakable != "0";
        if (!is_breakable) {
            saw_nonbreakable = true;
        }
        if (line == 12 && is_breakable) {
            saw_breakable_brace = true;
        }
        if (line == 13 && is_breakable) {
            saw_breakable_return = true;
        }
    }
    CHECK(saw_nonbreakable);
    CHECK(saw_breakable_brace);
    CHECK(saw_breakable_return);
}
