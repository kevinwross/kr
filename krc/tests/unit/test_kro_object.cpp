#include <cstdint>
#include <limits>
#include <ostream>
#include <string>
#include <vector>

#include "doctest.h"
#include "linker/kro_object.h"

namespace {

krc::linker::KroObject sample_object() {
    krc::linker::KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;

    krc::linker::KroSection text;
    text.name = ".text";
    text.type = krc::linker::KroSectionType::Text;
    text.flags = 0x1 | 0x4;
    text.alignment = 4;
    text.data = {0x2A, 0x08, 0x20, 0x00, 0x00, 0x00, 0x00, 0x76};
    object.sections.push_back(text);

    krc::linker::KroSection data;
    data.name = ".data";
    data.type = krc::linker::KroSectionType::Data;
    data.flags = 0x1 | 0x2;
    data.alignment = 4;
    data.data = {72, 105, 0};
    object.sections.push_back(data);

    krc::linker::KroSymbol start;
    start.name = "_start";
    start.binding = krc::linker::KroSymbolBinding::Global;
    start.type = krc::linker::KroSymbolType::Function;
    start.section = 0;
    start.value = 0;
    start.size = 8;
    object.symbols.push_back(start);

    krc::linker::KroSymbol message;
    message.name = "msg";
    message.type = krc::linker::KroSymbolType::Object;
    message.section = 1;
    message.value = 0;
    message.size = 3;
    object.symbols.push_back(message);

    krc::linker::KroRelocation relocation;
    relocation.section = 0;
    relocation.type = krc::linker::KroRelocationType::Abs32;
    relocation.width = 4;
    relocation.offset = 4;
    relocation.symbol = 0;
    relocation.addend = 0;
    object.relocations.push_back(relocation);
    return object;
}

}  // namespace

TEST_CASE("KRO writer and reader round-trip an object") {
    const auto original = sample_object();
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::write_object(original, bytes, error), error);
    REQUIRE(bytes.size() >= 120);
    CHECK(bytes[0] == 'K');
    CHECK(bytes[1] == 'R');
    CHECK(bytes[2] == 'O');
    CHECK(bytes[3] == 0);

    krc::linker::KroObject decoded;
    REQUIRE_MESSAGE(krc::linker::read_object(bytes, decoded, error), error);
    CHECK(decoded.target_id == 1);
    CHECK(decoded.pointer_width == 32);
    CHECK(decoded.sections.size() == 2);
    CHECK(decoded.symbols.size() == 2);
    CHECK(decoded.relocations.size() == 1);
    CHECK(decoded.sections[0].name == ".text");
    CHECK(decoded.sections[0].data == original.sections[0].data);
    CHECK(decoded.sections[1].name == ".data");
    CHECK(decoded.sections[1].data == original.sections[1].data);
    CHECK(decoded.symbols[0].name == "_start");
    CHECK(decoded.symbols[1].name == "msg");
    CHECK(decoded.relocations[0].offset == 4);
    CHECK(decoded.relocations[0].type == krc::linker::KroRelocationType::Abs32);
}

TEST_CASE("KRO output is deterministic and CRC-checked") {
    const auto object = sample_object();
    std::vector<std::uint8_t> first;
    std::vector<std::uint8_t> second;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::write_object(object, first, error), error);
    REQUIRE_MESSAGE(krc::linker::write_object(object, second, error), error);
    CHECK(first == second);

    auto corrupt = first;
    corrupt[108] ^= 0xFF;
    krc::linker::KroObject decoded;
    CHECK_FALSE(krc::linker::read_object(corrupt, decoded, error));
    CHECK(error.find("CRC") != std::string::npos);
}

TEST_CASE("KRO reader rejects bad magic") {
    auto bytes = std::vector<std::uint8_t>(120, 0);
    krc::linker::KroObject decoded;
    std::string error;
    CHECK_FALSE(krc::linker::read_object(bytes, decoded, error));
    CHECK(error.find("magic") != std::string::npos);
}

TEST_CASE("KRO reader refuses a section payload whose end wraps 64 bits") {
    // H-11/L1: payload and size are attacker-controlled u64s. A payload near the
    // top of the range plus a size that wraps their sum back below the file size
    // passed the old `payload + size > bytes.size()` check, and the copy then read
    // past the vector. Recompute the CRC so the bounds check, not the checksum, is
    // what rejects the object.
    const auto original = sample_object();
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::write_object(original, bytes, error), error);

    constexpr std::size_t kSectionTable = 120;
    const auto put_u64 = [](std::vector<std::uint8_t>& target, std::size_t at,
                            std::uint64_t value) {
        for (unsigned index = 0; index < 8; ++index) {
            target[at + index] = static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
        }
    };
    put_u64(bytes, kSectionTable + 16, 0xFFFFFFFFFFFFFFF0ull);  // payload
    put_u64(bytes, kSectionTable + 24, 0x20);                    // size; sum wraps to 0x10
    for (std::size_t index = 108; index < 112; ++index) {
        bytes[index] = 0;
    }
    const auto checksum = krc::linker::crc32(bytes);
    for (unsigned index = 0; index < 4; ++index) {
        bytes[108 + index] = static_cast<std::uint8_t>((checksum >> (index * 8)) & 0xFF);
    }

    krc::linker::KroObject decoded;
    error.clear();
    CHECK_FALSE(krc::linker::read_object(bytes, decoded, error));
    CHECK(error.find("payload") != std::string::npos);

    // A payload that is simply too long near the end is still refused, and a
    // payload at the very end with a zero size stays valid.
    auto direct = bytes;
    put_u64(direct, kSectionTable + 16, static_cast<std::uint64_t>(direct.size() - 4));
    put_u64(direct, kSectionTable + 24, 8);
    for (std::size_t index = 108; index < 112; ++index) {
        direct[index] = 0;
    }
    const auto direct_checksum = krc::linker::crc32(direct);
    for (unsigned index = 0; index < 4; ++index) {
        direct[108 + index] =
            static_cast<std::uint8_t>((direct_checksum >> (index * 8)) & 0xFF);
    }
    error.clear();
    CHECK_FALSE(krc::linker::read_object(direct, decoded, error));
    CHECK(error.find("payload") != std::string::npos);
}

TEST_CASE("KRO reader bounds the string-table sentinel and relocation records") {
    const auto put_u64 = [](std::vector<std::uint8_t>& target, std::size_t at,
                            std::uint64_t value) {
        for (unsigned index = 0; index < 8; ++index) {
            target[at + index] =
                static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
        }
    };
    const auto refresh_crc = [](std::vector<std::uint8_t>& target) {
        for (std::size_t index = 108; index < 112; ++index) {
            target[index] = 0;
        }
        const auto checksum = krc::linker::crc32(target);
        for (unsigned index = 0; index < 4; ++index) {
            target[108 + index] =
                static_cast<std::uint8_t>((checksum >> (index * 8)) & 0xFF);
        }
    };
    const auto original = sample_object();
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::write_object(original, bytes, error), error);

    // Basalt Low: a string table starting at EOF with a size that wrapped the
    // u64 sum reached `bytes[string_table]` one byte out of bounds.
    auto sentinel = bytes;
    put_u64(sentinel, 36, static_cast<std::uint64_t>(sentinel.size()));
    put_u64(sentinel, 44, std::numeric_limits<std::uint64_t>::max());
    refresh_crc(sentinel);
    krc::linker::KroObject decoded;
    error.clear();
    CHECK_FALSE(krc::linker::read_object(sentinel, decoded, error));
    CHECK(error.find("string table") != std::string::npos);

    // Relocation records were index-checked only: bound offset+width against the
    // source section and reject unsupported widths while reading.
    auto out_of_bounds = sample_object();
    out_of_bounds.relocations[0].offset = 8;  // width 4, .text size 8
    std::vector<std::uint8_t> bad_bytes;
    error.clear();
    REQUIRE_MESSAGE(krc::linker::write_object(out_of_bounds, bad_bytes, error), error);
    error.clear();
    CHECK_FALSE(krc::linker::read_object(bad_bytes, decoded, error));
    CHECK(error.find("relocation") != std::string::npos);
    CHECK(error.find("outside its section") != std::string::npos);

    auto wrapping = sample_object();
    wrapping.relocations[0].offset = std::numeric_limits<std::uint64_t>::max() - 1;
    error.clear();
    REQUIRE_MESSAGE(krc::linker::write_object(wrapping, bad_bytes, error), error);
    error.clear();
    CHECK_FALSE(krc::linker::read_object(bad_bytes, decoded, error));
    CHECK(error.find("relocation") != std::string::npos);

    auto bad_width = sample_object();
    bad_width.relocations[0].width = 3;
    error.clear();
    REQUIRE_MESSAGE(krc::linker::write_object(bad_width, bad_bytes, error), error);
    error.clear();
    CHECK_FALSE(krc::linker::read_object(bad_bytes, decoded, error));
    CHECK(error.find("width") != std::string::npos);
}
