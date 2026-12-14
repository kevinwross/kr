#include <cstdint>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "doctest.h"
#include "linker/kro_object.h"
#include "linker/linker.h"

namespace {

krc::linker::KroObject make_object(std::vector<std::uint8_t> text, std::string symbol,
                                   bool has_relocation) {
    krc::linker::KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;

    krc::linker::KroSection section;
    section.name = ".text";
    section.type = krc::linker::KroSectionType::Text;
    section.flags = 0x1 | 0x4;
    section.alignment = 4;
    section.size = text.size();
    section.data = std::move(text);
    object.sections.push_back(std::move(section));

    krc::linker::KroSymbol defined;
    defined.name = std::move(symbol);
    defined.binding = krc::linker::KroSymbolBinding::Global;
    defined.type = krc::linker::KroSymbolType::Function;
    defined.section = 0;
    defined.value = 0;
    object.symbols.push_back(std::move(defined));

    if (has_relocation) {
        krc::linker::KroSymbol external;
        external.name = "foo";
        external.binding = krc::linker::KroSymbolBinding::Global;
        external.section = 0xFFFFFFFFu;
        object.symbols.push_back(std::move(external));

        krc::linker::KroRelocation relocation;
        relocation.section = 0;
        relocation.type = krc::linker::KroRelocationType::Abs32;
        relocation.width = 4;
        relocation.offset = 0;
        relocation.symbol = 1;
        object.relocations.push_back(relocation);
    }
    return object;
}

krc::linker::KroSymbol make_symbol(std::string name,
                                   krc::linker::KroSymbolBinding binding,
                                   std::uint32_t section, std::uint64_t value) {
    krc::linker::KroSymbol symbol;
    symbol.name = std::move(name);
    symbol.binding = binding;
    symbol.type = krc::linker::KroSymbolType::Object;
    symbol.section = section;
    symbol.value = value;
    return symbol;
}

// A one-section object whose `.text` is the whole input. `symbols` are
// section-relative to that section, the way a compiler emits them.
krc::linker::KroObject make_text_object(
    std::vector<std::uint8_t> text, std::vector<krc::linker::KroSymbol> symbols,
    std::vector<krc::linker::KroRelocation> relocations = {}) {
    krc::linker::KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;
    krc::linker::KroSection section;
    section.name = ".text";
    section.type = krc::linker::KroSectionType::Text;
    section.flags = 0x1 | 0x4;
    section.alignment = 4;
    section.size = text.size();
    section.data = std::move(text);
    object.sections.push_back(std::move(section));
    object.symbols = std::move(symbols);
    object.relocations = std::move(relocations);
    return object;
}

krc::linker::KroRelocation make_relocation(krc::linker::KroRelocationType type,
                                           std::uint8_t width, std::uint64_t offset,
                                           std::uint32_t symbol, std::int64_t addend) {
    krc::linker::KroRelocation relocation;
    relocation.section = 0;
    relocation.type = type;
    relocation.width = width;
    relocation.offset = offset;
    relocation.symbol = symbol;
    relocation.addend = static_cast<std::uint64_t>(addend);
    return relocation;
}

// One `.text` object for a PC-relative test: `_start` (symbol 0) at offset 0 and
// `far` (symbol 1) at `far_offset`, with the caller's relocation placed in the
// section. A `call` puts its operand at offset 1 and uses addend -2, so its
// displacement is measured from the next instruction.
krc::linker::KroObject make_pc_relative_object(std::size_t text_size,
                                               std::uint64_t far_offset,
                                               krc::linker::KroRelocation relocation) {
    std::vector<std::uint8_t> text(text_size, 0);
    return make_text_object(
        std::move(text),
        {make_symbol("_start", krc::linker::KroSymbolBinding::Global, 0, 0),
         make_symbol("far", krc::linker::KroSymbolBinding::Global, 0, far_offset)},
        {relocation});
}

}  // namespace

TEST_CASE("linker resolves symbols and patches absolute relocations") {
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_object({0, 0, 0, 0}, "_start", true));
    objects.push_back(make_object({0xAA, 0xBB, 0xCC, 0xDD}, "foo", false));

    krc::linker::LinkOptions options;
    options.base = 0x00010000;
    options.entry_symbol = "_start";
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    REQUIRE(image.sections.size() == 1);
    REQUIRE(image.sections[0].data.size() == 8);
    CHECK(image.entry == 0x00010000);
    CHECK(image.sections[0].data[0] == 0x04);
    CHECK(image.sections[0].data[1] == 0x00);
    CHECK(image.sections[0].data[2] == 0x01);
    CHECK(image.sections[0].data[3] == 0x00);
    CHECK(image.sections[0].data[4] == 0xAA);
    CHECK(image.sections[0].data[5] == 0xBB);
    CHECK(image.sections[0].data[6] == 0xCC);
    CHECK(image.sections[0].data[7] == 0xDD);

    const auto find_symbol = [&](std::string_view name) -> std::uint64_t {
        for (const auto& symbol : image.symbols) {
            if (symbol.name == name) {
                return symbol.value;
            }
        }
        return 0;
    };
    CHECK(find_symbol("__heap_start") >= 0x00010000);
    CHECK(find_symbol("__stack_top") - find_symbol("__stack_limit") == 0x10000);
    CHECK(find_symbol("__heap_end") == find_symbol("__stack_limit"));
}

TEST_CASE("linker honors explicit section placement") {
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_object({0, 0, 0, 0}, "_start", false));
    krc::linker::LinkOptions options;
    options.section_addresses[".text"] = 0x00020000;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    REQUIRE_EQ(image.sections.size(), 1);
    CHECK_EQ(image.sections[0].address, 0x00020000);
    CHECK_EQ(image.entry, 0x00020000);
}

TEST_CASE("linker resolves a forward call within one object") {
    krc::linker::KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;
    krc::linker::KroSection text;
    text.name = ".text";
    text.type = krc::linker::KroSectionType::Text;
    text.flags = 0x1 | 0x4;
    text.alignment = 4;
    text.data = {0, 0, 0, 0, 0, 0, 0, 0};
    text.size = 8;
    object.sections.push_back(text);
    krc::linker::KroSymbol start;
    start.name = "_start";
    start.binding = krc::linker::KroSymbolBinding::Global;
    start.type = krc::linker::KroSymbolType::Function;
    start.section = 0;
    start.value = 0;
    object.symbols.push_back(start);
    krc::linker::KroSymbol exit;
    exit.name = "exit";
    exit.binding = krc::linker::KroSymbolBinding::Global;
    exit.type = krc::linker::KroSymbolType::Function;
    exit.section = 0;
    exit.value = 4;
    object.symbols.push_back(exit);
    krc::linker::KroRelocation relocation;
    relocation.section = 0;
    relocation.type = krc::linker::KroRelocationType::Abs32;
    relocation.width = 4;
    relocation.offset = 0;
    relocation.symbol = 1;
    object.relocations.push_back(relocation);

    std::vector<krc::linker::KroObject> objects{object};
    krc::linker::LinkOptions options;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    REQUIRE(image.sections[0].data.size() == 8);
    CHECK(image.sections[0].data[0] == 0x04);
    CHECK(image.sections[0].data[1] == 0x00);
    CHECK(image.sections[0].data[2] == 0x01);
    CHECK(image.sections[0].data[3] == 0x00);
}

TEST_CASE("a weak definition in two objects resolves to the first copy") {
    // The shape a header-defined type's typeinfo takes when two translation
    // units include it: each object publishes a weak `twin`, and the second
    // object relocates to the one it defines. Binding that object's own copy
    // would give the type two typeinfo addresses, so a throw and its catch in
    // different objects would never match (krc_run_cross_tu_kr232).
    using krc::linker::KroRelocation;
    using krc::linker::KroRelocationType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_text_object(
        {0xA0, 0xA1, 0xA2, 0xA3, 0xB0, 0xB1, 0xB2, 0xB3},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("twin", KroSymbolBinding::Weak, 0, 4)}));
    KroRelocation relocation;
    relocation.section = 0;
    relocation.type = KroRelocationType::Abs32;
    relocation.width = 4;
    relocation.offset = 0;
    relocation.symbol = 0;
    objects.push_back(make_text_object(
        {0, 0, 0, 0, 0xC0, 0xC1, 0xC2, 0xC3},
        {make_symbol("twin", KroSymbolBinding::Weak, 0, 4)}, {relocation}));

    krc::linker::LinkOptions options;
    options.base = 0x00010000;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    REQUIRE_EQ(image.sections.size(), 1);
    REQUIRE_EQ(image.sections[0].data.size(), 16);
    // Both `.text` inputs are present in order, so the second object's text
    // starts at +8 and its own `twin` would be at base + 12.
    CHECK_EQ(image.sections[0].data[0], 0xA0);
    CHECK_EQ(image.sections[0].data[4], 0xB0);
    CHECK_EQ(image.sections[0].data[12], 0xC0);
    // The relocation was patched to the first object's `twin`, base + 4.
    CHECK_EQ(image.sections[0].data[8], 0x04);
    CHECK_EQ(image.sections[0].data[9], 0x00);
    CHECK_EQ(image.sections[0].data[10], 0x01);
    CHECK_EQ(image.sections[0].data[11], 0x00);
}

TEST_CASE("duplicate strong definitions in two objects are rejected") {
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_text_object(
        {0, 0, 0, 0},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("dup", KroSymbolBinding::Global, 0, 0)}));
    objects.push_back(make_text_object(
        {0, 0, 0, 0}, {make_symbol("dup", KroSymbolBinding::Global, 0, 0)}));

    krc::linker::LinkOptions options;
    krc::linker::LinkedImage image;
    std::string error;
    CHECK_FALSE(krc::linker::link_objects(objects, options, image, error));
    CHECK(error.find("duplicate symbol 'dup'") != std::string::npos);
}

TEST_CASE("linker rejects undefined entry symbols") {
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_object({0, 0, 0, 0}, "main", false));

    krc::linker::LinkOptions options;
    krc::linker::LinkedImage image;
    std::string error;
    CHECK_FALSE(krc::linker::link_objects(objects, options, image, error));
    CHECK(error.find("entry symbol") != std::string::npos);
}

TEST_CASE("KR32 executable writer emits the native container") {
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_object({0x2A, 0x08, 0x20, 0x00}, "_start", false));
    krc::linker::LinkOptions options;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);

    std::vector<std::uint8_t> bytes;
    REQUIRE_MESSAGE(krc::linker::write_kr32_executable(image, bytes, error), error);
    REQUIRE(bytes.size() >= 64);
    CHECK(bytes[0] == 'K');
    CHECK(bytes[1] == '3');
    CHECK(bytes[2] == '2');
    CHECK(bytes[3] == 0);
    CHECK(bytes[4] == 1);
    CHECK(bytes[6] == 1);
    CHECK(bytes[24] == 0x00);
    CHECK(bytes[25] == 0x00);
    CHECK(bytes[26] == 0x01);
    CHECK(bytes[27] == 0x00);
}
TEST_CASE("linker patches data-section relocations") {
    // One object: four bytes of text defining the handler, then a data table
    // whose first word names it. The table is what a read-only vtable or
    // typeinfo object looks like to the linker.
    krc::linker::KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;

    krc::linker::KroSection text;
    text.name = ".text";
    text.type = krc::linker::KroSectionType::Text;
    text.flags = 0x1 | 0x4;
    text.alignment = 4;
    text.size = 4;
    text.data = {0x76, 0x00, 0x00, 0x00};
    object.sections.push_back(std::move(text));

    krc::linker::KroSection data;
    data.name = ".data";
    data.type = krc::linker::KroSectionType::Data;
    data.flags = 0x1 | 0x2;
    data.alignment = 4;
    data.size = 8;
    data.data = {0, 0, 0, 0, 0, 0, 0, 0};
    object.sections.push_back(std::move(data));

    krc::linker::KroSymbol handler;
    handler.name = "handler";
    handler.binding = krc::linker::KroSymbolBinding::Global;
    handler.type = krc::linker::KroSymbolType::Function;
    handler.section = 0;
    handler.value = 0;
    object.symbols.push_back(std::move(handler));

    krc::linker::KroRelocation relocation;
    relocation.section = 1;
    relocation.type = krc::linker::KroRelocationType::Abs32;
    relocation.width = 4;
    relocation.offset = 0;
    relocation.symbol = 0;
    object.relocations.push_back(relocation);

    std::vector<krc::linker::KroObject> objects;
    objects.push_back(std::move(object));
    krc::linker::LinkOptions options;
    options.base = 0x00010000;
    options.entry_symbol = "handler";
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);

    const krc::linker::LinkedSection* data_section = nullptr;
    for (const auto& section : image.sections) {
        if (section.name == ".data") {
            data_section = &section;
        }
    }
    REQUIRE(data_section != nullptr);
    REQUIRE(data_section->data.size() == 8);
    CHECK(data_section->data[0] == 0x00);
    CHECK(data_section->data[1] == 0x00);
    CHECK(data_section->data[2] == 0x01);
    CHECK(data_section->data[3] == 0x00);
    CHECK(data_section->data[4] == 0);
    CHECK(data_section->data[7] == 0);
}
TEST_CASE("a relocation overflow names the remedy only when one applies") {
    // The hint was added because a link failed with the overflow alone and left the
    // reader to find `--far-calls`; it then had no test, and the only thing that
    // proved it was an accidental sighting in a link. A PC-relative overflow now
    // also names the section, the target and the signed range it had to fit, so
    // the site and the exceeded range are readable together.
    const std::string branch =
        krc::linker::overflow_message(0x12345, 2, 7, true, ".text", "callee");
    CHECK(branch.find("--far-calls") != std::string::npos);
    CHECK(branch.find("width 2") != std::string::npos);
    CHECK(branch.find("offset 7") != std::string::npos);
    CHECK(branch.find("section '.text'") != std::string::npos);
    CHECK(branch.find("target 'callee'") != std::string::npos);
    CHECK(branch.find("-32768..32767") != std::string::npos);
    // A data relocation has no such option, so naming the flag there would be
    // advice that does not apply; its message keeps its previous shape.
    const std::string data =
        krc::linker::overflow_message(0x12345, 2, 7, false, ".data", "table");
    CHECK(data.find("--far-calls") == std::string::npos);
    CHECK(data == "link relocation overflows its width (value 0x12345, width 2, offset 7)");
}

TEST_CASE("a forward PC-relative rel16 call past 32767 is rejected, not truncated") {
    // `far` at 0x8003 is +32768 from the next instruction: the first value the
    // old unsigned width test accepted. Truncated to 16 bits it reads as -32768,
    // so the call jumped back to a garbage target instead of failing the link.
    auto object = make_pc_relative_object(
        0x8004, 0x8003,
        make_relocation(krc::linker::KroRelocationType::PcRel16, 2, 1, 1, -2));
    std::vector<krc::linker::KroObject> objects{std::move(object)};
    krc::linker::LinkOptions options;
    options.base = 0;
    krc::linker::LinkedImage image;
    std::string error;
    CHECK_FALSE(krc::linker::link_objects(objects, options, image, error));
    CHECK(error.find("link relocation overflows its width") != std::string::npos);
    CHECK(error.find("value 0x8000") != std::string::npos);
    CHECK(error.find("width 2") != std::string::npos);
    CHECK(error.find("offset 1") != std::string::npos);
    CHECK(error.find("section '.text'") != std::string::npos);
    CHECK(error.find("target 'far'") != std::string::npos);
    CHECK(error.find("-32768..32767") != std::string::npos);
    CHECK(error.find("--far-calls") != std::string::npos);
}

TEST_CASE("the positive limit of a PC-relative rel16 displacement still links") {
    // `far` at 0x8002 is +32767 from the next instruction, the last forward
    // displacement a signed 16-bit field holds.
    auto object = make_pc_relative_object(
        0x8004, 0x8002,
        make_relocation(krc::linker::KroRelocationType::PcRel16, 2, 1, 1, -2));
    std::vector<krc::linker::KroObject> objects{std::move(object)};
    krc::linker::LinkOptions options;
    options.base = 0;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    REQUIRE(image.sections.size() == 1);
    REQUIRE(image.sections[0].data.size() == 0x8004);
    CHECK(image.sections[0].data[1] == 0xFF);
    CHECK(image.sections[0].data[2] == 0x7F);
}

TEST_CASE("the negative limit of a PC-relative rel16 displacement still links") {
    // A call at 0x7FFD has its operand at 0x7FFE, so reaching `_start` at 0 is
    // -32768 from the next instruction, the low end of the signed range.
    auto object = make_pc_relative_object(
        0x8000, 0x0,
        make_relocation(krc::linker::KroRelocationType::PcRel16, 2, 0x7FFE, 0, -2));
    std::vector<krc::linker::KroObject> objects{std::move(object)};
    krc::linker::LinkOptions options;
    options.base = 0;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    REQUIRE(image.sections.size() == 1);
    REQUIRE(image.sections[0].data.size() == 0x8000);
    CHECK(image.sections[0].data[0x7FFE] == 0x00);
    CHECK(image.sections[0].data[0x7FFF] == 0x80);
}

TEST_CASE("a backward PC-relative rel16 call past the signed range is rejected") {
    // The operand sits at 0x7FFF, so the displacement is -32769 from the next
    // instruction and no longer fits a signed 16-bit field.
    auto object = make_pc_relative_object(
        0x8001, 0x0,
        make_relocation(krc::linker::KroRelocationType::PcRel16, 2, 0x7FFF, 0, -2));
    std::vector<krc::linker::KroObject> objects{std::move(object)};
    krc::linker::LinkOptions options;
    options.base = 0;
    krc::linker::LinkedImage image;
    std::string error;
    CHECK_FALSE(krc::linker::link_objects(objects, options, image, error));
    CHECK(error.find("value 0xFFFFFFFFFFFF7FFF") != std::string::npos);
    CHECK(error.find("width 2") != std::string::npos);
    CHECK(error.find("target '_start'") != std::string::npos);
    CHECK(error.find("-32768..32767") != std::string::npos);
}

TEST_CASE("the signed range applies to PC-relative rel8 as well") {
    // +127 from the next instruction still fits a signed byte; +128 is the
    // positive value the old unsigned check accepted and wrapped to -128.
    auto accepted = make_pc_relative_object(
        0x83, 0x82,
        make_relocation(krc::linker::KroRelocationType::PcRel8, 1, 1, 1, -2));
    std::vector<krc::linker::KroObject> accepted_objects{std::move(accepted)};
    krc::linker::LinkOptions options;
    options.base = 0;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(accepted_objects, options, image, error),
                    error);
    REQUIRE(image.sections.size() == 1);
    CHECK(image.sections[0].data[1] == 0x7F);

    auto rejected = make_pc_relative_object(
        0x84, 0x83,
        make_relocation(krc::linker::KroRelocationType::PcRel8, 1, 1, 1, -2));
    std::vector<krc::linker::KroObject> rejected_objects{std::move(rejected)};
    krc::linker::LinkedImage rejected_image;
    error.clear();
    CHECK_FALSE(krc::linker::link_objects(rejected_objects, options, rejected_image, error));
    CHECK(error.find("value 0x80") != std::string::npos);
    CHECK(error.find("width 1") != std::string::npos);
    CHECK(error.find("-128..127") != std::string::npos);
}

TEST_CASE("absolute rel16 keeps its full unsigned range") {
    // The PC-relative signed check must not narrow an absolute 16-bit field:
    // 0xFFFF is a valid address in a 64 KiB image, while 0x10000 overflows.
    const auto link_data_address = [](std::uint64_t address,
                                      std::vector<std::uint8_t>& text_bytes,
                                      std::string& error) -> bool {
        krc::linker::KroSection text;
        text.name = ".text";
        text.type = krc::linker::KroSectionType::Text;
        text.flags = 0x1 | 0x4;
        text.alignment = 4;
        text.size = 4;
        text.data = {0, 0, 0, 0};
        krc::linker::KroSection data;
        data.name = ".data";
        data.type = krc::linker::KroSectionType::Data;
        data.flags = 0x1 | 0x2;
        data.alignment = 1;
        data.size = 1;
        data.data = {0};

        krc::linker::KroObject object;
        object.target_id = 1;
        object.pointer_width = 32;
        object.abi_version = 1;
        object.sections.push_back(std::move(text));
        object.sections.push_back(std::move(data));
        object.symbols.push_back(
            make_symbol("_start", krc::linker::KroSymbolBinding::Global, 0, 0));
        object.symbols.push_back(
            make_symbol("far", krc::linker::KroSymbolBinding::Global, 1, 0));
        krc::linker::KroRelocation relocation;
        relocation.section = 0;
        relocation.type = krc::linker::KroRelocationType::Abs16;
        relocation.width = 2;
        relocation.offset = 0;
        relocation.symbol = 1;
        object.relocations.push_back(relocation);

        std::vector<krc::linker::KroObject> objects{std::move(object)};
        krc::linker::LinkOptions options;
        options.base = 0;
        options.section_addresses[".data"] = address;
        krc::linker::LinkedImage image;
        if (!krc::linker::link_objects(objects, options, image, error)) {
            return false;
        }
        text_bytes = image.sections[0].data;
        return true;
    };

    std::vector<std::uint8_t> bytes;
    std::string error;
    REQUIRE_MESSAGE(link_data_address(0xFFFF, bytes, error), error);
    REQUIRE(bytes.size() == 4);
    CHECK(bytes[0] == 0xFF);
    CHECK(bytes[1] == 0xFF);

    CHECK_FALSE(link_data_address(0x10000, bytes, error));
    CHECK(error.find("value 0x10000") != std::string::npos);
    CHECK(error.find("width 2") != std::string::npos);
    CHECK(error.find("--far-calls") == std::string::npos);
}
