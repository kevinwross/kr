#include "doctest.h"

#include "kr32/dis/disassembler.h"
#include "kr32/isa/encoding.h"

#include <cstdint>
#include <string>
#include <vector>

// The store family prints its memory destination first: the address operand is
// written `[addr]` and the data source register follows. Loads keep the
// destination register first. The change is text only, so the encodings are
// checked here alongside the spellings they render.

namespace {

using kr32::isa::Encoded;
using kr32::isa::Instruction;
using kr32::isa::encode;

Instruction make(std::uint8_t opcode,
                 std::uint8_t rd = 0,
                 std::uint8_t rs1 = 0,
                 std::uint8_t field = 0,
                 bool extension = false,
                 bool literal = false,
                 std::int16_t immediate = 0,
                 std::uint32_t extension_word = 0) {
    Instruction instruction{};
    instruction.opcode = opcode;
    instruction.rd = rd;
    instruction.rs1 = rs1;
    instruction.field = field;
    instruction.extension = extension;
    instruction.literal = literal;
    instruction.immediate = immediate;
    instruction.extension_word = extension_word;
    return instruction;
}

// Disassembles one instruction at the default base and returns the rendered
// text only. Every listing row is `aaaaaaaa: wwwwwwww[ wwwwwwww]  <text>`, so
// the text starts at byte 29 for both one-word and two-word rows.
std::string text_of(const Instruction& instruction) {
    Encoded encoded{};
    REQUIRE(encode(instruction, encoded));

    std::vector<std::uint8_t> bytes;
    bytes.reserve(static_cast<std::size_t>(encoded.count) * 4U);
    for (std::uint8_t index = 0; index < encoded.count; ++index) {
        const std::uint32_t word = encoded.words[index];
        bytes.push_back(static_cast<std::uint8_t>(word & 0xFFU));
        bytes.push_back(static_cast<std::uint8_t>((word >> 8) & 0xFFU));
        bytes.push_back(static_cast<std::uint8_t>((word >> 16) & 0xFFU));
        bytes.push_back(static_cast<std::uint8_t>((word >> 24) & 0xFFU));
    }

    kr32::disassembler::Options options;
    const std::string listing = kr32::disassembler::disassemble(bytes, options);
    const std::size_t end = listing.find('\n');
    REQUIRE(end != std::string::npos);
    REQUIRE(end > 29U);
    return listing.substr(29, end - 29);
}

std::uint32_t first_word(const Instruction& instruction) {
    Encoded encoded{};
    REQUIRE(encode(instruction, encoded));
    return encoded.words[0];
}

} // namespace

TEST_CASE("the word store family disassembles destination-first") {
    // The §12 golden row: the encoding is unchanged (L is set, as the assembler
    // always does for a memory instruction), and the text now puts the memory
    // destination first.
    const Instruction word = make(0x02, 6, 7, 2, false, true);
    CHECK(first_word(word) == 0x04CE'4800U);
    CHECK(text_of(word) == "STORE [R7], R6");

    CHECK(text_of(make(0x02, 4, 5, 3, false, false, 8)) ==
          "STORE [R5 + 8], R4");
    CHECK(text_of(make(0x02, 4, 5, 3, false, false, -4)) ==
          "STORE [R5 - 4], R4");
    CHECK(text_of(make(0x02, 2, 1, 3, true, false, 0, 0x1000)) ==
          "STORE [R1 + 0x00001000], R2");
    CHECK(text_of(make(0x02, 3, 0, 6, false, false, 16)) ==
          "STORE [PC + 16], R3");
    CHECK(text_of(make(0x07, 2, 0, 4, false, false, 12)) ==
          "STORE8 [SP + 12], R2");
    CHECK(text_of(make(0x08, 1, 0, 5, false, false, 0x0100)) ==
          "STORE16 [0x00000100], R1");
}

TEST_CASE("indexed stores and the atomic store-conditional are destination-first") {
    CHECK(text_of(make(0x11, 4, 1, 2, false, false, 8)) ==
          "STOREX [R1 + R2 + 8], R4");
    CHECK(text_of(make(0x16, 9, 3, 4)) == "STORE8X [R3 + R4], R9");
    CHECK(text_of(make(0x17, 7, 5, 6, false, false, -4)) ==
          "STORE16X [R5 + R6 - 4], R7");
    CHECK(text_of(make(0x47, 6, 2, 2)) == "SC [R2], R6");

    // Loads keep the destination register first, including the load-linked pair.
    CHECK(text_of(make(0x46, 1, 2, 2)) == "LL R1, [R2]");
    CHECK(text_of(make(0x48, 0, 0, 0)) == "FENCE");
    CHECK(text_of(make(0x01, 4, 5, 3, false, false, 8)) ==
          "LOAD R4, [R5 + 8]");
}

TEST_CASE("the FP and tile stores are destination-first") {
    CHECK(text_of(make(0x51, 0, 2, 2)) == "FSTORE.W [R2], F0");
    CHECK(text_of(make(0x51, 1, 3, 3, false, true, 4)) ==
          "FSTORE.D [R3 + 4], F1");
    CHECK(text_of(make(0x53, 0, 1, 2)) == "MSTORE [R1], T0");
    CHECK(text_of(make(0x53, 3, 1, 2, false, true)) == "VSTORE [R1], T3");
    CHECK(text_of(make(0x53, 2, 5, 2, true, false, 0, 0x10)) ==
          "MSTORE [R5], T2, #0x00000010");

    // The loads and tile loads they pair with are unchanged.
    CHECK(text_of(make(0x50, 0, 2, 2)) == "FLOAD.W F0, [R2]");
    CHECK(text_of(make(0x52, 2, 5, 2)) == "MLOAD T2, [R5]");
    CHECK(text_of(make(0x52, 4, 5, 2, false, true)) == "VLOAD T4, [R5]");
    CHECK(text_of(make(0x52, 1, 5, 2, true, false, 0, 0x10)) ==
          "MLOAD T1, [R5], #0x00000010");
}

TEST_CASE("no store row keeps the old register-first order") {
    const std::vector<Instruction> stores = {
        make(0x02, 6, 7, 2),
        make(0x02, 4, 5, 3, false, false, 8),
        make(0x07, 2, 0, 4, false, false, 12),
        make(0x08, 1, 0, 5, false, false, 0x0100),
        make(0x11, 4, 1, 2, false, false, 8),
        make(0x16, 9, 3, 4),
        make(0x17, 7, 5, 6, false, false, -4),
        make(0x47, 6, 2, 2),
        make(0x51, 0, 2, 2),
        make(0x51, 1, 3, 3, false, true, 4),
        make(0x53, 0, 1, 2),
        make(0x53, 3, 1, 2, false, true),
        make(0x53, 2, 5, 2, true, false, 0, 0x10),
    };
    for (const Instruction& store : stores) {
        const std::string text = text_of(store);
        INFO(text);
        const std::size_t first_space = text.find(' ');
        REQUIRE(first_space != std::string::npos);
        // In destination-first text the first operand opens with `[`, so the
        // old `MNEMONIC Rn, [` shape cannot appear.
        CHECK(text[first_space + 1] == '[');
        CHECK(text.find(", [") == std::string::npos);
    }
}
