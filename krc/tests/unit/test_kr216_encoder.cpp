#include "doctest.h"
#include "asm/kr216_encoder.h"

using namespace krc::asmkr216;

TEST_CASE("kr216 Register class emits the ISA bytes") {
    Encoding out;
    std::string error;

    REQUIRE(encode_ld_immediate(2, 0x1234, out, error));
    CHECK(out.size == 3);
    CHECK(out.bytes[0] == 0x52);
    CHECK(out.bytes[1] == 0x34);
    CHECK(out.bytes[2] == 0x12);

    REQUIRE(encode_ld_absolute(2, 0x4000, out, error));
    CHECK(out.bytes[0] == 0x62);
    CHECK(out.bytes[1] == 0x00);
    CHECK(out.bytes[2] == 0x40);

    REQUIRE(encode_st_absolute(2, 0xFF00, out, error));
    CHECK(out.bytes[0] == 0xE2);
    CHECK(out.bytes[1] == 0x00);
    CHECK(out.bytes[2] == 0xFF);
}

TEST_CASE("kr216 Register class rejects a register outside 0-15") {
    Encoding out;
    std::string error;
    CHECK_FALSE(encode_ld_immediate(16, 0, out, error));
    CHECK(error.find("out of range") != std::string::npos);
}TEST_CASE("kr216 Short class emits the ISA bytes") {
    Encoding out;
    std::string error;
    REQUIRE(encode_push_register(3, out, error));
    CHECK(out.size == 1); CHECK(out.bytes[0] == 0x03);
    REQUIRE(encode_pop_register(4, out, error)); CHECK(out.bytes[0] == 0x14);
    REQUIRE(encode_inc_register(2, out, error)); CHECK(out.bytes[0] == 0x22);
    REQUIRE(encode_dec_register(2, out, error)); CHECK(out.bytes[0] == 0x32);
    REQUIRE(encode_call_register(5, out, error)); CHECK(out.bytes[0] == 0x45);
    REQUIRE(encode_system(0x70, out, error)); CHECK(out.bytes[0] == 0x70);
    REQUIRE(encode_system(0x78, out, error)); CHECK(out.bytes[0] == 0x78);
    CHECK_FALSE(encode_system(0x79, out, error));
    CHECK_FALSE(encode_push_register(16, out, error));
}
TEST_CASE("kr216 Compact class emits the ISA bytes") {
    Encoding out;
    std::string error;
    REQUIRE(encode_compact(0, 2, 3, out, error));  // MOV r2, r3
    CHECK(out.size == 2); CHECK(out.bytes[0] == 0x80); CHECK(out.bytes[1] == 0x23);
    REQUIRE(encode_compact(1, 2, 3, out, error)); CHECK(out.bytes[0] == 0x81);
    REQUIRE(encode_compact(19, 2, 3, out, error)); CHECK(out.bytes[0] == 0x93);  // LD [r3]+
    REQUIRE(encode_compact(29, 2, 0, out, error)); CHECK(out.bytes[0] == 0x9D);  // NEG r2
    REQUIRE(encode_compact(31, 3, 0, out, error)); CHECK(out.bytes[0] == 0x9F);  // JMP r3
    CHECK_FALSE(encode_compact(32, 0, 0, out, error));
    CHECK_FALSE(encode_compact(0, 16, 0, out, error));

    REQUIRE(encode_branch(0, 6, out, error));  // BEQ +6
    CHECK(out.bytes[0] == 0xA0); CHECK(out.bytes[1] == 0x06);
    REQUIRE(encode_branch(15, -9, out, error));  // BRA -9
    CHECK(out.bytes[0] == 0xBF); CHECK(out.bytes[1] == 0xF7);
    REQUIRE(encode_branch(14, 0, out, error));  // AL
    CHECK(out.bytes[0] == 0xBC);
    CHECK_FALSE(encode_branch(0, 256, out, error));
}
TEST_CASE("kr216 Normal class emits the ISA bytes") {
    Encoding out;
    std::string error;
    REQUIRE(encode_normal_ld_d8(2, 3, 2, out, error));   // ld r2, [r3+2]
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xC0); CHECK(out.bytes[1] == 0x23); CHECK(out.bytes[2] == 0x02);
    REQUIRE(encode_normal_st_d8(2, 3, 2, out, error));   // st [r3+2], r2
    CHECK(out.bytes[0] == 0xC1); CHECK(out.bytes[1] == 0x23);
    REQUIRE(encode_normal_push_mask(0x0300, out, error)); // push #0x0300
    CHECK(out.bytes[0] == 0xD7); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x03);
    REQUIRE(encode_normal_pop_mask(0x0006, out, error));  // pop #0x0006
    CHECK(out.bytes[0] == 0xD8); CHECK(out.bytes[1] == 0x06);
    CHECK_FALSE(encode_normal_ld_d8(2, 3, 128, out, error));
    CHECK_FALSE(encode_normal_push_mask(0, out, error));
}
TEST_CASE("kr216 Normal class immediate, absolute jump and LEAVE") {
    Encoding out;
    std::string error;
    REQUIRE(encode_normal_add_imm8(2, 5, out, error));   // add r2, #5
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xC7); CHECK(out.bytes[1] == 0x20); CHECK(out.bytes[2] == 0x05);
    REQUIRE(encode_normal_sub_imm8(2, 5, out, error));   // sub r2, #5
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xC8); CHECK(out.bytes[1] == 0x20); CHECK(out.bytes[2] == 0x05);
    CHECK_FALSE(encode_normal_sub_imm8(2, 128, out, error));
    REQUIRE(encode_normal_jmp_absolute(0x0200, out));
    CHECK(out.bytes[0] == 0xCF); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x02);
    REQUIRE(encode_normal_leave(0x0300, out, error));
    CHECK(out.bytes[0] == 0xDC); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x03);
    REQUIRE(encode_normal_leave(0, out, error));
    CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x00);
    CHECK_FALSE(encode_normal_add_imm8(2, 128, out, error));
}
TEST_CASE("kr216 assembler accepts SUB with an immediate") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("sub r2, #5", out, error));
    CHECK(out.size == 3);
    CHECK(out.bytes[0] == 0xC8);
    CHECK(out.bytes[1] == 0x20);
    CHECK(out.bytes[2] == 0x05);
    CHECK_FALSE(assemble_line("sub r2, #128", out, error));
}

TEST_CASE("kr216 .text.* sections keep their own code") {
    const std::string source =
        ".section .text.first\n"
        ".global first\n"
        "first:\n"
        "  ld r2, #1\n"
        "  beq first\n"
        ".section .text.second\n"
        ".global second\n"
        "second:\n"
        "  ld r2, #2\n"
        "  ret\n";
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text(source, program, error));
    REQUIRE(program.bytes.empty());
    REQUIRE(program.data_sections.size() == 2);
    CHECK(program.data_sections[0].name == ".text.first");
    CHECK(program.data_sections[0].type == 1);
    CHECK(program.data_sections[0].bytes.size() == 5);
    CHECK(program.data_sections[1].name == ".text.second");
    CHECK(program.data_sections[1].type == 1);
    CHECK(program.data_sections[1].bytes.size() == 4);
}

TEST_CASE("kr216 .align raises the section's recorded alignment") {
    const std::string source =
        ".data\n"
        ".byte 1\n"
        ".align 8\n"
        "wide:\n"
        ".space 8\n";
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text(source, program, error));
    REQUIRE(program.data_sections.size() == 1);
    // The section record claims the strictest boundary its contents were padded
    // to, which is what the linker aligns the merged section base to.
    CHECK(program.data_sections[0].alignment == 8);
    REQUIRE(program.data_sections[0].labels.size() == 1);
    CHECK(program.data_sections[0].labels[0].second == 8);
    CHECK(program.data_sections[0].bytes.size() == 16);
}

TEST_CASE("kr216 Normal class compare, SXTB, absolute CALL and shifts") {
    Encoding out;
    std::string error;
    REQUIRE(encode_normal_cmp_imm8(2, 5, out, error));   // cmp r2, #5
    CHECK(out.bytes[0] == 0xCA); CHECK(out.bytes[1] == 0x20); CHECK(out.bytes[2] == 0x05);
    REQUIRE(encode_normal_sxtb(2, out, error));          // sxtb r2
    CHECK(out.bytes[0] == 0xDB); CHECK(out.bytes[1] == 0x20); CHECK(out.bytes[2] == 0x00);
    REQUIRE(encode_normal_call_absolute(0x0300, out));   // call 0x0300
    CHECK(out.bytes[0] == 0xD0); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x03);
    REQUIRE(encode_normal_shift_imm(0, 2, 1, out, error));  // shl r2, #1
    CHECK(out.bytes[0] == 0xD4); CHECK(out.bytes[1] == 0x20); CHECK(out.bytes[2] == 0x01);
    REQUIRE(encode_normal_shift_imm(2, 2, 1, out, error));
    CHECK(out.bytes[0] == 0xD6);
    CHECK_FALSE(encode_normal_shift_imm(3, 2, 1, out, error));
    CHECK_FALSE(encode_normal_shift_imm(0, 2, 32, out, error));
}
TEST_CASE("kr216 F0 emits the canonical form") {
    Encoding out;
    std::string error;
    REQUIRE(encode_f0(0x00, 0x02, 0x03, nullptr, 0, out, error));  // mov r2, r3
    CHECK(out.size == 4); CHECK(out.bytes[0] == 0xF0); CHECK(out.bytes[1] == 0x00);
    CHECK(out.bytes[2] == 0x02); CHECK(out.bytes[3] == 0x03);

    const std::uint8_t imm[] = {0x05, 0x00};
    REQUIRE(encode_f0(0x01, 0x02, 0x10, imm, 2, out, error));      // add r2, #5
    CHECK(out.size == 6); CHECK(out.bytes[3] == 0x10); CHECK(out.bytes[4] == 0x05);

    const std::uint8_t disp[] = {0x02};
    REQUIRE(encode_f0(0x0E, 0x02, 0x53, disp, 1, out, error));     // ld r2, [r3+2]
    CHECK(out.size == 5); CHECK(out.bytes[2] == 0x02); CHECK(out.bytes[3] == 0x53);
    CHECK(out.bytes[4] == 0x02);

    CHECK_FALSE(encode_f0(0x1B, 0x00, 0x00, nullptr, 0, out, error));
    CHECK_FALSE(encode_f0(0x00, 0x70, 0x00, nullptr, 0, out, error));
}
TEST_CASE("kr216 F3 FP register ops and F7 ENTER") {
    Encoding out;
    std::string error;
    REQUIRE(encode_f3(0, 0, 1, out, error));   // fadd f0, f1 (FADD is opcode 0)
    CHECK(out.size == 2); CHECK(out.bytes[0] == 0xF3); CHECK(out.bytes[1] == 0x01);
    REQUIRE(encode_f3(8, 0, 1, out, error));   // fcmp f0, f1
    CHECK(out.bytes[1] == 0x81);
    REQUIRE(encode_f3(9, 1, 0, out, error));   // frnd f1
    CHECK(out.bytes[1] == 0x94);
    CHECK_FALSE(encode_f3(4, 0, 1, out, error));  // FNEG with Fs set
    CHECK_FALSE(encode_f3(1, 4, 0, out, error));  // f4

    REQUIRE(encode_f7_enter(8, 0x0300, out, error));
    CHECK(out.size == 4); CHECK(out.bytes[0] == 0xF7); CHECK(out.bytes[1] == 8);
    CHECK(out.bytes[2] == 0x00); CHECK(out.bytes[3] == 0x03);
    REQUIRE(encode_f7_enter(8, 0, out, error));
    CHECK(out.bytes[2] == 0x00); CHECK(out.bytes[3] == 0x00);
    CHECK_FALSE(encode_f7_enter(7, 0x0300, out, error));
}
TEST_CASE("kr216 F1 long-integer forms") {
    Encoding out;
    std::string error;
    REQUIRE(encode_f1(0, 2, 0x4000, out, error));  // ldbu r2, [0x4000]
    CHECK(out.size == 4); CHECK(out.bytes[0] == 0xF1); CHECK(out.bytes[1] == 0x02);
    CHECK(out.bytes[2] == 0x00); CHECK(out.bytes[3] == 0x40);
    REQUIRE(encode_f1(2, 3, 0xFF00, out, error));  // stb [0xFF00], r3
    CHECK(out.bytes[1] == 0x23); CHECK(out.bytes[3] == 0xFF);
    REQUIRE(encode_f1(4, 2, 6, out, error));       // lea r2, [sp+6]
    CHECK(out.bytes[1] == 0x42); CHECK(out.bytes[2] == 0x06); CHECK(out.bytes[3] == 0x00);
    CHECK_FALSE(encode_f1(5, 0, 0, out, error));
    CHECK_FALSE(encode_f1(0, 16, 0, out, error));
}
TEST_CASE("kr216 F6 FP stack and F8 wide ENTER") {
    Encoding out;
    std::string error;
    REQUIRE(encode_f6(0, 1, out, error));  // fpush f1
    CHECK(out.size == 2); CHECK(out.bytes[0] == 0xF6); CHECK(out.bytes[1] == 0x01);
    REQUIRE(encode_f6(1, 1, out, error));  // fpop f1
    CHECK(out.bytes[1] == 0x05);
    CHECK_FALSE(encode_f6(2, 0, out, error));
    CHECK_FALSE(encode_f6(0, 4, out, error));

    REQUIRE(encode_f8_enter(0x0102, 0x0300, out, error));
    CHECK(out.size == 5); CHECK(out.bytes[0] == 0xF8); CHECK(out.bytes[1] == 0x02);
    CHECK(out.bytes[2] == 0x01); CHECK(out.bytes[3] == 0x00); CHECK(out.bytes[4] == 0x03);
    CHECK_FALSE(encode_f8_enter(3, 0x0300, out, error));
}
TEST_CASE("kr216 F5 conversions") {
    Encoding out;
    std::string error;
    REQUIRE(encode_f5(0, 0, 2, out, error));  // i2f f0, r2
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xF5); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x20);
    REQUIRE(encode_f5(1, 0, 2, out, error));  // u2f
    CHECK(out.bytes[1] == 0x10);
    REQUIRE(encode_f5(2, 0, 2, out, error));  // f2i r2, f0
    CHECK(out.bytes[1] == 0x20);
    REQUIRE(encode_f5(3, 0, 2, out, error));  // f2u
    CHECK(out.bytes[1] == 0x30);
    CHECK_FALSE(encode_f5(4, 0, 2, out, error));
    CHECK_FALSE(encode_f5(0, 4, 2, out, error));
    CHECK_FALSE(encode_f5(0, 0, 16, out, error));
}
TEST_CASE("kr216 F4 FP load and store") {
    Encoding out;
    std::string error;
    REQUIRE(encode_f4(0, 0, 0, 2, 0, out, error));   // fld f0, [r2]
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xF4); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x20);
    REQUIRE(encode_f4(1, 0, 1, 2, 4, out, error));   // fst f0, [r2+4]
    CHECK(out.size == 4); CHECK(out.bytes[1] == 0x11); CHECK(out.bytes[2] == 0x20); CHECK(out.bytes[3] == 0x04);
    REQUIRE(encode_f4(2, 1, 2, 3, 0, out, error));   // flds f1, [r3]+
    CHECK(out.size == 3); CHECK(out.bytes[1] == 0x26); CHECK(out.bytes[2] == 0x30);
    CHECK_FALSE(encode_f4(4, 0, 0, 2, 0, out, error));
    CHECK_FALSE(encode_f4(0, 4, 0, 2, 0, out, error));
    CHECK_FALSE(encode_f4(0, 0, 4, 2, 0, out, error));
    CHECK_FALSE(encode_f4(0, 0, 1, 2, 200, out, error));
    CHECK_FALSE(encode_f7_enter(8, 0x2000, out, error));
}
TEST_CASE("kr216 assembles the first forms") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("nop", out, error));              CHECK(out.bytes[0] == 0x71);
    REQUIRE(assemble_line("push r3", out, error));          CHECK(out.bytes[0] == 0x03);
    REQUIRE(assemble_line("mov r2, r3", out, error));       CHECK(out.bytes[0] == 0x80); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("ld r2, #0x1234", out, error));   CHECK(out.bytes[0] == 0x52); CHECK(out.bytes[1] == 0x34);
    REQUIRE(assemble_line("ld r2, [0x4000]", out, error));  CHECK(out.bytes[0] == 0x62); CHECK(out.bytes[2] == 0x40);
    CHECK_FALSE(assemble_line("bogus", out, error));
    CHECK_FALSE(assemble_line("push r16", out, error));
    CHECK_FALSE(assemble_line("ld r2, #70000", out, error));
}
TEST_CASE("kr216 assembles add, st and control transfer") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("add r2, r3", out, error));       CHECK(out.bytes[0] == 0x81); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("st [0x4000], r2", out, error));  CHECK(out.bytes[0] == 0xE2); CHECK(out.bytes[2] == 0x40);
    REQUIRE(assemble_line("jmp 0x0300", out, error));       CHECK(out.bytes[0] == 0xCF); CHECK(out.bytes[2] == 0x03);
    REQUIRE(assemble_line("call 0x0300", out, error));      CHECK(out.bytes[0] == 0xD0);
    CHECK_FALSE(assemble_line("st 0x4000, r2", out, error));
    CHECK_FALSE(assemble_line("jmp #5", out, error));
}
TEST_CASE("kr216 parser refuses operand shapes it does not implement") {
    Encoding out;
    std::string error;
    CHECK_FALSE(assemble_line("and r2, #5", out, error));
    CHECK_FALSE(assemble_line("", out, error));
}
TEST_CASE("kr216 assembles the displacement operands") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("ld r2, [r3+2]", out, error));
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xC0); CHECK(out.bytes[1] == 0x23); CHECK(out.bytes[2] == 0x02);
    REQUIRE(assemble_line("st [r3+2], r2", out, error));
    CHECK(out.bytes[0] == 0xC1); CHECK(out.bytes[1] == 0x23); CHECK(out.bytes[2] == 0x02);
    CHECK_FALSE(assemble_line("ld r2, [r3+300]", out, error));
}
TEST_CASE("kr216 assembles the indirect and auto-indexed loads") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("ld r2, [r3]", out, error));   CHECK(out.bytes[0] == 0x8E); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("ld r2, [r3]+", out, error));  CHECK(out.bytes[0] == 0x93); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("ld r2, -[r3]", out, error));  CHECK(out.bytes[0] == 0x98); CHECK(out.bytes[1] == 0x23);
    CHECK_FALSE(assemble_line("ld r2, [r16]", out, error));
}
TEST_CASE("kr216 assembles the indirect and auto-indexed stores") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("st [r3], r2", out, error));   CHECK(out.bytes[0] == 0x8F); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("st [r3]+, r2", out, error));  CHECK(out.bytes[0] == 0x94); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("st -[r3], r2", out, error));  CHECK(out.bytes[0] == 0x99); CHECK(out.bytes[1] == 0x23);
    CHECK_FALSE(assemble_line("st [r3], r16", out, error));
}
TEST_CASE("kr216 assembles the ALU register and immediate forms") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("add r2, #5", out, error));    CHECK(out.bytes[0] == 0xC7); CHECK(out.bytes[2] == 0x05);
    REQUIRE(assemble_line("cmp r2, #5", out, error));    CHECK(out.bytes[0] == 0xCA);
    REQUIRE(assemble_line("sub r2, r3", out, error));    CHECK(out.bytes[0] == 0x83);
    REQUIRE(assemble_line("and r2, r3", out, error));    CHECK(out.bytes[0] == 0x85);
    REQUIRE(assemble_line("or r2, r3", out, error));     CHECK(out.bytes[0] == 0x86);
    REQUIRE(assemble_line("xor r2, r3", out, error));    CHECK(out.bytes[0] == 0x87);
    REQUIRE(assemble_line("cmp r2, r3", out, error));    CHECK(out.bytes[0] == 0x88);
    CHECK_FALSE(assemble_line("and r2, #5", out, error));
}
TEST_CASE("kr216 assembles mask pushes, neg/not and shifts") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("push #0x0300", out, error));  CHECK(out.bytes[0] == 0xD7); CHECK(out.bytes[2] == 0x03);
    REQUIRE(assemble_line("pop #0x0006", out, error));   CHECK(out.bytes[0] == 0xD8); CHECK(out.bytes[1] == 0x06);
    REQUIRE(assemble_line("neg r2", out, error));        CHECK(out.bytes[0] == 0x9D); CHECK(out.bytes[1] == 0x20);
    REQUIRE(assemble_line("not r2", out, error));        CHECK(out.bytes[0] == 0x9E);
    REQUIRE(assemble_line("shl r2, #1", out, error));    CHECK(out.bytes[0] == 0xD4); CHECK(out.bytes[2] == 0x01);
    REQUIRE(assemble_line("sar r2, #2", out, error));    CHECK(out.bytes[0] == 0xD6); CHECK(out.bytes[2] == 0x02);
    CHECK_FALSE(assemble_line("shl r2, #16", out, error));
}
TEST_CASE("kr216 assembles enter/leave and the register jumps") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("enter #8, #0x0300", out, error));
    CHECK(out.size == 4); CHECK(out.bytes[0] == 0xF7); CHECK(out.bytes[1] == 8); CHECK(out.bytes[3] == 0x03);
    REQUIRE(assemble_line("enter #8, #0", out, error));
    CHECK(out.size == 4); CHECK(out.bytes[2] == 0x00); CHECK(out.bytes[3] == 0x00);
    REQUIRE(assemble_line("enter #300, #0", out, error));
    CHECK(out.size == 5); CHECK(out.bytes[0] == 0xF8);
    REQUIRE(assemble_line("leave #0x0300", out, error));
    CHECK(out.bytes[0] == 0xDC); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x03);
    REQUIRE(assemble_line("leave #0", out, error));
    CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x00);
    REQUIRE(assemble_line("jmp r3", out, error));   CHECK(out.bytes[0] == 0x9F); CHECK(out.bytes[1] == 0x30);
    REQUIRE(assemble_line("call r5", out, error));  CHECK(out.bytes[0] == 0x45);
    CHECK_FALSE(assemble_line("enter #7, #0x0300", out, error));
}
TEST_CASE("kr216 assembles the branches") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("beq +6", out, error));   CHECK(out.bytes[0] == 0xA0); CHECK(out.bytes[1] == 0x06);
    REQUIRE(assemble_line("bra -9", out, error));   CHECK(out.bytes[0] == 0xBF); CHECK(out.bytes[1] == 0xF7);
    REQUIRE(assemble_line("bne -2", out, error));   CHECK(out.bytes[0] == 0xA3); CHECK(out.bytes[1] == 0xFE);  // disp bit 8 sets byte 0 bit 0
    REQUIRE(assemble_line("bal +4", out, error));   CHECK(out.bytes[0] == 0xBC);
    CHECK_FALSE(assemble_line("beq +256", out, error));
}
TEST_CASE("kr216 assembles byte accesses, carry arithmetic and division") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("ldbu r2, [r3]", out, error));
    CHECK(out.bytes[0] == 0x90); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("ldbs r2, [r3]", out, error));
    CHECK(out.bytes[0] == 0x91);
    REQUIRE(assemble_line("stb [r3], r2", out, error));
    CHECK(out.bytes[0] == 0x92); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("ldbu r2, [r3+1]", out, error));
    CHECK(out.bytes[0] == 0xC2); CHECK(out.bytes[1] == 0x23); CHECK(out.bytes[2] == 0x01);
    REQUIRE(assemble_line("stb [r3+1], r2", out, error));
    CHECK(out.bytes[0] == 0xC4);
    REQUIRE(assemble_line("addc r2, r3", out, error));
    CHECK(out.bytes[0] == 0x82);
    REQUIRE(assemble_line("subb r2, r3", out, error));
    CHECK(out.bytes[0] == 0x84);
    REQUIRE(assemble_line("mul r2, r3", out, error));
    CHECK(out.bytes[0] == 0x89); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("div r2, r3", out, error));
    CHECK(out.size == 2); CHECK(out.bytes[0] == 0xD9); CHECK(out.bytes[1] == 0x23);
    REQUIRE(assemble_line("divs r2, r3", out, error));
    CHECK(out.bytes[0] == 0xDA);
    REQUIRE(assemble_line("shl r2, r3", out, error));
    CHECK(out.bytes[0] == 0x8B);
}

TEST_CASE("kr216 assembles the FP mnemonics") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("fadd f0, f1", out, error));  CHECK(out.bytes[0] == 0xF3); CHECK(out.bytes[1] == 0x01);
    REQUIRE(assemble_line("fcmp f0, f1", out, error));  CHECK(out.bytes[1] == 0x81);
    REQUIRE(assemble_line("fmov f2, f3", out, error));  CHECK(out.bytes[1] == 0x7B);
    REQUIRE(assemble_line("frnd f1", out, error));      CHECK(out.bytes[1] == 0x94);
    REQUIRE(assemble_line("fpush f1", out, error));     CHECK(out.bytes[0] == 0xF6); CHECK(out.bytes[1] == 0x01);
    REQUIRE(assemble_line("i2f f0, r2", out, error));   CHECK(out.bytes[0] == 0xF5); CHECK(out.bytes[2] == 0x20);
    REQUIRE(assemble_line("f2i r2, f0", out, error));   CHECK(out.bytes[1] == 0x20);
    CHECK_FALSE(assemble_line("fadd f0, f4", out, error));
}
TEST_CASE("kr216 assembles the FP loads and stores") {
    Encoding out;
    std::string error;
    REQUIRE(assemble_line("fld f0, [r2]", out, error));
    CHECK(out.size == 3); CHECK(out.bytes[0] == 0xF4); CHECK(out.bytes[1] == 0x00); CHECK(out.bytes[2] == 0x20);
    REQUIRE(assemble_line("fst f0, [r2+4]", out, error));
    CHECK(out.size == 4); CHECK(out.bytes[1] == 0x11); CHECK(out.bytes[3] == 0x04);
    REQUIRE(assemble_line("flds f1, [r3]+", out, error));  CHECK(out.bytes[1] == 0x26); CHECK(out.bytes[2] == 0x30);
    REQUIRE(assemble_line("fsts f1, -[r3]", out, error));  CHECK(out.bytes[1] == 0x37);
    CHECK_FALSE(assemble_line("fld f4, [r2]", out, error));
}
TEST_CASE("kr216 assembles a multi-line source with labels and directives") {
    AssembledProgram program;
    std::string error;
    const char* source =
        "; a two-instruction program\n"
        "start:\n"
        "    ld r2, #42     ; exit status\n"
        "    sys\n"
        "table:\n"
        "    .byte 1, 2\n"
        "    .word 0x1234\n";
    REQUIRE(assemble_text(source, program, error));
    REQUIRE(program.bytes.size() == 3 + 1 + 2 + 2);
    CHECK(program.bytes[0] == 0x52);
    CHECK(program.bytes[3] == 0x73);
    REQUIRE(program.labels.size() == 2);
    CHECK(program.labels[0].first == "start");
    CHECK(program.labels[0].second == 0);
    CHECK(program.labels[1].first == "table");
    CHECK(program.labels[1].second == 4);
    CHECK(program.bytes[4] == 1);
    CHECK(program.bytes[6] == 0x34);
    CHECK(program.bytes[7] == 0x12);
    CHECK_FALSE(assemble_text(".section .bogus", program, error));
}
TEST_CASE("kr216 refuses a duplicate label") {
    AssembledProgram program;
    std::string error;
    CHECK_FALSE(assemble_text("a:\n a:\n nop\n", program, error));
    CHECK(error.find("duplicate") != std::string::npos);
}

TEST_CASE("kr216 refuses an immediate operand on absolute jmp") {
    Encoding out;
    std::string error;
    CHECK_FALSE(assemble_line("jmp #5", out, error));
    CHECK(error.find("malformed") != std::string::npos);
    CHECK(error.find("label") != std::string::npos);
}

TEST_CASE("kr216 reports an undefined label in an absolute jump") {
    AssembledProgram program;
    std::string error;
    CHECK_FALSE(assemble_text("jmp missing\n", program, error));
    CHECK(error.find("undefined label 'missing'") != std::string::npos);
}

TEST_CASE("kr216 resolves a forward call label") {
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text("call done\nnop\ndone:\n", program, error));
    REQUIRE(program.bytes.size() == 4);
    CHECK(program.bytes[0] == 0xD0);
    CHECK(program.bytes[1] == 0x04);
    CHECK(program.bytes[2] == 0x00);
    CHECK(program.bytes[3] == 0x71);
}

TEST_CASE("kr216 resolves a local call label after other code") {
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text("_start:\ncall helper\nnop\nhelper:\nret\n", program, error));
    REQUIRE(program.bytes.size() == 5);
    CHECK(program.bytes[0] == 0xD0);
    CHECK(program.bytes[1] == 0x04);
    CHECK(program.bytes[2] == 0x00);
}

TEST_CASE("kr216 resolves a branch label relative to the next instruction") {
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text("bra done\nnop\ndone:\nret\n", program, error));
    REQUIRE(program.bytes.size() == 4);
    CHECK(program.bytes[0] == 0xBE);
    CHECK(program.bytes[1] == 0x01);
    CHECK(program.bytes[2] == 0x71);
}

TEST_CASE("kr216 relaxes a conditional branch it cannot reach") {
    AssembledProgram program;
    std::string error;
    // 5-byte relaxed branch, then 300 bytes of space, so `far` lands at 305.
    REQUIRE(assemble_text("bne far\n.space 300\nfar:\nret\n", program, error));
    REQUIRE(program.bytes.size() == 306);
    CHECK(program.bytes[0] == 0xA0);  // BNE inverted to BEQ over the JMP
    CHECK(program.bytes[1] == 0x03);
    CHECK(program.bytes[2] == 0xCF);  // JMP addr16
    CHECK(program.bytes[3] == 0x31);
    CHECK(program.bytes[4] == 0x01);
}

TEST_CASE("kr216 relaxes an unconditional branch into an absolute jump") {
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text("bra far\n.space 300\nfar:\nret\n", program, error));
    REQUIRE(program.bytes.size() == 304);
    CHECK(program.bytes[0] == 0xCF);  // BRA becomes JMP addr16
    CHECK(program.bytes[1] == 0x2F);
    CHECK(program.bytes[2] == 0x01);
}

TEST_CASE("kr216 keeps a branch that fits at two bytes") {
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text("bne near\nnop\nnear:\nret\n", program, error));
    REQUIRE(program.bytes.size() == 4);
    CHECK(program.bytes[0] == 0xA2);  // BNE, disp9 = +1
    CHECK(program.bytes[1] == 0x01);
}

TEST_CASE("kr216 accepts CRLF assembly input") {
    AssembledProgram program;
    std::string error;
    REQUIRE(assemble_text("nop\r\nret\r\n", program, error));
    REQUIRE(program.bytes.size() == 2);
    CHECK(program.bytes[0] == 0x71);
    CHECK(program.bytes[1] == 0x70);
}

TEST_CASE("kr216 records global labels and accepts the text section") {
    AssembledProgram program;
    std::string error;
    const char* source =
        ".text\n"
        ".global _start\n"
        "_start:\n"
        "    call helper\n"
        "    nop\n"
        "helper:\n"
        "    ret\n";
    REQUIRE(assemble_text(source, program, error));
    REQUIRE(program.globals.size() == 1);
    CHECK(program.globals[0] == "_start");
    REQUIRE(program.labels.size() == 2);
    CHECK(program.labels[0].first == "_start");
    CHECK(program.labels[1].first == "helper");
    CHECK(program.labels[1].second == 4);
}
