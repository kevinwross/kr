#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>

#include "asm/kr32_assembler.h"
#include "asm/kro_writer.h"
#include "doctest.h"
#include "krc/target/target.h"

using krc::asmkr32::AssemblyResult;

namespace {

AssemblyResult assemble_or_fail(const std::string& source) {
    AssemblyResult result;
    std::string error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(source, result, error), error);
    return result;
}

}  // namespace

TEST_CASE("KR32 assembler encodes simple instructions and labels") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        .global _start
_start:
        MOV R1, #42
        ADD R3, R1, R2
        RET
)ASM");
    REQUIRE(result.text.size() == 12);
    CHECK(result.text[0] == 0x2A);
    CHECK(result.text[1] == 0x08);
    CHECK(result.text[2] == 0x20);
    CHECK(result.text[3] == 0x00);
    CHECK(result.text[4] == 0x00);
    CHECK(result.text[5] == 0x40);
    CHECK(result.text[6] == 0x62);
    CHECK(result.text[7] == 0x40);
    CHECK(result.text[8] == 0x00);
    CHECK(result.text[9] == 0x00);
    CHECK(result.text[10] == 0x00);
    CHECK(result.text[11] == 0x76);
    REQUIRE(result.symbols.size() == 1);
    CHECK(result.symbols[0].name == "_start");
    CHECK(result.symbols[0].global);
}

TEST_CASE("KR32 assembler lays out data and records external relocations") {
    const auto result = assemble_or_fail(R"ASM(
        .data
msg:
        .byte 72, 105, 0
        .text
        .global _start
        .extern putchar
_start:
        LEA R0, [msg]
        MOV R1, #0
        CALL putchar
        JZ done
done:
        HALT
)ASM");
    REQUIRE(result.data.size() == 3);
    CHECK(result.data[0] == 72);
    CHECK(result.data[1] == 105);
    CHECK(result.data[2] == 0);
    CHECK(result.text.size() == 32);
    REQUIRE(result.symbols.size() == 3);
    CHECK(result.symbols[0].name == "_start");
    CHECK(result.symbols[1].name == "done");
    CHECK(result.symbols[2].name == "msg");
    CHECK(result.symbols[2].address == 32);
    REQUIRE(result.relocations.size() == 3);
    CHECK(result.relocations[0].symbol == "msg");
    CHECK(result.relocations[0].offset == 4);
    CHECK(result.relocations[1].symbol == "putchar");
    CHECK(result.relocations[1].offset == 16);
    CHECK(result.relocations[2].symbol == "done");
}

TEST_CASE("KR32 assembler encodes the tile and transform instructions") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        MLOAD T1, [R2]
        VLOAD T2, [R3]
        MMUL T0, T1, T2
        MMAC T0, T1, T2
        MTRANS T3, T0
        MVEC T4, T0, T2
        VDOT F0, T4, T2
        MSTORE [R5], T4
        VSTORE [R5], T4
        MPUSH T4
        MPOP T4
        MDROP
        MLOAD T1, [R2], #64
        MSTORE [R5], T4, #64
        RET
)ASM");
    REQUIRE(result.text.size() == 68);
    const auto word_at = [&](std::size_t index) {
        return static_cast<std::uint32_t>(result.text[index * 4]) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 3]) << 24);
    };
    CHECK(word_at(0) == 0xA4244000u);   // MLOAD T1, [R2]
    CHECK(word_at(1) == 0xA4464800u);   // VLOAD T2, [R3]
    CHECK(word_at(2) == 0xC2024000u);   // MMUL T0, T1, T2
    CHECK(word_at(3) == 0xC2024001u);   // MMAC T0, T1, T2
    CHECK(word_at(4) == 0xC2600003u);   // MTRANS T3, T0
    CHECK(word_at(5) == 0xC2804002u);   // MVEC T4, T0, T2
    CHECK(word_at(6) == 0xC2084004u);   // VDOT F0, T4, T2
    CHECK(word_at(7) == 0xA68A4000u);   // MSTORE [R5], T4
    CHECK(word_at(8) == 0xA68A4800u);   // VSTORE [R5], T4
    CHECK(word_at(9) == 0xC2800005u);   // MPUSH T4
    CHECK(word_at(10) == 0xC2800006u);  // MPOP T4
    CHECK(word_at(11) == 0xC2000007u);  // MDROP
    CHECK(word_at(12) == 0xA4245000u);  // MLOAD T1, [R2], #64
    CHECK(word_at(13) == 64u);          // row stride
    CHECK(word_at(14) == 0xA68A5000u);  // MSTORE [R5], T4, #64
    CHECK(word_at(15) == 64u);          // row stride
    CHECK(word_at(16) == 0x76000000u);  // RET
}

TEST_CASE("KR32 assembler encodes the general stores destination first") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        STORE [R5], R3
        STORE8 [R1], R2
        STORE16 [R4], R9
        STORE [R7 + 12], R0
        STORE8 [R2 - 4], R1
        STORE [SP + 16], R6
        STORE [target], R0
        RET
target:
        RET
)ASM");
    REQUIRE(result.text.size() == 40);
    const auto word_at = [&](std::size_t index) {
        return static_cast<std::uint32_t>(result.text[index * 4]) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 3]) << 24);
    };
    // The source register stays in the encoder's `rd` slot and the memory
    // operand keeps its address format, so these are the words the assembler
    // emitted for the same instructions before the text order changed.
    CHECK(word_at(0) == 0x046A4800u);  // STORE [R5], R3
    CHECK(word_at(1) == 0x0E424800u);  // STORE8 [R1], R2
    CHECK(word_at(2) == 0x11284800u);  // STORE16 [R4], R9
    CHECK(word_at(3) == 0x040E680Cu);  // STORE [R7 + 12], R0
    CHECK(word_at(4) == 0x0E246FFCu);  // STORE8 [R2 - 4], R1
    CHECK(word_at(5) == 0x04C08810u);  // STORE [SP + 16], R6
    CHECK(word_at(6) == 0x0400B800u);  // STORE [target], R0
    CHECK(word_at(7) == 36u);          // target: its address after the store and RET
    CHECK(word_at(8) == 0x76000000u);  // RET
    CHECK(word_at(9) == 0x76000000u);  // target: RET
    REQUIRE(result.relocations.size() == 1);
    CHECK(result.relocations[0].symbol == "target");
    CHECK(result.relocations[0].offset == 28);
    CHECK(result.relocations[0].section == 0);
}

TEST_CASE("KR32 assembler encodes the floating-point stores destination first") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        FSTORE.W [R7 + 20], F0
        FSTORE.D [R7 + 24], F2
        FSTORE.D [R3], F5
        FLOAD.W F1, [R7 + 28]
        RET
)ASM");
    REQUIRE(result.text.size() == 20);
    const auto word_at = [&](std::size_t index) {
        return static_cast<std::uint32_t>(result.text[index * 4]) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 3]) << 24);
    };
    CHECK(word_at(0) == 0xA20E6014u);  // FSTORE.W [R7 + 20], F0
    CHECK(word_at(1) == 0xA24E6818u);  // FSTORE.D [R7 + 24], F2
    CHECK(word_at(2) == 0xA2A64800u);  // FSTORE.D [R3], F5
    CHECK(word_at(3) == 0xA02E601Cu);  // FLOAD.W F1, [R7 + 28]
    CHECK(word_at(4) == 0x76000000u);  // RET
}

TEST_CASE("KR32 assembler accepts only destination-first store text") {
    const auto rejects = [](const std::string& source, const std::string& expected) {
        AssemblyResult result;
        std::string error;
        CHECK_FALSE(krc::asmkr32::assemble(source, result, error));
        CHECK_MESSAGE(error.find(expected) != std::string::npos, error);
    };
    // The old register-first spelling is a clean break, not an alias.
    rejects("\n.text\nSTORE R1, [R3]\nRET\n", "destination first");
    rejects("\n.text\nSTORE8 R1, [R3]\nRET\n", "destination first");
    rejects("\n.text\nSTORE16 R1, [R3]\nRET\n", "destination first");
    rejects("\n.text\nFSTORE.W F0, [R7]\nRET\n", "destination first");
    rejects("\n.text\nFSTORE.D F0, [R7]\nRET\n", "destination first");
    rejects("\n.text\nMSTORE T4, [R5]\nRET\n", "destination first");
    rejects("\n.text\nVSTORE T4, [R5]\nRET\n", "destination first");
    // The destination must be a memory operand and the source a register.
    rejects("\n.text\nSTORE [R1]\nRET\n", "expected [addr], register");
    rejects("\n.text\nSTORE [R1], [R2]\nRET\n", "expected a source register");
    rejects("\n.text\nSTORE [R1], R2, R3\nRET\n", "expected [addr], register");
    rejects("\n.text\nFSTORE.W [R7], R0\nRET\n", "expected a floating-point register");
}

TEST_CASE("KR32 assembler encodes the atomic instructions") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        LL R1, [R2]
        SC [R2], R1
        LL R2, [R3 + 8]
        SC [R3 + 8], R2
        LL R4, [SP + 4]
        SC [SP + 4], R4
        FENCE
        RET
)ASM");
    REQUIRE(result.text.size() == 32);
    const auto word_at = [&](std::size_t index) {
        return static_cast<std::uint32_t>(result.text[index * 4]) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 3]) << 24);
    };
    // docs/isa-v1.md §12, revision 1.0b: LL keeps its destination first, SC is
    // destination first with the data source in the encoder's `rd` slot.
    CHECK(word_at(0) == 0x8C244800u);  // LL R1, [R2]
    CHECK(word_at(1) == 0x8E244800u);  // SC [R2], R1
    CHECK(word_at(2) == 0x8C466808u);  // LL R2, [R3 + 8]
    CHECK(word_at(3) == 0x8E466808u);  // SC [R3 + 8], R2
    CHECK(word_at(4) == 0x8C808804u);  // LL R4, [SP + 4]
    CHECK(word_at(5) == 0x8E808804u);  // SC [SP + 4], R4
    CHECK(word_at(6) == 0x90000000u);  // FENCE
    CHECK(word_at(7) == 0x76000000u);  // RET
}

TEST_CASE("KR32 assembler extends and relocates symbolic atomic operands") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        LL R1, [R2 + 2048]
        SC [R2 + 2048], R1
        LL R3, [counter]
        SC [counter], R3
        FENCE
        RET
        .data
counter:
        .word 1
)ASM");
    // The two indexed forms take extension words; the symbolic forms take the
    // data address after the 40-byte text and a relocation at the second word.
    REQUIRE(result.text.size() == 40);
    const auto word_at = [&](std::size_t index) {
        return static_cast<std::uint32_t>(result.text[index * 4]) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 3]) << 24);
    };
    CHECK(word_at(0) == 0x8C247800u);  // LL R1, [R2 + 2048]
    CHECK(word_at(1) == 2048u);
    CHECK(word_at(2) == 0x8E247800u);  // SC [R2 + 2048], R1
    CHECK(word_at(3) == 2048u);
    CHECK(word_at(4) == 0x8C60B800u);  // LL R3, [counter]
    CHECK(word_at(5) == 40u);          // counter's data address
    CHECK(word_at(6) == 0x8E60B800u);  // SC [counter], R3
    CHECK(word_at(7) == 40u);
    CHECK(word_at(8) == 0x90000000u);  // FENCE
    CHECK(word_at(9) == 0x76000000u);  // RET
    REQUIRE(result.relocations.size() == 2);
    CHECK(result.relocations[0].symbol == "counter");
    CHECK(result.relocations[0].offset == 20);
    CHECK(result.relocations[0].section == 0);
    CHECK(result.relocations[1].symbol == "counter");
    CHECK(result.relocations[1].offset == 28);
    CHECK(result.relocations[1].section == 0);
    REQUIRE(result.symbols.size() == 1);
    CHECK(result.symbols[0].name == "counter");
    CHECK(result.symbols[0].address == 40);
}

TEST_CASE("KR32 assembler blanks the extension word of an external atomic address") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        .extern counter
        LL R1, [counter]
        SC [counter], R1
        RET
)ASM");
    // An external symbol has no address to place in the extension word; the
    // linker patches it through the relocation instead.
    REQUIRE(result.text.size() == 20);
    const auto word_at = [&](std::size_t index) {
        return static_cast<std::uint32_t>(result.text[index * 4]) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(result.text[index * 4 + 3]) << 24);
    };
    CHECK(word_at(0) == 0x8C20B800u);  // LL R1, [counter], absolute mode
    CHECK(word_at(1) == 0u);
    CHECK(word_at(2) == 0x8E20B800u);  // SC [counter], R1
    CHECK(word_at(3) == 0u);
    CHECK(word_at(4) == 0x76000000u);  // RET
    REQUIRE(result.relocations.size() == 2);
    CHECK(result.relocations[0].symbol == "counter");
    CHECK(result.relocations[0].offset == 4);
    CHECK(result.relocations[0].section == 0);
    CHECK(result.relocations[1].symbol == "counter");
    CHECK(result.relocations[1].offset == 12);
    CHECK(result.relocations[1].section == 0);
}

TEST_CASE("KR32 assembler rejects malformed atomic instructions") {
    const auto rejects = [](const std::string& source, const std::string& expected) {
        AssemblyResult result;
        std::string error;
        CHECK_FALSE(krc::asmkr32::assemble(source, result, error));
        CHECK_MESSAGE(error.find(expected) != std::string::npos, error);
    };
    // SC is destination first like every other store; the old register-first
    // spelling is refused rather than accepted as an alias.
    rejects("\n.text\nSC R1, [R2]\nRET\n", "destination first");
    rejects("\n.text\nSC [R1]\nRET\n", "expected [addr], register");
    rejects("\n.text\nSC [R1], [R2]\nRET\n", "expected a source register");
    // LL takes a destination register and a bracketed memory operand; FENCE takes none.
    rejects("\n.text\nLL R1, R2\nRET\n", "invalid memory operand");
    rejects("\n.text\nFENCE R1\nRET\n", "FENCE takes no operands");
}

TEST_CASE("KR32 assembler rejects a misaligned tile operand") {
    AssemblyResult result;
    std::string error;
    CHECK_FALSE(krc::asmkr32::assemble(R"ASM(
        .text
        MMUL R0, T1, T2
        RET
)ASM",
                                       result, error));
    CHECK(error.find("tile register") != std::string::npos);
}

TEST_CASE("KR32 assembler rejects undefined symbols") {
    AssemblyResult result;
    std::string error;
    CHECK_FALSE(krc::asmkr32::assemble(R"ASM(
        .text
        CALL missing
        RET
)ASM",
                                       result, error));
    CHECK(error.find("undefined symbol") != std::string::npos);
}
TEST_CASE("KR32 assembler relocates symbolic data words") {
    const auto result = assemble_or_fail(R"ASM(
        .data
table:
        .word handler, 0, table
        .text
        .global handler
handler:
        RET
)ASM");
    REQUIRE(result.data.size() == 12);
    REQUIRE(result.relocations.size() == 2);
    CHECK(result.relocations[0].symbol == "handler");
    CHECK(result.relocations[0].section == 1);
    CHECK(result.relocations[0].offset == 0);
    CHECK(result.relocations[1].symbol == "table");
    CHECK(result.relocations[1].section == 1);
    CHECK(result.relocations[1].offset == 8);
    CHECK(result.data[4] == 0);
    CHECK(result.data[5] == 0);
}

TEST_CASE("KR32 assembler keeps a four-byte data alignment when nothing asks for more") {
    const auto result = assemble_or_fail(R"ASM(
        .data
value:
        .word 1
)ASM");
    CHECK(result.data_alignment == 4);
}

TEST_CASE("KR32 assembler reports the strictest data-section alignment") {
    const auto result = assemble_or_fail(R"ASM(
        .data
        .align 4
first:
        .word 1
        .align 8
second:
        .word 2, 3
)ASM");
    // The eight-byte directive is the strictest one in the data section, and a
    // later four-byte one does not lower it.
    CHECK(result.data_alignment == 8);
    CHECK(result.data.size() == 16);
}

TEST_CASE("KR32 assembler keeps each .text.<function> section separate") {
    const auto result = assemble_or_fail(R"ASM(
        .text.main
        .global main
main:
        MOV R1, #1
        RET
        .text.helper
        .global helper
helper:
        MOV R1, #2
        RET
        .section .text.main
        .align 4
        MOV R1, #3
        RET
)ASM");
    // The base `.text` stays empty; each named text section is its own slot
    // after `.text`, `.data` and `.cpp_except`, and a second directive for the
    // same name continues the existing section.
    CHECK(result.text.empty());
    REQUIRE(result.text_sections.size() == 2);
    CHECK(result.text_sections[0].name == ".text.main");
    CHECK(result.text_sections[0].bytes.size() == 16);
    CHECK(result.text_sections[1].name == ".text.helper");
    CHECK(result.text_sections[1].bytes.size() == 8);

    REQUIRE(result.symbols.size() == 2);
    // `result.symbols` is sorted by name: helper then main.
    CHECK(result.symbols[0].name == "helper");
    CHECK(result.symbols[0].section == 4);
    CHECK(result.symbols[0].offset == 0);
    CHECK(result.symbols[1].name == "main");
    CHECK(result.symbols[1].section == 3);
    CHECK(result.symbols[1].offset == 0);
}

TEST_CASE("KR32 assembler records sections for per-function relocations and descriptors") {
    const auto result = assemble_or_fail(R"ASM(
        .text.main
        .global main
main:
        CALL helper
        RET
        .text.helper
        .global helper
helper:
        LEA R0, [message]
        RET
        .data
message:
        .byte 65, 0
        .cpp_except
        .align 4
        .word 0x4845524B
        .word main
        .word .Lmain.end
        .word 16
        .word 0
        .text.main
.Lmain.end:
        RET
)ASM");
    CHECK(result.text.empty());
    REQUIRE(result.text_sections.size() == 2);
    CHECK(result.text_sections[0].name == ".text.main");
    CHECK(result.text_sections[0].bytes.size() == 16);
    CHECK(result.text_sections[1].name == ".text.helper");
    CHECK(result.text_sections[1].bytes.size() == 12);
    REQUIRE(result.data.size() == 2);
    REQUIRE(result.exception.size() == 20);

    // A descriptor's two symbolic words are relocations in `.cpp_except` that
    // name the function and its end label in the function's own text section.
    REQUIRE(result.relocations.size() == 4);
    CHECK(result.relocations[0].symbol == "helper");
    CHECK(result.relocations[0].offset == 4);
    CHECK(result.relocations[0].section == 3);
    CHECK(result.relocations[1].symbol == "message");
    CHECK(result.relocations[1].offset == 4);
    CHECK(result.relocations[1].section == 4);
    CHECK(result.relocations[2].symbol == "main");
    CHECK(result.relocations[2].offset == 4);
    CHECK(result.relocations[2].section == 2);
    CHECK(result.relocations[3].symbol == ".Lmain.end");
    CHECK(result.relocations[3].offset == 8);
    CHECK(result.relocations[3].section == 2);
    // The symbolic descriptor words stay zero until the linker patches them.
    CHECK(result.exception[4] == 0);
    CHECK(result.exception[8] == 0);

    REQUIRE(result.symbols.size() == 4);
    CHECK(result.symbols[0].name == ".Lmain.end");
    CHECK(result.symbols[0].section == 3);
    CHECK(result.symbols[0].offset == 12);
    CHECK(result.symbols[1].name == "helper");
    CHECK(result.symbols[1].section == 4);
    CHECK(result.symbols[1].offset == 0);
    CHECK(result.symbols[2].name == "main");
    CHECK(result.symbols[2].section == 3);
    CHECK(result.symbols[2].offset == 0);
    CHECK(result.symbols[3].name == "message");
    CHECK(result.symbols[3].section == 1);
    CHECK(result.symbols[3].offset == 0);
    // Data stays after all text in the flat test image: 16 + 12 bytes of text.
    CHECK(result.symbols[3].address == 28);
}

TEST_CASE("KR32 object writer drops the empty base .text and maps section indices") {
    const auto result = assemble_or_fail(R"ASM(
        .text.main
        .global main
main:
        CALL helper
        RET
        .text.helper
        .global helper
helper:
        RET
        .cpp_except
        .align 4
        .word 0x4845524B
        .word main
        .word main
        .word 16
        .word 0
)ASM");
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::linker::KroObject object;
    std::string error;
    REQUIRE_MESSAGE(krc::asmkr32::make_object(result, profile, object, error), error);

    // The empty base `.text` is dropped once named text sections exist, so the
    // object is `.data`, `.cpp_except`, `.text.main`, `.text.helper`.
    REQUIRE(object.sections.size() == 4);
    CHECK(object.sections[0].name == ".data");
    CHECK(object.sections[1].name == ".cpp_except");
    CHECK(object.sections[2].name == ".text.main");
    CHECK(object.sections[2].type == krc::linker::KroSectionType::Text);
    CHECK(object.sections[2].size == 12);
    CHECK(object.sections[3].name == ".text.helper");
    CHECK(object.sections[3].type == krc::linker::KroSectionType::Text);
    CHECK(object.sections[3].size == 4);

    bool saw_main = false;
    bool saw_helper = false;
    for (const auto& symbol : object.symbols) {
        if (symbol.name == "main") {
            saw_main = true;
            CHECK(symbol.section == 2);
            CHECK(symbol.type == krc::linker::KroSymbolType::Function);
        }
        if (symbol.name == "helper") {
            saw_helper = true;
            CHECK(symbol.section == 3);
            CHECK(symbol.type == krc::linker::KroSymbolType::Function);
        }
    }
    CHECK(saw_main);
    CHECK(saw_helper);

    // The call relocates in `.text.main`; the descriptor words relocate in
    // `.cpp_except` and name the function and end label in `.text.main`.
    REQUIRE(object.relocations.size() == 3);
    CHECK(object.relocations[0].section == 2);
    CHECK(object.relocations[0].offset == 4);
    CHECK(object.relocations[1].section == 1);
    CHECK(object.relocations[1].offset == 4);
    CHECK(object.relocations[2].section == 1);
    CHECK(object.relocations[2].offset == 8);
    const auto relocated_section = [&](std::size_t relocation, std::string_view name) {
        const auto& target = object.symbols[object.relocations[relocation].symbol];
        CHECK(target.name == name);
        return target.section;
    };
    CHECK(relocated_section(0, "helper") == 3);
    CHECK(relocated_section(1, "main") == 2);
    CHECK(relocated_section(2, "main") == 2);

    // A hand-written `.text`-only object keeps the base section in its
    // historical first slot and the fixed three-section layout.
    const auto plain = assemble_or_fail(R"ASM(
        .text
        .global main
main:
        RET
)ASM");
    krc::linker::KroObject plain_object;
    REQUIRE_MESSAGE(krc::asmkr32::make_object(plain, profile, plain_object, error), error);
    REQUIRE(plain_object.sections.size() == 3);
    CHECK(plain_object.sections[0].name == ".text");
    CHECK(plain_object.sections[0].size == 4);
    CHECK(plain_object.sections[1].name == ".data");
    CHECK(plain_object.sections[2].name == ".cpp_except");
}

TEST_CASE("KR32 assembler rejects duplicate label definitions") {
    // The label table and the address map used to disagree: the first label
    // definition won in one and the last in the other, so a duplicate produced
    // an inconsistent symbol table and silently resolved to one of the two
    // addresses. A duplicate is a source error, as it is for the other targets.
    AssemblyResult result;
    std::string error;
    CHECK_FALSE(krc::asmkr32::assemble(
        "dup:\n        RET\ndup:\n        HALT\n", result, error));
    CHECK(error.find("duplicate label") != std::string::npos);
    CHECK(error.find("dup") != std::string::npos);

    // Local labels follow the same rule.
    result = AssemblyResult{};
    error.clear();
    CHECK_FALSE(krc::asmkr32::assemble(
        ".Llocal:\n        MOV R0, #0\n.Llocal:\n        RET\n", result, error));
    CHECK(error.find("duplicate label") != std::string::npos);

    // Different names in different sections remain valid.
    result = AssemblyResult{};
    error.clear();
    CHECK(krc::asmkr32::assemble(
        ".data\nvalue:\n        .word 1\n.text\nvalue2:\n        RET\n",
        result, error));
}

TEST_CASE("KR32 assembler rejects malformed instructions instead of encoding garbage") {
    // Each line has a missing/extra operand or an invalid operand. None may
    // assemble successfully, index past its operand list, or silently encode R0.
    const char* malformed[] = {
        "JMP",
        "JZ",
        "CALL",
        "JMP R0, R1",
        "RET R0",
        "HALT R0",
        "NOP",
        "MOV R0",
        "MOV R0, R1, R2",
        "ADD R0, R1",
        "ADD R0, R1, R2, R3",
        "LOAD R0",
        "LOAD R0, R1",
        "FLOAD.W F0",
        "FSTORE.W F0",
        "WRCR R0",
        "WRCR R0, R1",
        "RDCR R0",
        "MLOAD T0",
        "MSTORE [R0]",
        "MPUSH",
        "MPUSH T0, T1",
        "MDROP T0",
        "FADD F0",
        "PUSH",
        "STORE [R0]",
        "MOV R0, #",
        "MOV R0, #notanumber",
    };
    for (const char* line : malformed) {
        AssemblyResult result;
        std::string error;
        CAPTURE(line);
        CHECK_FALSE(krc::asmkr32::assemble(
            std::string("        ") + line + "\n", result, error));
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("KR32 assembler rejects integer and memory literals outside the 32-bit range") {
    // [0x110000000] used to wrap through strtoul/int32 casts and encode as [0].
    for (const char* line : {
             "LOAD R0, [0x110000000]",
             "LOAD R0, [R1 + 0x110000000]",
             "STORE [4294967296], R0",
             "MOV R0, #0x110000000",
             "MOV R0, #4294967296",
             "ADJSP #0x110000000",
         }) {
        AssemblyResult result;
        std::string error;
        CAPTURE(line);
        CHECK_FALSE(krc::asmkr32::assemble(
            std::string("        ") + line + "\n", result, error));
        CHECK_FALSE(error.empty());
    }
    // A whole unsigned 32-bit pattern is still a legal literal, and the
    // signed minimum remains available.
    const auto result = assemble_or_fail(R"ASM(
        MOV R0, #0xFFFFFFFF
        LOAD R1, [0xFFFFFFFF]
        MOV R2, #-2147483648
)ASM");
    CHECK_FALSE(result.text.empty());
}

TEST_CASE("KR32 assembler never emits an empty operand-shape diagnostic") {
    // FADD with four operands used to return false from instruction_layout
    // without setting an error, producing "line N: " with no explanation.
    for (const char* line : {
             "FADD F0, F1, F2, F3",
             "FMUL F0, F1, F2, F3",
             "JMP R0, R1",
             "MOV R0, R1, R2",
         }) {
        AssemblyResult result;
        std::string error;
        CAPTURE(line);
        CHECK_FALSE(krc::asmkr32::assemble(
            std::string("        ") + line + "\n", result, error));
        const auto colon = error.find(':');
        REQUIRE(colon != std::string::npos);
        std::string detail = error.substr(colon + 1);
        while (!detail.empty() && detail.front() == ' ') {
            detail.erase(detail.begin());
        }
        CHECK_FALSE(detail.empty());
    }
}

TEST_CASE("KR32 assembler accepts .globl name lists") {
    const auto result = assemble_or_fail(R"ASM(
        .text
        .globl a, b
a:
        RET
b:
        RET
)ASM");
    const auto symbol = [&](std::string_view name) {
        for (const auto& entry : result.symbols) {
            if (entry.name == name) return &entry;
        }
        return static_cast<const krc::asmkr32::AssembledSymbol*>(nullptr);
    };
    const auto* first = symbol("a");
    const auto* second = symbol("b");
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    CHECK(first->global);
    CHECK(second->global);
    CHECK(symbol("a, b") == nullptr);
}

TEST_CASE("KR32 assembler substitutes .equ names beginning with dot or dollar") {
    const auto constants = assemble_or_fail(R"ASM(
        .equ .Loffset, 8
        .equ $size, 4
        MOV R0, #.Loffset
        ADD R0, R0, #$size
)ASM");
    const auto literals = assemble_or_fail(R"ASM(
        MOV R0, #8
        ADD R0, R0, #4
)ASM");
    CHECK(constants.text == literals.text);
}
