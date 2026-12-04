// The disassembler's address-aware rendering and the structured operands the debugger
// resolves without parsing the text.
//
// The executor decodes without an address and keeps a branch's relative displacement;
// a caller that knows where the instruction lives (the disassembly command, `--dump
// disassembly`, the debugger adapter) passes the address and gets the absolute target.
// The structured fields are what the shared `instruction_comment` resolver consumes:
// a control-flow target or absolute address selects a function/global name, and a
// frame slot selects a debug variable.

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>

#include "kr216/encoding.h"

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

kr216::Instruction decode(std::initializer_list<std::uint8_t> bytes,
                          std::optional<std::uint32_t> address = std::nullopt) {
    std::uint8_t buffer[6] = {};
    std::size_t size = 0;
    for (const std::uint8_t byte : bytes) buffer[size++] = byte;
    kr216::Instruction instruction;
    const kr216::DecodeStatus status = kr216::decode(buffer, size, instruction, address);
    check(status == kr216::DecodeStatus::Ok, "the vector decodes");
    return instruction;
}

void expect_text(const char* what, std::initializer_list<std::uint8_t> bytes,
                 std::optional<std::uint32_t> address, const char* expected) {
    const kr216::Instruction instruction = decode(bytes, address);
    const std::string text = kr216::disassemble(instruction);
    if (text != expected) {
        std::fprintf(stderr, "FAIL %s: disassembled as \"%s\", expected \"%s\"\n", what,
                     text.c_str(), expected);
        ++failures;
    }
}

}  // namespace

int main() {
    // 1. Without an address a branch keeps its relative displacement, in hex.
    expect_text("beq relative", {0xA0, 0x06}, std::nullopt, "beq +0x6");
    expect_text("bra relative", {0xBF, 0xF7}, std::nullopt, "bra -0x9");
    expect_text("call relative", {0xBC, 0x06}, std::nullopt, "call +0x6");

    // 2. With the instruction address the operand is the absolute target:
    //    address + length + displacement, wrapping in the 16-bit address space.
    expect_text("beq resolved", {0xA0, 0x06}, 0x0200U, "beq 0x0208");
    expect_text("bra resolved", {0xBF, 0xF7}, 0x0200U, "bra 0x01F9");
    expect_text("call resolved", {0xBC, 0x06}, 0x0400U, "call 0x0408");
    expect_text("beq wraps the address space", {0xA0, 0x06}, 0xFFFEU, "beq 0x0006");

    {
        // The relative operand keeps the displacement the executor applies; the
        // absolute target is a separate field, so decoding with an address cannot
        // change execution.
        const kr216::Instruction branch = decode({0xA0, 0x06}, 0x0200U);
        check(branch.b.kind == kr216::OperandKind::Relative, "the branch operand stays relative");
        check(branch.b.value == 6, "the relative displacement is untouched");
        check(branch.has_target, "the branch has a resolved target");
        check(branch.target == 0x0208U, "the resolved target is address + length + displacement");
    }

    // 3. An absolute jump or call names its target whether or not the caller knows
    //    the instruction's address.
    for (const std::optional<std::uint32_t> address : {std::optional<std::uint32_t>{},
                                                       std::optional<std::uint32_t>{0x0100U}}) {
        expect_text("call absolute", {0xD0, 0x00, 0x02}, address, "call 0x0200");
        expect_text("jmp absolute", {0xCF, 0x00, 0x02}, address, "jmp 0x0200");
        const kr216::Instruction call = decode({0xD0, 0x00, 0x02}, address);
        check(call.has_target, "an absolute call has a target");
        check(call.target == 0x0200U, "the absolute call target is the encoded address");
    }
    // The generic jump/call form's mode-1 operand is absolute too.
    {
        const kr216::Instruction call = decode({0xF0, 0x1A, 0x10, 0x00, 0x00, 0x03});
        check(call.has_target, "a generic absolute call has a target");
        check(call.target == 0x0300U, "the generic call target is the encoded address");
    }

    // 4. An absolute address operand is a constant for the global-symbol lookup.
    {
        const kr216::Instruction load = decode({0x66, 0x00, 0x40});
        check(load.has_constant, "an absolute load has a constant address");
        check(load.constant == 0x4000U, "the absolute load address is the constant");
        check(!load.has_target, "a data address is not a branch target");
        const kr216::Instruction store = decode({0xE6, 0x00, 0x40});
        check(store.has_constant && store.constant == 0x4000U,
              "an absolute store has a constant address");
        const kr216::Instruction immediate = decode({0x52, 0x34, 0x12});
        check(immediate.has_constant, "a 16-bit literal is a constant");
        check(immediate.constant == 0x1234U, "the literal is the constant");
        const kr216::Instruction long_load = decode({0xF1, 0x02, 0x00, 0x40});
        check(long_load.has_constant && long_load.constant == 0x4000U,
              "a long-integer absolute load has a constant address");
    }

    // 5. A load, store or LEA through FP or SP carries its base and displacement, so
    //    the debugger can map the slot onto a debug variable.
    {
        const kr216::Instruction sp = decode({0xC0, 0x4F, 0x03});  // ld r4, [sp+0x3]
        check(sp.has_frame_access, "an [sp+d8] load is a frame access");
        check(sp.frame_base == 15, "the frame access names SP");
        check(sp.frame_displacement == 3, "the frame displacement is the operand's");
        const kr216::Instruction fp = decode({0xC0, 0x4D, 0xFD});  // ld r4, [fp-0x3]
        check(fp.has_frame_access, "an [fp+d8] load is a frame access");
        check(fp.frame_base == 13, "the frame access names FP");
        check(fp.frame_displacement == -3, "a negative frame displacement is signed");
        const kr216::Instruction store = decode({0xC1, 0x5D, 0x04});  // st [fp+0x4], r5
        check(store.has_frame_access && store.frame_base == 13 &&
                  store.frame_displacement == 4,
              "an [fp+d8] store is a frame access");
        const kr216::Instruction lea = decode({0xF1, 0x42, 0x06, 0x00});  // lea r2, [sp+0x6]
        check(lea.has_frame_access && lea.frame_base == 15 && lea.frame_displacement == 6,
              "an [sp+d16] LEA is a frame access");
        const kr216::Instruction fld = decode({0xF4, 0x05, 0xF0, 0x08});  // fld f1, [sp+0x8]
        check(fld.has_frame_access && fld.frame_base == 15 && fld.frame_displacement == 8,
              "an FP load through SP is a frame access");
        const kr216::Instruction other = decode({0xC0, 0x45, 0x03});  // ld r4, [r5+0x3]
        check(!other.has_frame_access, "a general register base is not a frame access");
    }

    // 6. Signed immediates and displacements are hexadecimal, with an explicit sign.
    expect_text("signed immediate", {0xC5, 0x20, 0xFC}, std::nullopt, "ld r2, #-0x4");
    expect_text("signed ALU immediate", {0xC7, 0x20, 0xFB}, std::nullopt, "add r2, #-0x5");
    expect_text("negative displacement", {0xC0, 0x45, 0xFD}, std::nullopt,
                "ld r4, [r5-0x3]");
    expect_text("frame count", {0xF7, 0x7C, 0x00, 0x00}, std::nullopt,
                "enter #0x7C, #0");
    expect_text("shift count", {0xD4, 0x20, 0x03}, std::nullopt, "shl r2, #0x3");
    expect_text("mask", {0xF7, 0x08, 0x00, 0x03}, std::nullopt,
                "enter #0x8, #0x0300");

    if (failures != 0) {
        std::fprintf(stderr, "disasm_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("disasm_test: targets, constants and frame slots\n");
    return 0;
}
