#include "test_framework.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "krc/toolchain.h"
#include "krdbg/image_map.h"

using krdbg::ImageMap;
using krdbg::ImageMapDiagnostic;
using krdbg::ImageMapParseResult;
using krdbg::ImageMapSection;
using krdbg::ImageMapSymbol;

namespace {

ImageMap parse_ok(std::string_view text) {
    const ImageMapParseResult result = krdbg::parse_image_map(text);
    CHECK(result.ok);
    if (!result.ok) {
        return ImageMap{};
    }
    CHECK_EQ(result.diagnostic.line, 0U);
    CHECK_EQ(result.diagnostic.message, std::string{});
    return result.map;
}

// One malformed-map expectation: failure at `line`, a message containing
// `message_part`, the raw input kept, and no partial rows exposed.
void expect_failure(std::string_view label, std::string_view text,
                    std::size_t line, std::string_view message_part) {
    const ImageMapParseResult result = krdbg::parse_image_map(text);
    if (result.ok) {
        krdbg::test::fail(__FILE__, __LINE__,
                          std::string(label) + ": expected a parse failure");
        return;
    }
    if (result.diagnostic.line != line) {
        krdbg::test::fail(__FILE__, __LINE__,
                          std::string(label) + ": expected error on line " +
                              std::to_string(line) + ", got line " +
                              std::to_string(result.diagnostic.line) + " (" +
                              result.diagnostic.message + ")");
    }
    if (result.diagnostic.message.find(message_part) == std::string::npos) {
        krdbg::test::fail(__FILE__, __LINE__,
                          std::string(label) + ": diagnostic '" +
                              result.diagnostic.message +
                              "' does not contain '" +
                              std::string(message_part) + "'");
    }
    if (result.map.raw != std::string(text)) {
        krdbg::test::fail(__FILE__, __LINE__,
                          std::string(label) + ": raw map was not kept");
    }
    if (!result.map.sections.empty() || !result.map.symbols.empty()) {
        krdbg::test::fail(__FILE__, __LINE__,
                          std::string(label) + ": partial rows were exposed");
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Empty, minimal and well-formed maps
// ---------------------------------------------------------------------------

KRDBG_TEST(image_map_rejects_empty_text_with_a_whole_text_diagnostic) {
    for (const std::string_view text :
         {std::string_view{}, std::string_view{"   \n\t\r\n"}}) {
        const ImageMapParseResult result = krdbg::parse_image_map(text);
        CHECK(!result.ok);
        CHECK_EQ(result.diagnostic.line, 0U);
        CHECK_EQ(result.diagnostic.message, std::string("map text is empty"));
        CHECK_EQ(result.map.raw, std::string(text));
        CHECK(result.map.sections.empty());
        CHECK(result.map.symbols.empty());
        CHECK_EQ(krdbg::format_image_map_diagnostic(result.diagnostic),
                 std::string("map text is empty"));
    }
}

KRDBG_TEST(image_map_diagnostic_formats_with_a_line_number) {
    CHECK_EQ(krdbg::format_image_map_diagnostic(
                 ImageMapDiagnostic{3, "invalid section address"}),
             std::string("line 3: invalid section address"));
    CHECK_EQ(krdbg::format_image_map_diagnostic(
                 ImageMapDiagnostic{0, "map text is empty"}),
             std::string("map text is empty"));
}

KRDBG_TEST(image_map_accepts_a_header_only_map_with_no_rows) {
    constexpr std::string_view text =
        "base=0x200 entry=0x204\n"
        "section address size\n"
        "symbol value size binding\n";
    const ImageMap map = parse_ok(text);
    CHECK_EQ(map.base, 0x200U);
    CHECK_EQ(map.entry, 0x204U);
    CHECK(map.sections.empty());
    CHECK(map.symbols.empty());
    CHECK_EQ(map.load_end, 0x200U);
    CHECK_EQ(map.loaded_bytes, 0U);
    CHECK_EQ(map.debug_only_bytes, 0U);
    CHECK_EQ(map.raw, std::string(text));
}

KRDBG_TEST(image_map_accepts_crlf_blank_lines_and_either_header_order) {
    constexpr std::string_view text =
        "\r\n"
        "entry=0x2a4 base=0x200\r\n"
        "\r\n"
        "section address size\r\n"
        ".text 0x200 16\r\n"
        "\r\n"
        "symbol value size binding\r\n"
        "_start 0x200 0 global\r\n"
        "\r\n";
    const ImageMap map = parse_ok(text);
    CHECK_EQ(map.base, 0x200U);
    CHECK_EQ(map.entry, 0x2a4U);
    CHECK_EQ(map.sections.size(), 1U);
    CHECK_EQ(map.sections[0].name, std::string(".text"));
    CHECK_EQ(map.sections[0].address, 0x200U);
    CHECK_EQ(map.sections[0].size, 16U);
    CHECK(map.sections[0].loaded);
    CHECK_EQ(map.symbols.size(), 1U);
    CHECK_EQ(map.symbols[0].name, std::string("_start"));
    CHECK_EQ(map.load_end, 0x210U);
    CHECK_EQ(map.loaded_bytes, 16U);
    CHECK_EQ(map.debug_only_bytes, 0U);
    CHECK_EQ(map.raw, std::string(text));
}

KRDBG_TEST(image_map_preserves_section_and_symbol_order_and_values) {
    // Sections are deliberately out of address order, and the highest address
    // is not the last row: order is the producer's and load_end is the maximum.
    // The symbol table repeats `_start`, as a real map may.
    constexpr std::string_view text =
        "base=0x1000 entry=0x1010\n"
        "section address size\n"
        ".data 0x1200 8\n"
        ".text 0x1000 32\n"
        ".bss 0x1100 4\n"
        "symbol value size binding\n"
        "_start 0x1000 0 global\n"
        "_start 0x1010 0 local\n"
        "table 0x1200 8 global\n";
    const ImageMap map = parse_ok(text);
    CHECK_EQ(map.base, 0x1000U);
    CHECK_EQ(map.entry, 0x1010U);

    CHECK_EQ(map.sections.size(), 3U);
    if (map.sections.size() == 3U) {
        CHECK_EQ(map.sections[0].name, std::string(".data"));
        CHECK_EQ(map.sections[0].address, 0x1200U);
        CHECK_EQ(map.sections[0].size, 8U);
        CHECK(map.sections[0].loaded);
        CHECK_EQ(map.sections[1].name, std::string(".text"));
        CHECK_EQ(map.sections[1].address, 0x1000U);
        CHECK_EQ(map.sections[1].size, 32U);
        CHECK(map.sections[1].loaded);
        CHECK_EQ(map.sections[2].name, std::string(".bss"));
        CHECK_EQ(map.sections[2].address, 0x1100U);
        CHECK_EQ(map.sections[2].size, 4U);
        CHECK(map.sections[2].loaded);
    }
    CHECK_EQ(map.load_end, 0x1208U);
    CHECK_EQ(map.loaded_bytes, 44U);
    CHECK_EQ(map.debug_only_bytes, 0U);

    CHECK_EQ(map.symbols.size(), 3U);
    if (map.symbols.size() == 3U) {
        CHECK_EQ(map.symbols[0].name, std::string("_start"));
        CHECK_EQ(map.symbols[0].value, 0x1000U);
        CHECK_EQ(map.symbols[0].size, 0U);
        CHECK(map.symbols[0].global);
        CHECK_EQ(map.symbols[1].name, std::string("_start"));
        CHECK_EQ(map.symbols[1].value, 0x1010U);
        CHECK_EQ(map.symbols[1].size, 0U);
        CHECK(!map.symbols[1].global);
        CHECK_EQ(map.symbols[2].name, std::string("table"));
        CHECK_EQ(map.symbols[2].value, 0x1200U);
        CHECK_EQ(map.symbols[2].size, 8U);
        CHECK(map.symbols[2].global);
    }
}

// ---------------------------------------------------------------------------
// Loaded vs debug-only classification and derived totals
// ---------------------------------------------------------------------------

KRDBG_TEST(image_map_debug_only_helper_uses_name_and_zero_address) {
    // Debug containers are debug-only even at zero.
    CHECK(krdbg::is_debug_only_section(".debug_info", 0));
    CHECK(krdbg::is_debug_only_section(".kdbg", 0));
    CHECK(krdbg::is_debug_only_section(".debug_line", 0));
    // Address 0 is the map's "not allocated" encoding for any other name too.
    CHECK(krdbg::is_debug_only_section(".comment", 0));
    CHECK(krdbg::is_debug_only_section(".text", 0));
    // A debug name stays debug-only even if a hand-written map gives it an
    // address; the loader never places debug payload in memory.
    CHECK(krdbg::is_debug_only_section(".debug_info", 0x200));
    CHECK(krdbg::is_debug_only_section(".kdbg", 0x200));
    // Allocated sections with a real address are loaded.
    CHECK(!krdbg::is_debug_only_section(".text", 0x200));
    CHECK(!krdbg::is_debug_only_section(".text.main", 0x240));
    CHECK(!krdbg::is_debug_only_section(".rodata", 0x300));
    CHECK(!krdbg::is_debug_only_section(".data", 0x380));
    CHECK(!krdbg::is_debug_only_section(".bss", 0x390));
    CHECK(!krdbg::is_debug_only_section(".init_array", 0x3a0));
    CHECK(!krdbg::is_debug_only_section(".fini_array", 0x3a4));
}

KRDBG_TEST(image_map_marks_debug_sections_and_excludes_them_from_load_extent) {
    constexpr std::string_view text =
        "base=0x200 entry=0x200\n"
        "section address size\n"
        ".text 0x200 64\n"
        ".rodata 0x240 16\n"
        ".data 0x250 8\n"
        ".bss 0x258 4\n"
        ".debug_info 0x0 1000\n"
        ".kdbg 0x0 2000\n"
        "symbol value size binding\n"
        "main 0x200 64 global\n";
    const ImageMap map = parse_ok(text);
    CHECK_EQ(map.sections.size(), 6U);
    if (map.sections.size() == 6U) {
        CHECK_EQ(map.sections[0].name, std::string(".text"));
        CHECK(map.sections[0].loaded);
        CHECK_EQ(map.sections[1].name, std::string(".rodata"));
        CHECK(map.sections[1].loaded);
        CHECK_EQ(map.sections[2].name, std::string(".data"));
        CHECK(map.sections[2].loaded);
        CHECK_EQ(map.sections[3].name, std::string(".bss"));
        CHECK(map.sections[3].loaded);
        CHECK_EQ(map.sections[4].name, std::string(".debug_info"));
        CHECK_EQ(map.sections[4].address, 0U);
        CHECK(!map.sections[4].loaded);
        CHECK_EQ(map.sections[5].name, std::string(".kdbg"));
        CHECK_EQ(map.sections[5].address, 0U);
        CHECK(!map.sections[5].loaded);
    }
    // The debug sections are last in the table and largest, yet the load extent
    // stops at the end of `.bss`.
    CHECK_EQ(map.load_end, 0x25cU);
    CHECK_EQ(map.loaded_bytes, 92U);
    CHECK_EQ(map.debug_only_bytes, 3000U);
}

KRDBG_TEST(image_map_with_only_debug_sections_has_no_loaded_extent) {
    constexpr std::string_view text =
        "base=0x400 entry=0x400\n"
        "section address size\n"
        ".debug_info 0x0 12\n"
        ".kdbg 0x0 34\n"
        "symbol value size binding\n";
    const ImageMap map = parse_ok(text);
    CHECK_EQ(map.sections.size(), 2U);
    for (const ImageMapSection& section : map.sections) {
        CHECK(!section.loaded);
    }
    CHECK_EQ(map.load_end, 0x400U);
    CHECK_EQ(map.loaded_bytes, 0U);
    CHECK_EQ(map.debug_only_bytes, 46U);
}

// ---------------------------------------------------------------------------
// Malformed and truncated maps
// ---------------------------------------------------------------------------

KRDBG_TEST(image_map_rejects_malformed_headers) {
    expect_failure("missing entry",
                   "base=0x200\nsection address size\n"
                   "symbol value size binding\n",
                   1, "entry");
    expect_failure("missing base",
                   "entry=0x200\nsection address size\n"
                   "symbol value size binding\n",
                   1, "base");
    expect_failure("decimal base",
                   "base=200 entry=0x200\nsection address size\n"
                   "symbol value size binding\n",
                   1, "invalid base");
    expect_failure("bad entry hex",
                   "base=0x200 entry=0x20g0\nsection address size\n"
                   "symbol value size binding\n",
                   1, "invalid entry");
    expect_failure("unknown header field",
                   "base=0x200 entry=0x200 size=4\nsection address size\n"
                   "symbol value size binding\n",
                   1, "unexpected header field");
    expect_failure("extra header field",
                   "base=0x200 entry=0x200 extra\nsection address size\n"
                   "symbol value size binding\n",
                   1, "unexpected header field");
    expect_failure("duplicate base",
                   "base=0x200 base=0x300 entry=0x200\nsection address size\n"
                   "symbol value size binding\n",
                   1, "duplicate 'base='");
    expect_failure("too many header fields",
                   "base=0x200 entry=0x200 a b c d\nsection address size\n"
                   "symbol value size binding\n",
                   1, "expected header");
    expect_failure("header missing entry", "base=0x200\n", 1,
                   "header is missing 'entry='");
    expect_failure("leading blank lines keep the map line number",
                   "\n\nbogus\nsection address size\n"
                   "symbol value size binding\n",
                   3, "unexpected header field");
    expect_failure("symbol header where the section header belongs",
                   "base=0x200 entry=0x200\nsymbol value size binding\n", 2,
                   "expected 'section address size' header");
}

KRDBG_TEST(image_map_rejects_truncated_maps) {
    expect_failure("header only", "base=0x200 entry=0x200\n", 2,
                   "missing 'section address size' header");
    expect_failure("section header only",
                   "base=0x200 entry=0x200\nsection address size\n", 3,
                   "missing 'symbol value size binding' header");
    expect_failure("sections without the symbol header",
                   "base=0x200 entry=0x200\nsection address size\n"
                   ".text 0x200 16\n",
                   4, "missing 'symbol value size binding' header");
    expect_failure("truncated section row",
                   "base=0x200 entry=0x200\nsection address size\n"
                   ".text 0x200\nsymbol value size binding\n",
                   3, "expected section row");
    expect_failure("truncated symbol row",
                   "base=0x200 entry=0x200\nsection address size\n"
                   ".text 0x200 16\nsymbol value size binding\n"
                   "_start 0x200\n",
                   5, "expected symbol row");
    expect_failure("blank lines before EOF do not hide truncation",
                   "base=0x200 entry=0x200\n\nsection address size\n\n", 4,
                   "missing 'symbol value size binding' header");
}

KRDBG_TEST(image_map_rejects_malformed_section_rows) {
    const std::string head =
        "base=0x200 entry=0x200\nsection address size\n";
    const std::string tail = "symbol value size binding\n";
    expect_failure("decimal address", head + ".text 512 16\n" + tail, 3,
                   "invalid section address");
    expect_failure("bad hex digits", head + ".text 0x2g0 16\n" + tail, 3,
                   "invalid section address");
    expect_failure("missing 0x prefix", head + ".text 200 16\n" + tail, 3,
                   "invalid section address");
    expect_failure("negative size", head + ".text 0x200 -4\n" + tail, 3,
                   "invalid section size");
    expect_failure("hex size", head + ".text 0x200 0x10\n" + tail, 3,
                   "invalid section size");
    expect_failure("extra field", head + ".text 0x200 16 8\n" + tail, 3,
                   "expected section row");
    expect_failure("missing size", head + ".text 0x200\n" + tail, 3,
                   "expected section row");
    expect_failure("duplicate section header",
                   head + "section address size\n" + tail, 3,
                   "unexpected second 'section address size' header");
}

KRDBG_TEST(image_map_rejects_malformed_symbol_rows) {
    const std::string head =
        "base=0x200 entry=0x200\nsection address size\n.text 0x200 16\n"
        "symbol value size binding\n";
    expect_failure("decimal value", head + "_start 512 0 global\n", 5,
                   "invalid symbol value");
    expect_failure("bad hex value", head + "_start 0x2g0 0 global\n", 5,
                   "invalid symbol value");
    expect_failure("negative size", head + "_start 0x200 -1 global\n", 5,
                   "invalid symbol size");
    expect_failure("hex size", head + "_start 0x200 0x8 global\n", 5,
                   "invalid symbol size");
    expect_failure("unknown binding", head + "_start 0x200 0 weak\n", 5,
                   "invalid binding");
    expect_failure("missing binding", head + "_start 0x200 0\n", 5,
                   "expected symbol row");
    expect_failure("extra field", head + "_start 0x200 0 global extra\n", 5,
                   "expected symbol row");
    expect_failure("section header after symbols",
                   head + "section address size\n", 5,
                   "unexpected 'section address size' header after symbols");
    expect_failure("second symbol header",
                   head + "symbol value size binding\n", 5,
                   "unexpected second 'symbol value size binding' header");
}

KRDBG_TEST(image_map_rejects_values_that_overflow_the_model) {
    const std::string head =
        "base=0x200 entry=0x200\nsection address size\n";
    const std::string tail = "symbol value size binding\n";
    expect_failure("section address + size",
                   head + ".text 0xfffffffffffffff0 32\n" + tail, 3,
                   "address + size overflows");
    expect_failure("section address token",
                   head + ".text 0x10000000000000000 16\n" + tail, 3,
                   "invalid section address");
    expect_failure("section size token",
                   head + ".text 0x200 18446744073709551616\n" + tail, 3,
                   "invalid section size");
    // Each section's own range fits; their total does not.
    expect_failure("loaded total",
                   head + ".text 0x1 18446744073709551614\n.data 0x1 2\n" +
                       tail,
                   4, "loaded section sizes overflow");
    expect_failure("debug-only total",
                   head + ".debug_info 0x0 18446744073709551615\n"
                          ".kdbg 0x0 1\n" +
                       tail,
                   4, "debug-only section sizes overflow");
    expect_failure("symbol value token",
                   head + ".text 0x200 16\nsymbol value size binding\n"
                          "_start 0xfffffffffffffffff 0 global\n",
                   5, "invalid symbol value");
    expect_failure("symbol size token",
                   head + ".text 0x200 16\nsymbol value size binding\n"
                          "_start 0x200 18446744073709551616 global\n",
                   5, "invalid symbol size");
}

// ---------------------------------------------------------------------------
// Producer contract: a map generated by the current toolchain fixture parses
// back to exactly the linked sections and symbols in producer order.
// ---------------------------------------------------------------------------

KRDBG_TEST(image_map_round_trips_a_current_toolchain_fixture) {
    krc::toolchain::Source source;
    source.name = "image_map_fixture.c";
    source.text =
        "int helper(int value) { return value + 2; }\n"
        "int main(void) { return helper(40); }\n";
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.debug = true;

    const krc::toolchain::CompileResult compiled =
        krc::toolchain::compile(source, options);
    CHECK(compiled.ok);
    if (!compiled.ok) {
        return;
    }
    const krc::toolchain::AssembleResult assembled =
        krc::toolchain::assemble(compiled.assembly, compiled.debug_info,
                                 options);
    CHECK(assembled.ok);
    if (!assembled.ok) {
        return;
    }
    std::vector<krc::toolchain::Object> objects;
    objects.push_back(
        krc::toolchain::Object{source.name, assembled.object});
    const krc::toolchain::LinkResult linked =
        krc::toolchain::link(objects, options);
    CHECK(linked.ok);
    if (!linked.ok) {
        return;
    }
    const std::string text = krc::toolchain::map_text(linked);
    CHECK(!text.empty());

    const ImageMap map = parse_ok(text);
    CHECK_EQ(map.raw, text);
    CHECK_EQ(map.base, linked.base);
    CHECK_EQ(map.entry, linked.entry);

    CHECK_EQ(map.sections.size(), linked.sections.size());
    for (std::size_t index = 0;
         index < map.sections.size() && index < linked.sections.size();
         ++index) {
        const ImageMapSection& parsed = map.sections[index];
        const krc::toolchain::SectionInfo& produced = linked.sections[index];
        CHECK_EQ(parsed.name, produced.name);
        CHECK_EQ(parsed.address, produced.address);
        CHECK_EQ(parsed.size, produced.size);
        CHECK_EQ(parsed.loaded,
                 !krdbg::is_debug_only_section(produced.name,
                                               produced.address));
    }

    CHECK_EQ(map.symbols.size(), linked.symbols.size());
    for (std::size_t index = 0;
         index < map.symbols.size() && index < linked.symbols.size();
         ++index) {
        const ImageMapSymbol& parsed = map.symbols[index];
        const krc::toolchain::SymbolInfo& produced = linked.symbols[index];
        CHECK_EQ(parsed.name, produced.name);
        CHECK_EQ(parsed.value, produced.value);
        CHECK_EQ(parsed.size, produced.size);
        CHECK_EQ(parsed.global, produced.global);
    }

    // The generated map carries both loaded code and debug containers.
    bool saw_text = false;
    bool saw_debug_info = false;
    bool saw_kdbg = false;
    std::uint64_t loaded_bytes = 0;
    std::uint64_t debug_only_bytes = 0;
    std::uint64_t load_end = 0;
    for (const ImageMapSection& section : map.sections) {
        if (section.name.starts_with(".text")) {
            saw_text = saw_text || section.loaded;
        } else if (section.name == ".debug_info") {
            saw_debug_info = saw_debug_info || (!section.loaded &&
                                                section.address == 0);
        } else if (section.name == ".kdbg") {
            saw_kdbg =
                saw_kdbg || (!section.loaded && section.address == 0);
        }
        if (section.loaded) {
            loaded_bytes += section.size;
            load_end =
                std::max(load_end, section.address + section.size);
        } else {
            debug_only_bytes += section.size;
        }
    }
    CHECK(saw_text);
    CHECK(saw_debug_info);
    CHECK(saw_kdbg);
    CHECK_EQ(map.loaded_bytes, loaded_bytes);
    CHECK_EQ(map.debug_only_bytes, debug_only_bytes);
    CHECK_EQ(map.load_end, load_end);
    CHECK(map.loaded_bytes > 0U);
    CHECK(map.debug_only_bytes > 0U);
    CHECK(map.load_end > map.base);

    bool saw_main = false;
    bool saw_helper = false;
    for (const ImageMapSymbol& symbol : map.symbols) {
        if (symbol.name == "main") {
            saw_main = saw_main || (symbol.global &&
                                    symbol.value == map.entry);
        } else if (symbol.name == "helper") {
            saw_helper = saw_helper || symbol.global;
        }
    }
    CHECK(saw_main);
    CHECK(saw_helper);
}
