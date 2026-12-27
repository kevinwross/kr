#include "doctest.h"

#include "asm/kr232_object.h"
#include "krc/toolchain.h"
#include "krc/image/k232.h"
#include "linker/kr232_image.h"
#include "linker/linker.h"
#include "linker/kro_object.h"

#include <cstdint>
#include <string>
#include <vector>

using krc::linker::Kr232Image;
using krc::linker::Kr232Section;
using krc::linker::write_kr232_image;

namespace {

std::uint32_t read32(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) |
           (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

std::uint16_t read16(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

std::size_t section_index(const std::vector<std::uint8_t>& bytes,
                          const std::string& name) {
    if (bytes.size() < 64) {
        return static_cast<std::size_t>(-1);
    }
    const std::uint32_t table = read32(bytes, 32);
    const std::uint32_t strings = read32(bytes, 36);
    const std::uint16_t count = read16(bytes, 22);
    for (std::uint16_t index = 0; index < count; ++index) {
        const std::size_t at = table + static_cast<std::size_t>(index) * 32;
        if (at + 32 > bytes.size()) {
            break;
        }
        const std::size_t name_at = strings + read32(bytes, at);
        std::string found;
        for (std::size_t pos = name_at; pos < bytes.size() && bytes[pos] != 0; ++pos) {
            found.push_back(static_cast<char>(bytes[pos]));
        }
        if (found == name) {
            return index;
        }
    }
    return static_cast<std::size_t>(-1);
}

Kr232Image kernel_image() {
    Kr232Image image;
    image.entry = 0x0200;
    image.image_base = 0;
    image.sections.push_back(Kr232Section{".text", 1, 5 /* alloc | execute */, 0x0200, 4, {0x71}});
    image.sections.push_back(Kr232Section{".kdbg", 1, 8 /* debug */, 0, 1, {0xAA}});
    return image;
}

}  // namespace

TEST_CASE("a kr232 image carries the ADR 0058 header") {
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE(write_kr232_image(kernel_image(), bytes, error));

    REQUIRE(bytes.size() >= 64);
    CHECK(bytes[0] == 'K');
    CHECK(bytes[1] == '2');
    CHECK(bytes[2] == '3');
    CHECK(bytes[3] == '2');
    CHECK(read16(bytes, 4) == 1);   // container version
    CHECK(read16(bytes, 6) == 2);   // kind executable
    CHECK(read32(bytes, 8) == 0);   // no debug payload flagged here
    CHECK(read32(bytes, 12) == 64);
    CHECK(read32(bytes, 16) == 0x0200);
    CHECK(read16(bytes, 20) == 3);  // ABI version
    CHECK(read16(bytes, 22) == 3);  // text, kdbg, and the synthesized reset
    CHECK(read16(bytes, 24) == 5);  // target id
    CHECK(read32(bytes, 28) == 0);  // kernel base
    CHECK(read32(bytes, 44) == bytes.size());
    CHECK(read32(bytes, 48) != 0);
}

TEST_CASE("the section records and CRC match the payload") {
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE(write_kr232_image(kernel_image(), bytes, error));

    const std::uint32_t table = read32(bytes, 32);
    const std::uint32_t strings = read32(bytes, 36);
    REQUIRE(table + 64 <= bytes.size());

    // First record: .text at 0x0200, one byte, alloc|execute.
    CHECK(read16(bytes, table + 4) == 1);
    CHECK(read16(bytes, table + 6) == 5);
    CHECK(read32(bytes, table + 8) == 0x0200);
    CHECK(read32(bytes, table + 16) == 1);
    const std::uint32_t text_name = strings + read32(bytes, table);
    CHECK(std::string(reinterpret_cast<const char*>(bytes.data() + text_name)) == ".text");
    CHECK(bytes[read32(bytes, table + 12)] == 0x71);

    // Second record: .kdbg unallocated, debug.
    const std::uint32_t second = table + 32;
    CHECK(read16(bytes, second + 6) == 8);
    CHECK(read32(bytes, second + 8) == 0);
    const std::uint32_t kdbg_name = strings + read32(bytes, second);
    CHECK(std::string(reinterpret_cast<const char*>(bytes.data() + kdbg_name)) == ".kdbg");
    CHECK(strings + 10 <= bytes.size());
    CHECK(read32(bytes, 40) == bytes.size() - strings);

    // Third record: the synthesized 4-byte .reset at 0x0100, holding the entry.
    const std::uint32_t third = table + 64;
    CHECK(read16(bytes, third + 6) == 1);  // alloc
    CHECK(read32(bytes, third + 8) == 0x0100);
    CHECK(read32(bytes, third + 16) == 4);
    const std::uint32_t reset_name = strings + read32(bytes, third);
    CHECK(std::string(reinterpret_cast<const char*>(bytes.data() + reset_name)) == ".reset");
    CHECK(read32(bytes, read32(bytes, third + 12)) == 0x0200);  // the entry

    // The CRC is over the whole file with its own field zeroed.
    std::vector<std::uint8_t> copy = bytes;
    copy[48] = copy[49] = copy[50] = copy[51] = 0;
    CHECK(krc::linker::crc32(copy) == read32(bytes, 48));
}

TEST_CASE("the writer refuses an entry outside text and overlapping sections") {
    std::string error;
    std::vector<std::uint8_t> bytes;

    Kr232Image outside = kernel_image();
    outside.entry = 0x0300;  // past the one-byte .text
    CHECK(!write_kr232_image(outside, bytes, error));
    CHECK(!error.empty());

    Kr232Image overlap;
    overlap.entry = 0x104;
    overlap.sections.push_back(Kr232Section{".a", 1, 5, 0x104, 4, {0x71, 0x71}});
    overlap.sections.push_back(Kr232Section{".b", 1, 5, 0x105, 4, {0x71}});
    CHECK(!write_kr232_image(overlap, bytes, error));

    Kr232Image user_out_of_range = kernel_image();
    user_out_of_range.image_base = 0x08000000;  // .text at 0x0200 is now outside user RAM
    CHECK(!write_kr232_image(user_out_of_range, bytes, error));
}

TEST_CASE("a linked image maps onto the kr232 container") {
    krc::linker::LinkedImage linked;
    linked.target_id = 5;
    linked.base = 0;
    linked.entry = 0x0200;
    krc::linker::LinkedSection text;
    text.name = ".text";
    text.type = static_cast<krc::linker::KroSectionType>(1);
    text.flags = 5;  // alloc | execute
    text.address = 0x0200;
    text.alignment = 4;
    text.data = {0x71};
    text.size = 1;
    linked.sections.push_back(text);

    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE(krc::linker::write_kr232_container(linked, bytes, error));
    CHECK(read16(bytes, 24) == 5);        // target id
    CHECK(read32(bytes, 16) == 0x0200);   // entry
    CHECK(read16(bytes, 22) == 2);        // text and the synthesized reset
}
TEST_CASE("the linker writes a kr232 container for a kr232 object") {
    krc::asm_kr232::Program program;
    program.sections.push_back(krc::asm_kr232::Section{".text", {0x73}, 4});  // sys
    program.symbols.push_back(krc::asm_kr232::Symbol{"main", 0, 0, true});

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    std::string error;
    REQUIRE(krc::asm_kr232::make_object(program, profile, object, error));
    std::vector<std::uint8_t> object_bytes;
    REQUIRE(krc::linker::write_object(object, object_bytes, error));

    std::vector<krc::toolchain::Object> objects(1);
    objects[0].name = "start.o";
    objects[0].bytes = object_bytes;
    krc::toolchain::Options options;  // the target is inferred from the object
    const krc::toolchain::LinkResult linked = krc::toolchain::link(objects, options);
    REQUIRE_MESSAGE(linked.ok, linked.error);
    REQUIRE(linked.image.size() >= 64);
    CHECK(linked.image[0] == 'K');
    CHECK(linked.image[1] == '2');
    CHECK(linked.image[2] == '3');
    CHECK(linked.image[3] == '2');
    CHECK(read16(linked.image, 24) == 5);   // target id
    CHECK(read32(linked.image, 28) == 0);   // kernel base
    CHECK(read32(linked.image, 16) != 0);   // an entry inside text
}
TEST_CASE("a section payload is readable by name from a container") {
    Kr232Image image;
    image.entry = 0x0200;
    image.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71}});
    image.sections.push_back(Kr232Section{".kdbg", 1, 8, 0, 1, {0xDE, 0xAD}});
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE(write_kr232_image(image, bytes, error));

    std::span<const std::uint8_t> payload;
    REQUIRE(krc::image::read_k232_section(bytes, ".kdbg", payload, error));
    REQUIRE(payload.size() == 2);
    CHECK(payload[0] == 0xDE);
    CHECK(payload[1] == 0xAD);

    std::span<const std::uint8_t> missing;
    CHECK(!krc::image::read_k232_section(bytes, ".nope", missing, error));
    CHECK(error.find(".nope") != std::string::npos);

    const std::uint8_t not_container[] = {'n', 'o', 'p', 'e'};
    CHECK(!krc::image::read_k232_section(not_container, ".kdbg", missing, error));
}

TEST_CASE("the k232 section reader verifies the checksum and bounds section names") {
    // M-33: the reader used a pointer-constructed string_view (strlen past the
    // buffer) and never checked the CRC. Both a corrupt payload and an
    // unterminated string table must be refused, not read past.
    Kr232Image image;
    image.entry = 0x0200;
    image.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71}});
    image.sections.push_back(Kr232Section{".kdbg", 1, 8, 0, 1, {0xDE, 0xAD, 0xBE, 0xEF}});
    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(write_kr232_image(image, bytes, error), error);
    std::span<const std::uint8_t> payload;
    REQUIRE(krc::image::read_k232_section(bytes, ".kdbg", payload, error));
    CHECK(payload.size() == 4);

    auto corrupt = bytes;
    corrupt[64] ^= 0xFF;  // mutate the .text payload; CRC no longer matches
    payload = {};
    error.clear();
    CHECK_FALSE(krc::image::read_k232_section(corrupt, ".kdbg", payload, error));
    CHECK(error.find("checksum") != std::string::npos);

    // Overwrite the string table with non-NUL bytes and recompute the CRC so the
    // checksum passes and only the name scan can reject the container.
    auto unterminated = bytes;
    const std::uint32_t strings = read32(unterminated, 36);
    const std::uint32_t strings_size = read32(unterminated, 40);
    REQUIRE(strings + strings_size <= unterminated.size());
    for (std::uint32_t i = 0; i < strings_size; ++i) {
        unterminated[strings + i] = 'A';
    }
    for (std::size_t i = 48; i < 52; ++i) {
        unterminated[i] = 0;
    }
    const std::uint32_t checksum = krc::linker::crc32(unterminated);
    for (unsigned index = 0; index < 4; ++index) {
        unterminated[48 + index] =
            static_cast<std::uint8_t>((checksum >> (index * 8)) & 0xFF);
    }
    payload = {};
    error.clear();
    CHECK_FALSE(krc::image::read_k232_section(unterminated, ".kdbg", payload, error));
    CHECK(error.find("terminated") != std::string::npos);

    // A header/file-size mismatch is refused before any table is scanned.
    auto truncated = bytes;
    truncated.pop_back();
    payload = {};
    error.clear();
    CHECK_FALSE(krc::image::read_k232_section(truncated, ".kdbg", payload, error));
    CHECK(error.find("file size") != std::string::npos);
}

TEST_CASE("a kr232 nobits section records its extent and contributes no payload") {
    // L4: a .bss is a nobits record (type 8) whose size at record+16 is the
    // in-memory extent. Before the fix the record carried data.size() (zero) and
    // the overlap/range checks never saw the section.
    Kr232Image image;
    image.entry = 0x0200;
    image.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71}});
    Kr232Section bss;
    bss.name = ".bss";
    bss.type = 8;
    bss.flags = 3;  // alloc | write
    bss.address = 0x0300;
    bss.alignment = 4;
    bss.size = 0x20;
    image.sections.push_back(bss);

    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(write_kr232_image(image, bytes, error), error);
    const std::size_t index = section_index(bytes, ".bss");
    REQUIRE(index != static_cast<std::size_t>(-1));
    const std::uint32_t table = read32(bytes, 32);
    const std::uint32_t strings = read32(bytes, 36);
    const std::size_t at = table + index * 32;
    CHECK(read16(bytes, at + 4) == 8);        // nobits
    CHECK(read16(bytes, at + 6) == 3);        // alloc | write
    CHECK(read32(bytes, at + 8) == 0x0300);   // address
    CHECK(read32(bytes, at + 16) == 0x20);    // extent, not payload length

    // No bytes were laid aside for the BSS: the table directly follows the text
    // payload byte and the synthesized 4-byte .reset payload, and the file size is
    // the table plus the string table.
    CHECK(table == 64 + 1 + 4);
    CHECK(strings == table + 3 * 32);  // .text, .bss and the synthesized .reset
    CHECK(read32(bytes, 44) == strings + read32(bytes, 40));
}

TEST_CASE("a kr232 nobits extent takes part in overlap and map-range checks") {
    std::vector<std::uint8_t> bytes;
    std::string error;

    Kr232Image overlap;
    overlap.entry = 0x0200;
    overlap.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71, 0x71}});
    Kr232Section bss;
    bss.name = ".bss";
    bss.type = 8;
    bss.flags = 3;
    bss.address = 0x0201;  // inside .text's two bytes (0x0200..0x0201)
    bss.alignment = 1;
    bss.size = 2;
    overlap.sections.push_back(bss);
    CHECK_FALSE(write_kr232_image(overlap, bytes, error));
    CHECK(error.find("overlap") != std::string::npos);

    Kr232Image outside;
    outside.entry = 0x0200;
    outside.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71}});
    Kr232Section far_bss;
    far_bss.name = ".bss";
    far_bss.type = 8;
    far_bss.flags = 3;
    far_bss.address = 0x07FFFFF8u;
    far_bss.alignment = 4;
    far_bss.size = 0x20;  // runs past kernel RAM
    outside.sections.push_back(far_bss);
    CHECK_FALSE(write_kr232_image(outside, bytes, error));
    CHECK(error.find("memory map") != std::string::npos);

    Kr232Image wrong_type;
    wrong_type.entry = 0x0200;
    wrong_type.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71}});
    Kr232Section data_as_kro_type;
    data_as_kro_type.name = ".data";
    data_as_kro_type.type = 3;  // a KRO type, not a container type
    data_as_kro_type.flags = 3;
    data_as_kro_type.address = 0x0300;
    data_as_kro_type.data = {1};
    wrong_type.sections.push_back(data_as_kro_type);
    CHECK_FALSE(write_kr232_image(wrong_type, bytes, error));
    CHECK(error.find("type") != std::string::npos);
}

TEST_CASE("a linked image maps KRO types to progbits/nobits and carries BSS extent") {
    krc::linker::LinkedImage linked;
    linked.target_id = 5;
    linked.base = 0;
    linked.entry = 0x0200;
    const auto add = [&](const std::string& name, krc::linker::KroSectionType type,
                         std::uint16_t flags, std::uint64_t address,
                         std::vector<std::uint8_t> data) {
        krc::linker::LinkedSection section;
        section.name = name;
        section.type = type;
        section.flags = flags;
        section.address = address;
        section.alignment = 4;
        section.data = std::move(data);
        section.size = section.data.size();
        linked.sections.push_back(std::move(section));
    };
    using krc::linker::KroSectionType;
    add(".text", KroSectionType::Text, 5, 0x0200, {0x71});
    add(".rodata", KroSectionType::Rodata, 1, 0x0210, {1, 2, 3, 4});
    add(".data", KroSectionType::Data, 3, 0x0220, {5, 6, 7, 8});
    krc::linker::LinkedSection bss;
    bss.name = ".bss";
    bss.type = KroSectionType::Bss;
    bss.flags = 3;
    bss.address = 0x0230;
    bss.alignment = 4;
    bss.size = 0x40;  // no payload bytes
    linked.sections.push_back(bss);
    krc::linker::LinkedSection kdbg;
    kdbg.name = ".kdbg";
    kdbg.type = KroSectionType::Debug;
    kdbg.flags = 0;
    kdbg.address = 0;
    kdbg.alignment = 1;
    kdbg.data = {0xAA, 0xBB};
    kdbg.size = 2;
    linked.sections.push_back(kdbg);

    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::write_kr232_container(linked, bytes, error), error);

    for (const char* name : {".text", ".rodata", ".data", ".bss", ".kdbg"}) {
        REQUIRE(section_index(bytes, name) != static_cast<std::size_t>(-1));
    }
    const std::uint32_t table = read32(bytes, 32);
    const std::size_t text = section_index(bytes, ".text");
    const std::size_t rodata = section_index(bytes, ".rodata");
    const std::size_t data = section_index(bytes, ".data");
    const std::size_t bss_record = section_index(bytes, ".bss");
    const std::size_t kdbg_record = section_index(bytes, ".kdbg");
    const auto field = [&](std::size_t index, std::size_t offset) {
        return table + index * 32 + offset;
    };
    // Every KRO section type maps to the container's 1 progbits / 8 nobits, with
    // the flags the type implies rather than the linker's input flags.
    CHECK(read16(bytes, field(text, 4)) == 1);
    CHECK(read16(bytes, field(text, 6)) == 5);
    CHECK(read16(bytes, field(rodata, 4)) == 1);
    CHECK(read16(bytes, field(rodata, 6)) == 1);
    CHECK(read16(bytes, field(data, 4)) == 1);
    CHECK(read16(bytes, field(data, 6)) == 3);
    CHECK(read16(bytes, field(bss_record, 4)) == 8);
    CHECK(read16(bytes, field(bss_record, 6)) == 3);
    CHECK(read32(bytes, field(bss_record, 16)) == 0x40);
    CHECK(read32(bytes, field(bss_record, 12)) == 0);  // no file payload
    CHECK(read16(bytes, field(kdbg_record, 4)) == 1);  // progbits, not KRO Debug=8
    CHECK(read16(bytes, field(kdbg_record, 6)) == 8);  // debug, unallocated
    CHECK((read32(bytes, 8) & 1u) != 0);            // debug payload present
    // Payload cursor skipped .bss: 64 header + text 1 + rodata 4 + data 4 + kdbg 2
    // + the synthesized reset 4.
    CHECK(read32(bytes, 32) == 79);
}

TEST_CASE("kr232 writer refuses oversized sections, counts and 32-bit truncations") {
    // M-32: the writer computed file offsets in u32 and cast the section count,
    // entry, addresses, alignment and extents without checks.
    Kr232Image many;
    many.entry = 0x0200;
    many.sections.reserve(65536);
    for (std::size_t i = 0; i < 65536; ++i) {
        many.sections.push_back(Kr232Section{".text", 1, 5, 0x0200, 4, {0x71}});
    }
    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK_FALSE(write_kr232_image(many, bytes, error));
    CHECK(error.find("too many sections") != std::string::npos);

    const auto linked_image = []() {
        krc::linker::LinkedImage linked;
        linked.target_id = 5;
        linked.base = 0;
        linked.entry = 0x0200;
        krc::linker::LinkedSection text;
        text.name = ".text";
        text.type = krc::linker::KroSectionType::Text;
        text.flags = 5;
        text.address = 0x0200;
        text.alignment = 4;
        text.data = {0x71};
        text.size = 1;
        linked.sections.push_back(text);
        return linked;
    };

    auto entry_too_wide = linked_image();
    entry_too_wide.entry = 0x1'0000'0000ull;
    error.clear();
    CHECK_FALSE(krc::linker::write_kr232_container(entry_too_wide, bytes, error));
    CHECK(error.find("entry") != std::string::npos);

    auto address_too_wide = linked_image();
    krc::linker::LinkedSection data;
    data.name = ".data";
    data.type = krc::linker::KroSectionType::Data;
    data.flags = 3;
    data.address = 0x1'0000'0000ull;
    data.alignment = 4;
    data.data = {1};
    data.size = 1;
    address_too_wide.sections.push_back(data);
    error.clear();
    CHECK_FALSE(krc::linker::write_kr232_container(address_too_wide, bytes, error));
    CHECK(error.find("address") != std::string::npos);
    CHECK(error.find(".data") != std::string::npos);

    auto alignment_too_wide = linked_image();
    alignment_too_wide.sections[0].alignment = 0x10000;
    error.clear();
    CHECK_FALSE(krc::linker::write_kr232_container(alignment_too_wide, bytes, error));
    CHECK(error.find("alignment") != std::string::npos);

    auto bss_too_wide = linked_image();
    krc::linker::LinkedSection bss;
    bss.name = ".bss";
    bss.type = krc::linker::KroSectionType::Bss;
    bss.flags = 3;
    bss.address = 0x0300;
    bss.alignment = 4;
    bss.size = 0x1'0000'0000ull;
    bss_too_wide.sections.push_back(bss);
    error.clear();
    CHECK_FALSE(krc::linker::write_kr232_container(bss_too_wide, bytes, error));
    CHECK(error.find("too large") != std::string::npos);
}
