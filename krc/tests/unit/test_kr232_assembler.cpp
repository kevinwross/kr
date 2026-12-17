#include "doctest.h"

#include "asm/kr232_assembler.h"
#include "krc/debug/kdbg.h"
#include "krc/toolchain.h"
#include "asm/kr232_object.h"

#include <string>
#include <vector>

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
}  // namespace
using krc::asm_kr232::assemble;
using krc::asm_kr232::AssembledProgram;

TEST_CASE("kr232 assembly places instructions, data and labels") {
    const std::string source =
        ".globl main\n"
        ".text\n"
        "main:\n"
        "  push r2\n"
        "  ld r2, #1\n"
        "  beq done\n"
        "done:\n"
        "  pop r2\n"
        "  sys\n"
        ".data\n"
        "message:\n"
        "  .word 0x12345678\n"
        "  .byte 0xAA, 0xBB\n";

    AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "fixture.s", program, error), error);

    REQUIRE(program.program.sections.size() == 4);  // text, data, bridge, exception
    const std::vector<std::uint8_t>& text = program.program.sections[0].bytes;
    const std::vector<std::uint8_t>& data = program.program.sections[1].bytes;

    // push r2, ld r2,#1, then a conditional label branch whose target is in
    // compact range: the assembler shrinks it to one two-byte direct branch.
    REQUIRE(text.size() == 1 + 3 + 2 + 1 + 1);
    CHECK(text[0] == 0x02);              // push r2
    CHECK(text[1] == 0xC6);              // ld r2, #1
    CHECK(text[2] == 0x20);
    CHECK(text[3] == 0x01);
    CHECK(text[4] == 0xA0);             // beq +0, the label is the next word
    CHECK(text[5] == 0x00);
    CHECK(text[text.size() - 2] == 0x12);  // pop r2
    CHECK(text[text.size() - 1] == 0x73);  // sys

    REQUIRE(data.size() == 6);
    CHECK(data[0] == 0x78);
    CHECK(data[3] == 0x12);
    CHECK(data[4] == 0xAA);
    CHECK(data[5] == 0xBB);

    // Symbols: main in .text at 0, done at 6, message in .data at 0.
    bool saw_main = false;
    bool saw_done = false;
    bool saw_message = false;
    for (const auto& symbol : program.program.symbols) {
        if (symbol.name == "main") {
            saw_main = true;
            CHECK(symbol.section == 0);
            CHECK(symbol.offset == 0);
            CHECK(symbol.global);
        }
        if (symbol.name == "done") {
            saw_done = true;
            CHECK(symbol.section == 0);
            CHECK(symbol.offset == 6);
        }
        if (symbol.name == "message") {
            saw_message = true;
            CHECK(symbol.section == 1);
            CHECK(symbol.offset == 0);
        }
    }
    CHECK(saw_main);
    CHECK(saw_done);
    CHECK(saw_message);

    // One line record per statement, in source order.
    REQUIRE(program.lines.size() == 5);  // one per instruction, not per label
    CHECK(program.lines[0].line == 4);
    CHECK(program.lines[0].offset == 0);
    CHECK(program.lines[0].file == "fixture.s");
}

TEST_CASE("kr232 assembly keeps per-function text sections and their debug ranges") {
    const std::string source =
        ".globl main\n"
        ".text.main\n"
        "main:\n"
        ".Lmain.begin:\n"
        ".debug_function main main 0 i32\n"
        "  ret\n"
        ".Lmain.end:\n"
        ".globl helper\n"
        ".section .text.helper\n"
        "helper:\n"
        ".Lhelper.begin:\n"
        ".debug_function helper helper 0 i32\n"
        "  ret\n"
        ".Lhelper.end:\n";

    AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "fixture.s", program, error), error);

    REQUIRE(program.program.sections.size() == 6);
    CHECK(program.program.sections[0].name == ".text");
    CHECK(program.program.sections[0].bytes.empty());
    CHECK(program.program.sections[4].name == ".text.main");
    CHECK(program.program.sections[4].bytes.size() == 1);
    CHECK(program.program.sections[5].name == ".text.helper");
    CHECK(program.program.sections[5].bytes.size() == 1);

    bool saw_main = false;
    bool saw_helper = false;
    bool saw_main_end = false;
    for (const auto& symbol : program.program.symbols) {
        if (symbol.name == "main") {
            saw_main = true;
            CHECK(symbol.section == 4);
            CHECK(symbol.offset == 0);
        }
        if (symbol.name == "helper") {
            saw_helper = true;
            CHECK(symbol.section == 5);
            CHECK(symbol.offset == 0);
        }
        if (symbol.name == ".Lmain.end") {
            saw_main_end = true;
            CHECK(symbol.section == 4);
            CHECK(symbol.offset == 1);
        }
    }
    CHECK(saw_main);
    CHECK(saw_helper);
    CHECK(saw_main_end);

    REQUIRE(program.lines.size() == 2);
    CHECK(program.lines[0].section == 4);
    CHECK(program.lines[0].offset == 0);
    CHECK(program.lines[1].section == 5);
    CHECK(program.lines[1].offset == 0);

    // The object drops the empty base `.text` once named text sections exist, and
    // the bridge's F labels stay in each function's own section.
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    REQUIRE(krc::asm_kr232::make_object(program.program, profile, object, error));
    REQUIRE(object.sections.size() == 4);
    CHECK(object.sections[0].name == ".data");
    CHECK(object.sections[1].name == ".debug_info");
    CHECK(object.sections[2].name == ".text.main");
    CHECK(object.sections[3].name == ".text.helper");
    std::size_t fnb_sections[2] = {0, 0};
    std::size_t fne_sections[2] = {0, 0};
    for (const auto& symbol : object.symbols) {
        if (symbol.name.find("fnb") != std::string::npos) {
            if (symbol.section == 2) {
                ++fnb_sections[0];
            } else if (symbol.section == 3) {
                ++fnb_sections[1];
            }
        }
        if (symbol.name.find("fne") != std::string::npos) {
            if (symbol.section == 2) {
                ++fne_sections[0];
            } else if (symbol.section == 3) {
                ++fne_sections[1];
            }
        }
    }
    CHECK(fnb_sections[0] == 1);
    CHECK(fnb_sections[1] == 1);
    CHECK(fne_sections[0] == 1);
    CHECK(fne_sections[1] == 1);
}

TEST_CASE("kr232 assembly reads a quoted conversion-operator display name") {
    // A conversion operator's display name contains a space (`S::operator int`).
    // The backend quotes it as one `.debug_function` field; the assembler must
    // keep it whole and re-emit it quoted in the F bridge record.
    const std::string source =
        ".globl S_operator_int\n"
        ".text.S_operator_int\n"
        "S_operator_int:\n"
        ".L_S_operator_int.begin:\n"
        ".debug_function \"S::operator int\" S_operator_int 12 i32\n"
        "  ret\n"
        ".L_S_operator_int.end:\n";
    AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "conv.s", program, error), error);
    REQUIRE(program.program.sections.size() >= 3);
    const auto& bridge = program.program.sections[2].bytes;
    const std::string records(bridge.begin(), bridge.end());
    CHECK(records.find("F \"S::operator int\" ") != std::string::npos);
    CHECK(records.find(" 12 i32") != std::string::npos);

    // The symbol, not the display name, is what resolves the label and range.
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    REQUIRE(krc::asm_kr232::make_object(program.program, profile, object, error));
    bool saw_symbol = false;
    for (const auto& symbol : object.symbols) {
        if (symbol.name == "S_operator_int") {
            saw_symbol = true;
        }
    }
    CHECK(saw_symbol);
}

TEST_CASE("kr232 assembly refuses an unterminated .debug_function display name") {
    AssembledProgram program;
    std::string error;
    const std::string source =
        ".text\n"
        "main:\n"
        ".debug_function \"S::operator int main 0 i32\n"
        "  ret\n";
    CHECK_FALSE(assemble(source, "unterminated.s", program, error));
    CHECK(error.find(".debug_function needs display name") != std::string::npos);
}

TEST_CASE("kr232 assembly places a .cpp_except descriptor table with relocations") {
    // The shape the backend emits: a word-multiple descriptor of absolute
    // addresses, bracketed by `.cpp_except`/`.text`, with the three code labels
    // defined outside the table. A label inside the table is placed in that
    // section, and every symbolic word becomes an absolute relocation there.
    const std::string source =
        ".text\n"
        "main:\n"
        "  nop\n"
        "  ret\n"
        ".cpp_except\n"
        "table:\n"
        "  .word 0x48453233\n"
        "  .word main\n"
        "  .word after\n"
        "  .word 1\n"
        "  .word main\n"
        "  .word after\n"
        "  .word pad\n"
        ".text\n"
        "after:\n"
        "  ret\n"
        "pad:\n"
        "  halt\n";

    AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "eh.s", program, error), error);

    REQUIRE(program.program.sections.size() == 4);  // text, data, bridge, exception
    const auto& exception = program.program.sections[3];
    CHECK(exception.name == ".cpp_except");
    CHECK(exception.flags == 1);  // allocated, read-only (ADR 0065)
    CHECK(exception.alignment == 4);
    CHECK(exception.type == krc::linker::KroSectionType::Other);
    REQUIRE(exception.bytes.size() == 7 * 4);
    CHECK(read32(exception.bytes, 0) == 0x48453233u);
    // The region count is a number; every symbolic word is zero until the linker
    // fills it.
    CHECK(read32(exception.bytes, 12) == 1u);
    for (const std::size_t at : {std::size_t{4}, std::size_t{8}, std::size_t{16},
                                 std::size_t{20}, std::size_t{24}}) {
        CHECK(read32(exception.bytes, at) == 0u);
    }

    // `table` is a label in section 3; `main`, `after` and `pad` stay in text.
    for (const auto& symbol : program.program.symbols) {
        if (symbol.name == "table") {
            CHECK(symbol.section == 3);
            CHECK(symbol.offset == 0);
        } else if (symbol.name == "main") {
            CHECK(symbol.section == 0);
            CHECK(symbol.offset == 0);
        } else if (symbol.name == "after") {
            CHECK(symbol.section == 0);
            CHECK(symbol.offset == 2);
        } else if (symbol.name == "pad") {
            CHECK(symbol.section == 0);
            CHECK(symbol.offset == 3);
        }
    }

    // Five symbolic words: the magic and the region count are numbers, so only
    // the addresses carry a relocation, all in section 3.
    REQUIRE(program.program.relocations.size() == 5);
    const std::uint32_t offsets[] = {4, 8, 16, 20, 24};
    for (std::size_t index = 0; index < 5; ++index) {
        CHECK(program.program.relocations[index].section == 3);
        CHECK(program.program.relocations[index].absolute);
        CHECK(program.program.relocations[index].offset == offsets[index]);
    }

    // The object writer carries the section, its type and flags through, and the
    // relocations become four-byte absolute relocations in that section.
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    REQUIRE(krc::asm_kr232::make_object(program.program, profile, object, error));
    REQUIRE(object.sections.size() == 4);
    CHECK(object.sections[3].name == ".cpp_except");
    CHECK(object.sections[3].type == krc::linker::KroSectionType::Other);
    CHECK(object.sections[3].flags == 1);
    REQUIRE(object.relocations.size() == 5);
    for (const auto& relocation : object.relocations) {
        CHECK(relocation.section == 3);
        CHECK(relocation.type == krc::linker::KroRelocationType::Abs32);
        CHECK(relocation.width == 4);
    }
}

TEST_CASE("a kr232 object with no descriptor has no .cpp_except section") {
    // A unit with no invoke emits no descriptor: the assembler still lays the
    // section out (so the other indexes stay stable) but the object writer drops
    // an empty, unreferenced `.cpp_except`, which is what makes a program that
    // never throws carry no `.cpp_except` at all (ADR 0065).
    const std::string source =
        ".globl main\n"
        ".text\n"
        "main:\n"
        "  nop\n"
        "  ret\n";
    AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "plain.s", program, error), error);
    // The assembler's fixed layout keeps the fourth index even when unused.
    REQUIRE(program.program.sections.size() == 4);
    CHECK(program.program.sections[3].bytes.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    REQUIRE(krc::asm_kr232::make_object(program.program, profile, object, error));
    REQUIRE(object.sections.size() == 3);
    CHECK(object.sections[0].name == ".text");
    CHECK(object.sections[1].name == ".data");
    CHECK(object.sections[2].name == ".debug_info");
}

TEST_CASE("kr232 assembly reports an undefined label and a bad directive") {
    AssembledProgram program;
    std::string error;
    CHECK(!assemble("main:\n  bra nowhere\n", "x.s", program, error));
    CHECK(error.find("nowhere") != std::string::npos);

    CHECK(!assemble(".bogus\n", "x.s", program, error));
    CHECK(!assemble(".text\n  frobnicate r2\n", "x.s", program, error));
    CHECK(!assemble(".data\n  .align 3\n", "x.s", program, error));
}

TEST_CASE("kr232 .align raises the data section's recorded alignment") {
    const std::string source =
        ".data\n"
        "  .byte 1\n"
        "  .align 8\n"
        "wide:\n"
        "  .word 0\n"
        "  .word 0\n";
    AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "align.s", program, error), error);
    REQUIRE(program.program.sections.size() == 4);
    const auto& data = program.program.sections[1];
    // The section record claims the strictest boundary its contents were padded
    // to, so the linker aligns the merged `.data` base to it.
    CHECK(data.alignment == 8);
    CHECK(data.bytes.size() == 16);
    bool saw_wide = false;
    for (const auto& symbol : program.program.symbols) {
        if (symbol.name == "wide") {
            saw_wide = true;
            CHECK(symbol.offset == 8);
        }
    }
    CHECK(saw_wide);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    REQUIRE(krc::asm_kr232::make_object(program.program, profile, object, error));
    REQUIRE(object.sections.size() == 3);  // the empty .cpp_except is dropped
    CHECK(object.sections[1].name == ".data");
    CHECK(object.sections[1].alignment == 8);
}

TEST_CASE("kr232 assembly emits a debug bridge the linker turns into .kdbg") {
    const std::string source =
        ".globl main\n"
        ".text\n"
        "main:\n"
        "  push r2\n"
        "  sys\n";
    krc::asm_kr232::AssembledProgram assembled;
    std::string error;
    REQUIRE_MESSAGE(assemble(source, "fixture.s", assembled, error), error);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    REQUIRE(krc::asm_kr232::make_object(assembled.program, profile, object, error));
    std::vector<std::uint8_t> object_bytes;
    REQUIRE(krc::linker::write_object(object, object_bytes, error));

    std::vector<krc::toolchain::Object> objects(1);
    objects[0].name = "fixture.o";
    objects[0].bytes = object_bytes;
    krc::toolchain::Options options;
    const krc::toolchain::LinkResult linked = krc::toolchain::link(objects, options);
    REQUIRE_MESSAGE(linked.ok, linked.error);

    const std::uint32_t table = read32(linked.image, 32);
    const std::uint32_t strings = read32(linked.image, 36);
    const std::uint16_t count = read16(linked.image, 22);
    std::vector<std::uint8_t> kdbg;
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::uint32_t at = table + 32u * i;
        const std::string name(reinterpret_cast<const char*>(linked.image.data() + strings +
                                                              read32(linked.image, at)));
        if (name == ".kdbg") {
            const std::uint32_t offset = read32(linked.image, at + 12);
            const std::uint32_t size = read32(linked.image, at + 16);
            kdbg.assign(linked.image.begin() + offset, linked.image.begin() + offset + size);
        }
    }
    REQUIRE(!kdbg.empty());
    krc::debug::KdbgImage image;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg(kdbg, image, error), error);
    CHECK(image.target_id == 5);
    CHECK(image.image_base == 0);  // a kernel image records base 0 (ADR 0058)
    REQUIRE(!image.sources.empty());
    CHECK(image.sources.front().path == "fixture.s");
    CHECK(image.lines.size() == 2);
    REQUIRE(!image.functions.empty());
    CHECK(image.functions.front().name == "main");
}