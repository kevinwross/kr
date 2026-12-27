#include <cstdint>
#include <limits>
#include <ostream>
#include <string>
#include <string_view>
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

krc::linker::KroSection make_section(std::string name, krc::linker::KroSectionType type,
                                     std::uint16_t flags, std::uint64_t alignment,
                                     std::vector<std::uint8_t> data) {
    krc::linker::KroSection section;
    section.name = std::move(name);
    section.type = type;
    section.flags = flags;
    section.alignment = alignment;
    section.size = data.size();
    section.data = std::move(data);
    return section;
}

krc::linker::KroRelocation make_relocation_in(std::uint32_t section,
                                              krc::linker::KroRelocationType type,
                                              std::uint8_t width, std::uint64_t offset,
                                              std::uint32_t symbol,
                                              std::int64_t addend = 0) {
    krc::linker::KroRelocation relocation;
    relocation.section = section;
    relocation.type = type;
    relocation.width = width;
    relocation.offset = offset;
    relocation.symbol = symbol;
    relocation.addend = static_cast<std::uint64_t>(addend);
    return relocation;
}

krc::linker::KroObject make_gc_object(std::uint32_t target_id,
                                      std::uint8_t pointer_width,
                                      std::vector<krc::linker::KroSection> sections,
                                      std::vector<krc::linker::KroSymbol> symbols = {},
                                      std::vector<krc::linker::KroRelocation> relocations = {}) {
    krc::linker::KroObject object;
    object.target_id = target_id;
    object.pointer_width = pointer_width;
    object.abi_version = 1;
    object.sections = std::move(sections);
    object.symbols = std::move(symbols);
    object.relocations = std::move(relocations);
    return object;
}

// A KR216 `.cpp_except` record with one protected region: the magic, the
// function start and end, the frame size, the region count and three region
// words. Every address word is a relocation patched by the linker, so the data
// holds placeholders.
std::vector<std::uint8_t> kr216_descriptor() {
    return {0x16, 0xE2, 0, 0, 0, 0, 0, 0, 0x01, 0x00, 0, 0, 0, 0, 0, 0};
}

const krc::linker::LinkedSection* find_linked_section(
    const krc::linker::LinkedImage& image, std::string_view name) {
    for (const auto& section : image.sections) {
        if (section.name == name) {
            return &section;
        }
    }
    return nullptr;
}

bool has_linked_symbol(const krc::linker::LinkedImage& image, std::string_view name) {
    for (const auto& symbol : image.symbols) {
        if (symbol.name == name) {
            return true;
        }
    }
    return false;
}

std::uint64_t linked_symbol_value(const krc::linker::LinkedImage& image,
                                  std::string_view name) {
    for (const auto& symbol : image.symbols) {
        if (symbol.name == name) {
            return symbol.value;
        }
    }
    return 0;
}

std::uint32_t read_little_endian(const std::vector<std::uint8_t>& data,
                                 std::size_t offset, std::size_t width) {
    std::uint32_t value = 0;
    for (std::size_t index = 0; index < width; ++index) {
        value |= static_cast<std::uint32_t>(data[offset + index]) << (index * 8);
    }
    return value;
}

// One `.text` object with `_start` and a `.debug_info` bridge holding `record`.
// The bridge is not validated by read_object, so a hostile or corrupt producer can
// put any text here; the linker must diagnose it rather than throw.
krc::linker::KroObject make_debug_info_object(const std::string& record) {
    using namespace krc::linker;
    KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;
    object.sections.push_back(
        make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0}));
    std::vector<std::uint8_t> debug(record.begin(), record.end());
    debug.push_back(0);
    object.sections.push_back(
        make_section(".debug_info", KroSectionType::Debug, 0, 1, debug));
    object.symbols.push_back(make_symbol("_start", KroSymbolBinding::Global, 0, 0));
    return object;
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

TEST_CASE("GC resolves a global reference, not an earlier object's local label") {
    // eh.kro defines a local `__krc_eh_terminate` and libc.kro the global of
    // the same name; a program's cleanup pad references the global. When the
    // name map included local labels, the earlier local won, libc's section was
    // collected, and layout reported `undefined symbol '__krc_eh_terminate'`.
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        4, 16,
        {make_section(".text._start", KroSectionType::Text, 0x1 | 0x4, 2, {0, 0}),
         make_section(".text.eh", KroSectionType::Text, 0x1 | 0x4, 2, {0xEE, 0xEE})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("__krc_eh_terminate", KroSymbolBinding::Local, 1, 0),
         make_symbol("__krc_eh_terminate", KroSymbolBinding::Global, 0xFFFFFFFFu, 0)},
        {make_relocation_in(0, KroRelocationType::Abs16, 2, 0, 2)}));
    objects.push_back(make_gc_object(
        4, 16,
        {make_section(".text.__krc_eh_terminate", KroSectionType::Text, 0x1 | 0x4, 2,
                      {0x11, 0x22, 0x33, 0x44})},
        {make_symbol("__krc_eh_terminate", KroSymbolBinding::Global, 0, 0)}));

    krc::linker::LinkOptions options;
    options.base = 0x200;
    options.gc_sections = true;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    const auto* global = find_linked_section(image, ".text.__krc_eh_terminate");
    REQUIRE(global != nullptr);
    CHECK(global->data == std::vector<std::uint8_t>{0x11, 0x22, 0x33, 0x44});
    CHECK(find_linked_section(image, ".text.eh") == nullptr);
    const auto* start = find_linked_section(image, ".text._start");
    REQUIRE(start != nullptr);
    CHECK(read_little_endian(start->data, 0, 2) == global->address);
    CHECK(linked_symbol_value(image, "__krc_eh_terminate") == global->address);
}

TEST_CASE("GC resolves a local reference inside its own object") {
    // A relocation whose symbol is local binds the object's own copy even when
    // an earlier object defines a global of the same name.
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        4, 16,
        {make_section(".text.helper_global", KroSectionType::Text, 0x1 | 0x4, 2,
                      {0xAA, 0xBB, 0xCC, 0xDD})},
        {make_symbol("helper", KroSymbolBinding::Global, 0, 0)}));
    objects.push_back(make_gc_object(
        4, 16,
        {make_section(".text.helper_local", KroSectionType::Text, 0x1 | 0x4, 2,
                      {0x10, 0x20, 0x30, 0x40}),
         make_section(".text._start", KroSectionType::Text, 0x1 | 0x4, 2, {0, 0})},
        {make_symbol("helper", KroSymbolBinding::Local, 0, 0),
         make_symbol("_start", KroSymbolBinding::Global, 1, 0)},
        {make_relocation_in(1, KroRelocationType::Abs16, 2, 0, 0)}));

    krc::linker::LinkOptions options;
    options.base = 0x200;
    options.gc_sections = true;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    const auto* local = find_linked_section(image, ".text.helper_local");
    REQUIRE(local != nullptr);
    CHECK(local->data == std::vector<std::uint8_t>{0x10, 0x20, 0x30, 0x40});
    CHECK(find_linked_section(image, ".text.helper_global") == nullptr);
    const auto* start = find_linked_section(image, ".text._start");
    REQUIRE(start != nullptr);
    CHECK(read_little_endian(start->data, 0, 2) == local->address);
    CHECK(linked_symbol_value(image, "helper") == local->address);
}

TEST_CASE("GC prefers a strong definition over an earlier weak default") {
    // The KR32 startup's weak `__krc_run_atexit`, `eh.s`'s weak
    // `__krc_eh_terminate` and KR232's weak `fileio_full.s` unwinder stubs are
    // defaults; a strong definition later in the link is the canonical target.
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text.weak_atexit", KroSectionType::Text, 0x1 | 0x4, 4, {0xE1}),
         make_section(".text.weak_unwind", KroSectionType::Text, 0x1 | 0x4, 4, {0xE2}),
         make_section(".text.weak_terminate", KroSectionType::Text, 0x1 | 0x4, 4,
                      {0xE3})},
        {make_symbol("__krc_run_atexit", KroSymbolBinding::Weak, 0, 0),
         make_symbol("_Unwind_Resume", KroSymbolBinding::Weak, 1, 0),
         make_symbol("__krc_eh_terminate", KroSymbolBinding::Weak, 2, 0)}));
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text.strong_atexit", KroSectionType::Text, 0x1 | 0x4, 4, {0x51}),
         make_section(".text.strong_unwind", KroSectionType::Text, 0x1 | 0x4, 4, {0x52}),
         make_section(".text.strong_terminate", KroSectionType::Text, 0x1 | 0x4, 4,
                      {0x53})},
        {make_symbol("__krc_run_atexit", KroSymbolBinding::Global, 0, 0),
         make_symbol("_Unwind_Resume", KroSymbolBinding::Global, 1, 0),
         make_symbol("__krc_eh_terminate", KroSymbolBinding::Global, 2, 0)}));
    objects.push_back(make_gc_object(
        1, 32, {make_section(".text._start", KroSectionType::Text, 0x1 | 0x4, 4,
                             {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("__krc_run_atexit", KroSymbolBinding::Global, 0xFFFFFFFFu, 0),
         make_symbol("_Unwind_Resume", KroSymbolBinding::Global, 0xFFFFFFFFu, 0),
         make_symbol("__krc_eh_terminate", KroSymbolBinding::Global, 0xFFFFFFFFu, 0)},
        {make_relocation_in(0, KroRelocationType::Abs32, 4, 0, 1),
         make_relocation_in(0, KroRelocationType::Abs32, 4, 4, 2),
         make_relocation_in(0, KroRelocationType::Abs32, 4, 8, 3)}));

    krc::linker::LinkOptions options;
    options.base = 0x10000;
    options.gc_sections = true;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    const auto* atexit = find_linked_section(image, ".text.strong_atexit");
    const auto* unwind = find_linked_section(image, ".text.strong_unwind");
    const auto* terminate = find_linked_section(image, ".text.strong_terminate");
    REQUIRE(atexit != nullptr);
    REQUIRE(unwind != nullptr);
    REQUIRE(terminate != nullptr);
    CHECK(find_linked_section(image, ".text.weak_atexit") == nullptr);
    CHECK(find_linked_section(image, ".text.weak_unwind") == nullptr);
    CHECK(find_linked_section(image, ".text.weak_terminate") == nullptr);
    const auto* start = find_linked_section(image, ".text._start");
    REQUIRE(start != nullptr);
    CHECK(read_little_endian(start->data, 0, 4) == atexit->address);
    CHECK(read_little_endian(start->data, 4, 4) == unwind->address);
    CHECK(read_little_endian(start->data, 8, 4) == terminate->address);
    CHECK(linked_symbol_value(image, "__krc_run_atexit") == atexit->address);
    CHECK(linked_symbol_value(image, "_Unwind_Resume") == unwind->address);
    CHECK(linked_symbol_value(image, "__krc_eh_terminate") == terminate->address);
}

TEST_CASE("GC takes the first of two weak definitions") {
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text.first_weak", KroSectionType::Text, 0x1 | 0x4, 4, {0xF1})},
        {make_symbol("first_weak", KroSymbolBinding::Weak, 0, 0)}));
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text.second_weak", KroSectionType::Text, 0x1 | 0x4, 4, {0xF2})},
        {make_symbol("first_weak", KroSymbolBinding::Weak, 0, 0)}));
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text._start", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0, 0, 0})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("first_weak", KroSymbolBinding::Global, 0xFFFFFFFFu, 0)},
        {make_relocation_in(0, KroRelocationType::Abs32, 4, 0, 1)}));

    krc::linker::LinkOptions options;
    options.base = 0x10000;
    options.gc_sections = true;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    const auto* first = find_linked_section(image, ".text.first_weak");
    REQUIRE(first != nullptr);
    CHECK(find_linked_section(image, ".text.second_weak") == nullptr);
    const auto* start = find_linked_section(image, ".text._start");
    REQUIRE(start != nullptr);
    CHECK(read_little_endian(start->data, 0, 4) == first->address);
    CHECK(linked_symbol_value(image, "first_weak") == first->address);
}

TEST_CASE("GC prunes exception descriptors for collected KR216 functions") {
    // Two functions have descriptors; only `used` is called. Keeping the
    // descriptor for the collected `unused` function made its relocation fail
    // (`_op_add` on cpp_string), and dropping it keeps the table contiguous.
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<std::uint8_t> except_data = kr216_descriptor();
    const auto used_record = kr216_descriptor();
    except_data.insert(except_data.end(), used_record.begin(), used_record.end());
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        4, 16,
        {make_section(".text._start", KroSectionType::Text, 0x1 | 0x4, 2, {0, 0}),
         make_section(".text.unused", KroSectionType::Text, 0x1 | 0x4, 2,
                      {0xDE, 0xAD, 0xBE, 0xEF, 0, 0}),
         make_section(".text.used", KroSectionType::Text, 0x1 | 0x4, 2,
                      {0x11, 0x22, 0x33, 0x44, 0, 0}),
         make_section(".cpp_except", KroSectionType::Other, 0x1 | 0x2, 2,
                      std::move(except_data))},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("unused", KroSymbolBinding::Global, 1, 0),
         make_symbol("ret_unused", KroSymbolBinding::Local, 1, 4),
         make_symbol("used", KroSymbolBinding::Global, 2, 0),
         make_symbol("ret_used", KroSymbolBinding::Local, 2, 4)},
        {make_relocation_in(0, KroRelocationType::Abs16, 2, 0, 3),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 2, 1),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 4, 2),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 10, 1),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 12, 2),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 14, 2),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 18, 3),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 20, 4),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 26, 3),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 28, 4),
         make_relocation_in(3, KroRelocationType::Abs16, 2, 30, 4)}));

    krc::linker::LinkOptions options;
    options.base = 0x200;
    options.gc_sections = true;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    CHECK(find_linked_section(image, ".text.unused") == nullptr);
    CHECK_FALSE(has_linked_symbol(image, "unused"));
    CHECK_FALSE(has_linked_symbol(image, "ret_unused"));
    const auto* used = find_linked_section(image, ".text.used");
    const auto* except = find_linked_section(image, ".cpp_except");
    REQUIRE(used != nullptr);
    REQUIRE(except != nullptr);
    REQUIRE_EQ(except->data.size(), 16);
    CHECK_EQ(read_little_endian(except->data, 0, 2), 0xE216);
    CHECK_EQ(read_little_endian(except->data, 2, 2), used->address);
    CHECK_EQ(read_little_endian(except->data, 4, 2),
             linked_symbol_value(image, "ret_used"));
    CHECK_EQ(read_little_endian(except->data, 8, 2), 1);
    CHECK_EQ(read_little_endian(except->data, 10, 2), used->address);
    CHECK_EQ(read_little_endian(except->data, 12, 2),
             linked_symbol_value(image, "ret_used"));
    CHECK_EQ(read_little_endian(except->data, 14, 2),
             linked_symbol_value(image, "ret_used"));
    CHECK_EQ(linked_symbol_value(image, "__krc_eh_start"), except->address);
    CHECK_EQ(linked_symbol_value(image, "__krc_eh_end"), except->address + 16);
}

TEST_CASE("GC prunes an object-wide exception table when its text is collected") {
    // On a target with one `.text` per object, an object can survive through
    // `.data` alone. Its `.cpp_except` then describes functions whose text was
    // collected, so every record is pruned rather than left dangling.
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    const auto check = [](std::uint32_t target_id, std::uint8_t pointer_width,
                          std::uint64_t base, std::vector<std::uint8_t> descriptor,
                          std::size_t function_offset,
                          std::size_t end_offset) -> bool {
        std::vector<krc::linker::KroObject> objects;
        objects.push_back(make_gc_object(
            target_id, pointer_width,
            {make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4,
                          {0xAA, 0xBB, 0xCC, 0xDD, 0, 0, 0, 0}),
             make_section(".data", KroSectionType::Data, 0x1 | 0x2, 4, {0, 0, 0, 0}),
             make_section(".cpp_except", KroSectionType::Other, 0x1 | 0x2, 4,
                          std::move(descriptor))},
            {make_symbol("handler", KroSymbolBinding::Global, 0, 0),
             make_symbol("handler_end", KroSymbolBinding::Local, 0, 8),
             make_symbol("table", KroSymbolBinding::Global, 1, 0)},
            {make_relocation_in(2, KroRelocationType::Abs32, 4, function_offset, 0),
             make_relocation_in(2, KroRelocationType::Abs32, 4, end_offset, 1)}));
        objects.push_back(make_gc_object(
            target_id, pointer_width,
            {make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0, 0, 0})},
            {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
             make_symbol("table", KroSymbolBinding::Global, 0xFFFFFFFFu, 0)},
            {make_relocation_in(0, KroRelocationType::Abs32, 4, 0, 1)}));
        krc::linker::LinkOptions options;
        options.base = base;
        options.gc_sections = true;
        krc::linker::LinkedImage image;
        std::string error;
        if (!krc::linker::link_objects(objects, options, image, error)) {
            return false;
        }
        const auto* except = find_linked_section(image, ".cpp_except");
        if (except != nullptr && except->size != 0) {
            return false;
        }
        if (has_linked_symbol(image, "handler") ||
            has_linked_symbol(image, "handler_end")) {
            return false;
        }
        return find_linked_section(image, ".data") != nullptr &&
               find_linked_section(image, ".text") != nullptr &&
               find_linked_section(image, ".text")->data.size() == 4;
    };

    std::vector<std::uint8_t> kr32 = {0x4B, 0x52, 0x45, 0x48, 0, 0, 0, 0, 0, 0,
                                      0,    0,    0,    0,    0, 0, 0, 0, 0, 0};
    CHECK_MESSAGE(check(1, 32, 0x10000, kr32, 4, 8), "KR32 descriptor pruning");
    std::vector<std::uint8_t> kr232 = {0x33, 0x32, 0x45, 0x48, 0, 0, 0, 0,
                                       0,    0,    0,    0,    0, 0, 0, 0};
    CHECK_MESSAGE(check(5, 32, 0x200, kr232, 4, 8), "KR232 descriptor pruning");
}

TEST_CASE("GC roots init_array and fini_array entries and their targets") {
    // Startup reaches the arrays only through synthetic bounds, so no object
    // relocation points at them. Rooting them keeps each constructor and
    // destructor and patches the entry.
    using krc::linker::KroRelocationType;
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        4, 16,
        {make_section(".text._start", KroSectionType::Text, 0x1 | 0x4, 2, {0, 0}),
         make_section(".text.ctor", KroSectionType::Text, 0x1 | 0x4, 2, {0xF0, 0x00}),
         make_section(".text.dtor", KroSectionType::Text, 0x1 | 0x4, 2, {0xD0, 0x00}),
         make_section(".init_array", KroSectionType::InitArray, 0x1 | 0x2, 2, {0, 0}),
         make_section(".fini_array", KroSectionType::FiniArray, 0x1 | 0x2, 2, {0, 0})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("ctor", KroSymbolBinding::Global, 1, 0),
         make_symbol("dtor", KroSymbolBinding::Global, 2, 0)},
        {make_relocation_in(3, KroRelocationType::Abs16, 2, 0, 1),
         make_relocation_in(4, KroRelocationType::Abs16, 2, 0, 2)}));

    krc::linker::LinkOptions options;
    options.base = 0x200;
    options.gc_sections = true;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    const auto* init = find_linked_section(image, ".init_array");
    const auto* fini = find_linked_section(image, ".fini_array");
    const auto* ctor = find_linked_section(image, ".text.ctor");
    const auto* dtor = find_linked_section(image, ".text.dtor");
    REQUIRE(init != nullptr);
    REQUIRE(fini != nullptr);
    REQUIRE(ctor != nullptr);
    REQUIRE(dtor != nullptr);
    REQUIRE_EQ(init->data.size(), 2);
    REQUIRE_EQ(fini->data.size(), 2);
    CHECK_EQ(read_little_endian(init->data, 0, 2), ctor->address);
    CHECK_EQ(read_little_endian(fini->data, 0, 2), dtor->address);
    CHECK_EQ(linked_symbol_value(image, "__init_array_start"), init->address);
    CHECK_EQ(linked_symbol_value(image, "__init_array_end"), init->address + 2);
    CHECK_EQ(linked_symbol_value(image, "__fini_array_start"), fini->address);
    CHECK_EQ(linked_symbol_value(image, "__fini_array_end"), fini->address + 2);
    CHECK_EQ(linked_symbol_value(image, "ctor"), ctor->address);
    CHECK_EQ(linked_symbol_value(image, "dtor"), dtor->address);
}

TEST_CASE("GC keeps debug records only from the objects it retains") {
    using krc::linker::KroSectionType;
    using krc::linker::KroSymbolBinding;
    std::vector<krc::linker::KroObject> objects;
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0, 0, 0}),
         make_section(".debug_info", KroSectionType::Debug, 0, 1,
                      {'S', ' ', '1', ' ', 'k', 'e', 'e', 'p', '.', 'c', 0})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0)}));
    objects.push_back(make_gc_object(
        1, 32,
        {make_section(".text.unused", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0, 0, 0}),
         make_section(".debug_info", KroSectionType::Debug, 0, 1,
                      {'S', ' ', '1', ' ', 'd', 'r', 'o', 'p', '.', 'c', 0})},
        {make_symbol("unused", KroSymbolBinding::Global, 0, 0)}));

    krc::linker::LinkOptions options;
    options.base = 0x10000;
    krc::linker::LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, image, error), error);
    const auto* full = find_linked_section(image, ".debug_info");
    REQUIRE(full != nullptr);
    const std::string all(full->data.begin(), full->data.end());
    CHECK(all.find("keep.c") != std::string::npos);
    CHECK(all.find("drop.c") != std::string::npos);

    options.gc_sections = true;
    krc::linker::LinkedImage collected;
    error.clear();
    REQUIRE_MESSAGE(krc::linker::link_objects(objects, options, collected, error), error);
    const auto* kept = find_linked_section(collected, ".debug_info");
    REQUIRE(kept != nullptr);
    const std::string retained(kept->data.begin(), kept->data.end());
    CHECK(retained.find("keep.c") != std::string::npos);
    CHECK(retained.find("drop.c") == std::string::npos);
    CHECK(find_linked_section(collected, ".text.unused") == nullptr);
}

TEST_CASE("malformed .debug_info source ids are diagnosed, not thrown") {
    using krc::linker::KroSectionType;
    using krc::linker::LinkedImage;
    using krc::linker::LinkOptions;

    // L3/M-30: "S abc def" used to reach std::stoul inside the merge pass and abort
    // the linker via std::terminate. The error names the object and the record.
    {
        const std::vector<krc::linker::KroObject> objects{
            make_debug_info_object("S abc def")};
        LinkOptions options;
        options.base = 0x10000;
        options.object_names = {"bad.o"};
        LinkedImage image;
        std::string error;
        CHECK_FALSE(krc::linker::link_objects(objects, options, image, error));
        CHECK(error.find("bad.o") != std::string::npos);
        CHECK(error.find("S abc def") != std::string::npos);
        CHECK(error.find("source id") != std::string::npos);
    }
    // The same guard covers the line record's source id. Without a supplied object
    // name the index still identifies which input carried the bad record.
    {
        const std::vector<krc::linker::KroObject> objects{
            make_debug_info_object("L .Lx abc 4")};
        LinkOptions options;
        options.base = 0x10000;
        LinkedImage image;
        std::string error;
        CHECK_FALSE(krc::linker::link_objects(objects, options, image, error));
        CHECK(error.find("object 0") != std::string::npos);
        CHECK(error.find("L .Lx abc 4") != std::string::npos);
    }
    // attach_kdbg can be called directly on a linked model (its rewrite pass had a
    // third std::stoul on the same unvalidated S record).
    {
        LinkedImage image;
        image.target_id = 1;
        image.base = 0x1000;
        image.entry = 0x1000;
        krc::linker::LinkedSection text;
        text.name = ".text";
        text.type = KroSectionType::Text;
        text.flags = 0x1 | 0x4;
        text.address = 0x1000;
        text.alignment = 4;
        text.data = {0, 0};
        text.size = 2;
        image.sections.push_back(text);
        krc::linker::LinkedSection debug;
        debug.name = ".debug_info";
        debug.type = KroSectionType::Debug;
        debug.flags = 0;
        debug.address = 0;
        debug.alignment = 1;
        debug.data = {'S', ' ', 'a', 'b', 'c', ' ', 'd', 'e', 'f', 0};
        debug.size = debug.data.size();
        image.sections.push_back(debug);
        std::string error;
        CHECK_FALSE(krc::linker::attach_kdbg(image, error));
        CHECK(error.find("S abc def") != std::string::npos);
        CHECK(error.find("source id") != std::string::npos);
    }
}

TEST_CASE("a section placed below the image base is refused at layout time") {
    using namespace krc::linker;
    // L2: a --layout placement below --base used to reach flatten(), where
    // `address - base` wrapped and the copy wrote past the flat image.
    std::vector<KroObject> objects{make_gc_object(
        1, 32,
        {make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0}),
         make_section(".data", KroSectionType::Data, 0x1 | 0x2, 4, {1, 2, 3, 4})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0)})};

    LinkOptions options;
    options.base = 0x1000;
    options.section_addresses[".data"] = 0x0;
    LinkedImage image;
    std::string error;
    CHECK_FALSE(link_objects(objects, options, image, error));
    CHECK(error.find(".data") != std::string::npos);
    CHECK(error.find("below the image base") != std::string::npos);

    // The same placement at or above the base still links and lands there.
    options.section_addresses[".data"] = 0x1100;
    error.clear();
    REQUIRE_MESSAGE(link_objects(objects, options, image, error), error);
    const auto* data = find_linked_section(image, ".data");
    REQUIRE(data != nullptr);
    CHECK(data->address == 0x1100);

    // A section whose extent wraps the 64-bit address space is refused too.
    KroObject huge = make_gc_object(
        1, 32, {make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0})},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0)});
    KroSection bss = make_section(".bss", KroSectionType::Bss, 0x1 | 0x2, 4, {});
    bss.size = std::numeric_limits<std::uint64_t>::max();
    huge.sections.push_back(bss);
    const std::vector<KroObject> wrapped{huge};
    LinkOptions wrap_options;
    wrap_options.base = 0x1000;
    LinkedImage wrap_image;
    error.clear();
    CHECK_FALSE(link_objects(wrapped, wrap_options, wrap_image, error));
    CHECK(error.find("wraps") != std::string::npos);
}

TEST_CASE("a relocation offset outside its source section is refused") {
    using namespace krc::linker;
    // M-31: two objects each contribute eight bytes of .text. The first object's
    // relocation at offset 8 (width 4) lies past its own contribution; the older
    // check only compared against the merged 16-byte section, so it patched the
    // second object's bytes instead.
    std::vector<std::uint8_t> first_text(8, 0xAA);
    std::vector<std::uint8_t> second_text(8, 0xBB);
    std::vector<KroObject> objects{
        make_text_object(std::move(first_text),
                         {make_symbol("_start", KroSymbolBinding::Global, 0, 0)},
                         {make_relocation(KroRelocationType::Abs32, 4, 8, 0, 0)}),
        make_text_object(std::move(second_text),
                         {make_symbol("other", KroSymbolBinding::Global, 0, 0)})};
    LinkOptions options;
    options.base = 0x10000;
    LinkedImage image;
    std::string error;
    CHECK_FALSE(link_objects(objects, options, image, error));
    CHECK(error.find("outside source section") != std::string::npos);
    CHECK(error.find(".text") != std::string::npos);

    // A wrapping offset must be refused before it reaches `offsets + offset` and
    // write_value's own merged-section check.
    std::vector<std::uint8_t> wrap_text(8, 0xCC);
    std::vector<KroObject> wrapping{make_text_object(
        std::move(wrap_text), {make_symbol("_start", KroSymbolBinding::Global, 0, 0)},
        {make_relocation(KroRelocationType::Abs32, 4,
                         std::numeric_limits<std::uint64_t>::max() - 1, 0, 0)})};
    LinkedImage wrap_image;
    error.clear();
    CHECK_FALSE(link_objects(wrapping, options, wrap_image, error));
    CHECK(error.find("outside source section") != std::string::npos);

    // A relocation ending exactly at the source section's end remains valid.
    std::vector<std::uint8_t> edge_text(8, 0);
    std::vector<KroObject> edge{make_text_object(
        std::move(edge_text), {make_symbol("_start", KroSymbolBinding::Global, 0, 0)},
        {make_relocation(KroRelocationType::Abs32, 4, 4, 0, 0)})};
    LinkedImage edge_image;
    error.clear();
    REQUIRE_MESSAGE(link_objects(edge, options, edge_image, error), error);
    const auto* text = find_linked_section(edge_image, ".text");
    REQUIRE(text != nullptr);
    CHECK(read_little_endian(text->data, 4, 4) == 0x10000u);
}

TEST_CASE("KR32 executable writer validates placement and truncations") {
    using namespace krc::linker;
    const auto valid_kr32 = []() {
        LinkedImage image;
        image.target_id = 1;
        image.base = 0x10000;
        image.entry = 0x10000;
        LinkedSection text;
        text.name = ".text";
        text.type = KroSectionType::Text;
        text.flags = 0x1 | 0x4;
        text.address = 0x10000;
        text.alignment = 4;
        text.data = {0, 0, 0, 0};
        text.size = text.data.size();
        image.sections.push_back(std::move(text));
        return image;
    };
    const auto add = [](LinkedImage& image, const std::string& name, KroSectionType type,
                        std::uint16_t flags, std::uint64_t address,
                        std::vector<std::uint8_t> data, std::uint64_t size) {
        LinkedSection section;
        section.name = name;
        section.type = type;
        section.flags = flags;
        section.address = address;
        section.alignment = 4;
        section.data = std::move(data);
        section.size = size;
        image.sections.push_back(std::move(section));
    };
    std::vector<std::uint8_t> bytes;
    std::string error;

    // Valid baseline: an unallocated .kdbg at address 0 is allowed and written.
    {
        auto image = valid_kr32();
        add(image, ".kdbg", KroSectionType::Debug, 0x8, 0, {0xAA, 0xBB}, 2);
        error.clear();
        REQUIRE_MESSAGE(write_kr32_executable(image, bytes, error), error);
        CHECK(bytes[0] == 'K');
    }

    // Overlapping allocated sections used to be written without a diagnostic.
    {
        auto image = valid_kr32();
        add(image, ".data", KroSectionType::Data, 0x1 | 0x2, 0x10002, {1, 2, 3, 4}, 4);
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("overlap") != std::string::npos);
        CHECK(error.find(".text") != std::string::npos);
        CHECK(error.find(".data") != std::string::npos);
    }
    // A section below the image base is not inside the load image.
    {
        auto image = valid_kr32();
        add(image, ".data", KroSectionType::Data, 0x1 | 0x2, 0x800, {1, 2, 3, 4}, 4);
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("address range") != std::string::npos);
    }
    // A wrapping end must be refused rather than pass a u32 sum.
    {
        auto image = valid_kr32();
        add(image, ".bss", KroSectionType::Bss, 0x1 | 0x2, 0xFFFFFFF0ull, {}, 0x20);
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("address range") != std::string::npos);
    }
    // The entry must sit in an executable section (the .kdbg-only image used to
    // be accepted with an entry outside text).
    {
        auto image = valid_kr32();
        image.entry = 0x20000;
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("entry") != std::string::npos);
    }
    // u64 -> u32 truncations on a BSS extent, alignment and symbol fields.
    {
        auto image = valid_kr32();
        add(image, ".bss", KroSectionType::Bss, 0x1 | 0x2, 0x20000, {}, 0x1'0000'0000ull);
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("size exceeds 32 bits") != std::string::npos);
    }
    {
        auto image = valid_kr32();
        image.sections[0].alignment = 0x1'0000'0000ull;
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("alignment exceeds 32 bits") != std::string::npos);
    }
    {
        auto image = valid_kr32();
        image.symbols.push_back({"huge", 0x10000, 0x1'0000'0000ull, 0,
                                 KroSymbolBinding::Global});
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("symbol 'huge'") != std::string::npos);
        CHECK(error.find("size exceeds 32 bits") != std::string::npos);
    }
    {
        auto image = valid_kr32();
        image.symbols.push_back({"bad_section", 0x10000, 0, 7,
                                 KroSymbolBinding::Global});
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("out-of-range section") != std::string::npos);
    }
    // The section count is represented by a 16-bit symbol section index.
    {
        LinkedImage image;
        image.target_id = 1;
        image.base = 0x10000;
        image.entry = 0x10000;
        image.sections.reserve(65536);
        for (std::size_t i = 0; i < 65536; ++i) {
            LinkedSection section;
            section.name = ".x";
            section.type = KroSectionType::Debug;
            section.flags = 0;
            image.sections.push_back(std::move(section));
        }
        error.clear();
        CHECK_FALSE(write_kr32_executable(image, bytes, error));
        CHECK(error.find("too many sections") != std::string::npos);
    }
}

TEST_CASE("a GC-collected .text does not leave a stale object_text_address") {
    using namespace krc::linker;
    // The object stays reachable through .text.keep, but its `.text` section is
    // collected. source_section for the collected section stays 0, so the old
    // code recorded output section 0's address instead of "no .text".
    std::vector<KroObject> objects{make_gc_object(
        1, 32,
        {make_section(".text", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0, 0, 0}),
         make_section(".text.keep", KroSectionType::Text, 0x1 | 0x4, 4, {0, 0})},
        {make_symbol("_start", KroSymbolBinding::Global, 1, 0),
         make_symbol("unused", KroSymbolBinding::Global, 0, 0)})};
    LinkOptions options;
    options.base = 0x10000;
    options.gc_sections = true;
    LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(link_objects(objects, options, image, error), error);
    REQUIRE_EQ(image.object_text_addresses.size(), 1);
    CHECK_EQ(image.object_text_addresses[0], 0);
    CHECK(find_linked_section(image, ".text") == nullptr);
    CHECK(find_linked_section(image, ".text.keep") != nullptr);
}

TEST_CASE("an undefined weak reference resolves to zero") {
    using namespace krc::linker;
    // GNU ld resolves an undefined weak symbol to 0; the linker used to fail
    // the link with "undefined symbol 'optional_hook'".
    std::vector<KroObject> objects{make_text_object(
        {0, 0, 0, 0},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("optional_hook", KroSymbolBinding::Weak, 0xFFFFFFFFu, 0)},
        {make_relocation(KroRelocationType::Abs32, 4, 0, 1, 0)})};
    LinkOptions options;
    options.base = 0x10000;
    LinkedImage image;
    std::string error;
    REQUIRE_MESSAGE(link_objects(objects, options, image, error), error);
    const auto* text = find_linked_section(image, ".text");
    REQUIRE(text != nullptr);
    CHECK_EQ(read_little_endian(text->data, 0, 4), 0u);

    // A strong undefined reference is still an error.
    std::vector<KroObject> strong{make_text_object(
        {0, 0, 0, 0},
        {make_symbol("_start", KroSymbolBinding::Global, 0, 0),
         make_symbol("required_hook", KroSymbolBinding::Global, 0xFFFFFFFFu, 0)},
        {make_relocation(KroRelocationType::Abs32, 4, 0, 1, 0)})};
    LinkedImage strong_image;
    error.clear();
    CHECK_FALSE(link_objects(strong, options, strong_image, error));
    CHECK(error.find("undefined symbol 'required_hook'") != std::string::npos);
}
