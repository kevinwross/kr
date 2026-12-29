#include <doctest.h>

#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

#include "krc/debug/kdbg.h"
#include "linker/linker.h"

namespace {

std::string debug_bridge() {
    std::string records;
    records += "S 0 main.c";
    records.push_back('\0');
    records += "L start 0 3 1";
    records.push_back('\0');
    records += "F main start end 0 i32";
    records.push_back('\0');
    return records;
}

krc::linker::LinkedSection text_section() {
    krc::linker::LinkedSection text;
    text.name = ".text";
    text.type = krc::linker::KroSectionType::Text;
    text.flags = 0x1 | 0x4;  // alloc | execute: the KR32 writer validates placement
    text.address = 0x100;
    text.alignment = 2;
    text.data.assign(16, 0x5A);
    text.size = text.data.size();
    return text;
}

krc::linker::LinkedImage debug_image(std::uint32_t target_id) {
    krc::linker::LinkedImage image;
    image.target_id = target_id;
    image.base = target_id == 2 ? 0x100 : 0x10000;
    image.entry = image.base;
    auto text = text_section();
    text.address = static_cast<std::uint32_t>(image.base);
    image.sections.push_back(std::move(text));
    krc::linker::LinkedSection info;
    info.name = ".debug_info";
    info.type = krc::linker::KroSectionType::Debug;
    info.alignment = 1;
    const auto records = debug_bridge();
    info.data.assign(records.begin(), records.end());
    info.size = info.data.size();
    image.sections.push_back(std::move(info));
    image.symbols.push_back(
        {"start", image.base, 16, 0, krc::linker::KroSymbolBinding::Global});
    image.symbols.push_back(
        {"end", image.base + 16, 0, 0, krc::linker::KroSymbolBinding::Global});
    image.symbols.push_back(
        {"main", image.base, 0, 0, krc::linker::KroSymbolBinding::Global});
    return image;
}

}  // namespace

TEST_CASE("KDBG round-trips sources, functions, variables, and types") {
    krc::debug::KdbgImage image;
    image.build_id = 0x1122334455667788ull;
    image.compiler = "krc test";
    image.sources.push_back({0, "hello.c"});
    image.lines.push_back({0x1000, 0, 4, 5});
    image.functions.push_back({"main", 0x1000, 0x1040, 24, "i32"});
    image.symbols.push_back({"main", 0x1000, 0x40, "i32"});
    image.variables.push_back({"main", "value", 8, 4, "i32"});
    krc::debug::KdbgType type;
    type.name = "Pair";
    type.size = 8;
    type.kind = "struct";
    type.members.push_back({"a", 0, 4, "i32"});
    type.members.push_back({"b", 4, 4, "i32"});
    image.types.push_back(type);

    const auto bytes = krc::debug::encode_kdbg(image);
    REQUIRE(bytes.size() > 64);
    CHECK_EQ(bytes[0], 'K');
    CHECK_EQ(bytes[1], 'D');
    CHECK_EQ(bytes[2], 'B');
    CHECK_EQ(bytes[3], 'G');

    krc::debug::KdbgImage decoded;
    std::string error;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg(bytes, decoded, error), error);
    CHECK_EQ(decoded.build_id, image.build_id);
    CHECK_EQ(decoded.compiler, image.compiler);
    REQUIRE_EQ(decoded.sources.size(), 1);
    CHECK_EQ(decoded.sources[0].path, "hello.c");
    REQUIRE_EQ(decoded.functions.size(), 1);
    CHECK_EQ(decoded.functions[0].name, "main");
    CHECK_EQ(decoded.functions[0].frame, 24);
    REQUIRE_EQ(decoded.variables.size(), 1);
    CHECK_EQ(decoded.variables[0].name, "value");
    CHECK_EQ(decoded.variables[0].offset, 8);
    REQUIRE_EQ(decoded.types.size(), 1);
    CHECK_EQ(decoded.types[0].name, "Pair");
    REQUIRE_EQ(decoded.types[0].members.size(), 2);
    CHECK_EQ(decoded.types[0].members[1].offset, 4);

    const auto text = krc::debug::dump_kdbg_text(decoded);
    CHECK(text.find("function main") != std::string::npos);
    CHECK(text.find("type Pair") != std::string::npos);
    const auto json = krc::debug::dump_kdbg_json(decoded);
    CHECK(json.find("\"Pair\"") != std::string::npos);
}

TEST_CASE("KDBG v1.3 carries non-breakable line flags") {
    krc::debug::KdbgImage image;
    image.sources.push_back({0, "cleanup.cpp"});
    image.lines.push_back({0x1000, 0, 13, 0, false});
    image.lines.push_back({0x1004, 0, 11, 0, true});
    const auto bytes = krc::debug::encode_kdbg(image);

    krc::debug::KdbgImage decoded;
    std::string error;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg(bytes, decoded, error), error);
    CHECK_EQ(decoded.minor_version, 3);
    REQUIRE_EQ(decoded.lines.size(), static_cast<std::size_t>(2));
    CHECK_FALSE(decoded.lines[0].breakable);
    CHECK(decoded.lines[1].breakable);
    const auto text = krc::debug::dump_kdbg_text(decoded);
    CHECK(text.find("line 0x1000 source=0 line=13 column=0 breakable=0") !=
          std::string::npos);
    CHECK(text.find("line 0x1004 source=0 line=11 column=0\n") !=
          std::string::npos);

    krc::debug::KdbgImage plain;
    plain.sources.push_back({0, "plain.cpp"});
    plain.lines.push_back({0x2000, 0, 7, 0});
    const auto plain_bytes = krc::debug::encode_kdbg(plain);
    krc::debug::KdbgImage plain_decoded;
    REQUIRE_MESSAGE(
        krc::debug::decode_kdbg(plain_bytes, plain_decoded, error), error);
    CHECK_EQ(plain_decoded.minor_version, 1);
    REQUIRE_EQ(plain_decoded.lines.size(), static_cast<std::size_t>(1));
    CHECK(plain_decoded.lines[0].breakable);
}

TEST_CASE("KDBG rejects a corrupted checksum") {
    krc::debug::KdbgImage image;
    image.sources.push_back({0, "hello.c"});
    auto bytes = krc::debug::encode_kdbg(image);
    REQUIRE(bytes.size() > 60);
    bytes[60] ^= 0xFF;
    krc::debug::KdbgImage decoded;
    std::string error;
    CHECK_FALSE(krc::debug::decode_kdbg(bytes, decoded, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("KDBG stores the image base in the reserved header bytes") {
    krc::debug::KdbgImage image;
    image.image_base = 0x1122334455667788ull;
    const auto bytes = krc::debug::encode_kdbg(image);
    REQUIRE(bytes.size() > 64);
    CHECK_EQ(bytes[56], 0x88);
    CHECK_EQ(bytes[57], 0x77);
    CHECK_EQ(bytes[63], 0x11);

    krc::debug::KdbgImage decoded;
    std::string error;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg(bytes, decoded, error), error);
    CHECK_EQ(decoded.image_base, image.image_base);
}

TEST_CASE("A KR32 image carries .kdbg with the base it was built for") {
    auto linked = debug_image(1);
    std::string error;
    REQUIRE_MESSAGE(krc::linker::attach_kdbg(linked, error), error);

    std::vector<std::uint8_t> bytes;
    REQUIRE_MESSAGE(krc::linker::write_kr32_executable(linked, bytes, error), error);

    krc::debug::KdbgSection section;
    REQUIRE_MESSAGE(krc::debug::find_kdbg_section(bytes, section, error), error);
    CHECK_EQ(section.container, "k32");
    CHECK_EQ(section.image_base, 0x10000);

    krc::debug::KdbgImage decoded;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg_image(bytes, decoded, error), error);
    CHECK_EQ(decoded.image_base, 0x10000);
    CHECK_EQ(decoded.target_id, 1);
    REQUIRE_EQ(decoded.functions.size(), 1);
    CHECK_EQ(decoded.functions[0].start, 0x10000);

    krc::debug::KdbgImage other;
    other.image_base = 0x20000;
    other.sources.push_back({0, "main.c"});
    const auto payload = krc::debug::encode_kdbg(other);
    for (auto& linked_section : linked.sections) {
        if (linked_section.name == ".kdbg") {
            linked_section.data = payload;
            linked_section.size = payload.size();
        }
    }
    std::vector<std::uint8_t> mismatched;
    REQUIRE_MESSAGE(krc::linker::write_kr32_executable(linked, mismatched, error),
                    error);
    krc::debug::KdbgImage rejected;
    CHECK_FALSE(krc::debug::decode_kdbg_image(mismatched, rejected, error));
    CHECK(error.find("does not match") != std::string::npos);
}

TEST_CASE("a KR16 container whose section-table offset wraps is refused") {
    // DGX/Basalt Low: the kex path added kSectionEntrySize to a u32 table
    // offset, so 0xFFFFFFF0 + 32 wrapped to 0x10 and passed the bounds check,
    // after which the image_base read indexed past the buffer.
    std::vector<std::uint8_t> image(64, 0);
    image[0] = 'K';
    image[1] = 'R';
    image[2] = '1';
    image[3] = '6';
    image[20] = 1;  // section count
    const std::uint32_t table = 0xFFFFFFF0u;
    for (unsigned index = 0; index < 4; ++index) {
        image[28 + index] = static_cast<std::uint8_t>((table >> (8 * index)) & 0xFF);
        image[36 + index] = 0;  // string offset
    }
    krc::debug::KdbgSection section;
    std::string error;
    CHECK_FALSE(krc::debug::find_kdbg_section(image, section, error));
    CHECK(error.find("out of bounds") != std::string::npos);
}
