// Register preservation across the kr232 trap machinery.
//
// kr232 keeps its callee-saved homes in general registers (the compiler allocates
// R9/R10 for them), so the machine's trap entry and IRET decide whether a value
// can stay in one across a SYS hypercall or an exception. ISA §11.3 is explicit:
// the 16-byte trap frame holds {previous EFP, faulting PC, flags, saved SP} and
// nothing else, and IRET restores only those. These cases pin that shape: every
// other general register must be exactly what the program left there.
//
// The machine-level contract is what the runtime asm is built on: syscall.s says
// "R8-R10 are callee-saved in this ABI and the trap saves only {EFP, PC, flags,
// SP}, so the stub preserves them itself", and the user-mode trampoline pushes
// them explicitly only because the guest kernel that handles SYSCALL may use them.

#include "harness.h"

#include <kr232/machine.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>

using kr232::Machine;
using kr232::Stop;

namespace {

// Writes a short instruction sequence at 0x1000. The encoding is the ISA's:
// `ld rN,#imm32` is 0x50|N followed by four little-endian bytes, `sys` is 0x73,
// `iret` is 0x77, and the compact `st [Rb],Ra` form is 0x8F, (Ra << 4) | Rb.
struct Program {
    explicit Program(std::uint32_t bytes = 0x10000) : machine(bytes) {
        machine.set_sp(0x8000);
    }

    void emit(std::initializer_list<std::uint8_t> bytes) {
        for (const std::uint8_t byte : bytes) {
            (void)machine.memory().write8(at_++, byte);
        }
    }

    void ld_imm(unsigned reg, std::uint32_t value) {
        emit({static_cast<std::uint8_t>(0x50u | reg)});
        for (int byte = 0; byte < 4; ++byte) {
            emit({static_cast<std::uint8_t>((value >> (8 * byte)) & 0xFFu)});
        }
    }

    void run(unsigned steps) {
        machine.set_pc(0x1000);
        for (unsigned step = 0; step < steps; ++step) {
            CHECK(machine.step().stop == Stop::Retired);
        }
    }

    Machine machine;

private:
    std::uint32_t at_ = 0x1000;
};

// IRETs into user mode at `user_pc`, leaving the machine there (the same setup
// test_machine.cpp uses: a frame at 0x6000, IRET at 0x1000, user RAM at
// 0x08000000).
void enter_user_mode(Machine& machine, std::uint32_t user_pc) {
    (void)machine.memory().write32(0x6000, 0x00000000);
    (void)machine.memory().write32(0x6004, 0x00000000);
    (void)machine.memory().write32(0x6008, user_pc);
    (void)machine.memory().write32(0x600C, 0x00000000);
    (void)machine.memory().write32(0x6010, 0x00000100);
    (void)machine.memory().write32(0x6014, 0x00000000);
    (void)machine.memory().write32(kr232::Machine::kTrapFrameCell, 0x6000);
    (void)machine.memory().write8(0x1000, 0x77);
    machine.set_pc(0x1000);
    (void)machine.step();
}

void check_preserved(const Machine& machine,
                     std::initializer_list<std::pair<unsigned, std::uint32_t>> regs) {
    for (const auto& [reg, value] : regs) {
        CHECK(machine.reg(reg) == value);
    }
}

}  // namespace

TEST_CASE(a_sys_hypercall_preserves_the_general_registers_it_does_not_answer_in) {
    // The documented SYS results are R2 (and R3 for the two-word time result); R7
    // is the call number. Everything else must survive because the trap frame
    // does not hold it. SYS 3 is time, whose answer moves R2/R3 only.
    Program program;
    program.ld_imm(4, 0x10203040);
    program.ld_imm(5, 0x50607080);
    program.ld_imm(6, 0x90A0B0C0);
    program.ld_imm(8, 0x11223344);
    program.ld_imm(9, 0x55667788);
    program.ld_imm(10, 0x99AABBCC);
    program.ld_imm(7, 3);
    program.emit({0x73});  // sys
    program.run(8);
    check_preserved(program.machine,
                    {{4, 0x10203040},
                     {5, 0x50607080},
                     {6, 0x90A0B0C0},
                     {8, 0x11223344},
                     {9, 0x55667788},
                     {10, 0x99AABBCC},
                     {7, 3}});
}

TEST_CASE(an_access_trap_preserves_every_general_register) {
    // `ld r3,#0xdeadbeef ; ld r2,#0 ; st [r2],r3`: the store to the null page
    // traps vector 4. The frame that goes on the stack carries control state only.
    Program program;
    program.ld_imm(3, 0xDEADBEEF);
    program.ld_imm(2, 0);
    program.emit({0x8F, static_cast<std::uint8_t>((3u << 4) | 2u)});  // st [r2],r3
    program.machine.set_pc(0x1000);
    program.run(2);  // the two loads retire
    const std::uint32_t store_pc = program.machine.pc();
    const std::uint32_t sp_before = program.machine.sp();
    const auto result = program.machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 4);
    check_preserved(program.machine,
                    {{2, 0},
                     {3, 0xDEADBEEF},
                     {4, 0},
                     {5, 0},
                     {6, 0},
                     {7, 0},
                     {8, 0},
                     {9, 0},
                     {10, 0}});
    // The trap frame is {previous cell, user R12, PC, flags, saved SP, pad}.
    std::uint32_t frame = 0;
    (void)program.machine.memory().read32(kr232::Machine::kTrapFrameCell, frame);
    CHECK(frame == sp_before - 24);
    std::uint32_t frame_r12 = 0;
    std::uint32_t frame_pc = 0;
    std::uint32_t frame_sp = 0;
    CHECK(program.machine.memory().read32(frame + 4, frame_r12) == kr232::Access::Ok);
    CHECK(program.machine.memory().read32(frame + 8, frame_pc) == kr232::Access::Ok);
    CHECK(program.machine.memory().read32(frame + 16, frame_sp) == kr232::Access::Ok);
    CHECK(frame_r12 == 0);
    CHECK(frame_pc == store_pc);
    CHECK(frame_sp == sp_before);
}

TEST_CASE(iret_restores_control_registers_and_preserves_the_general_registers) {
    // IRET restores {previous cell, R12, PC, flags, SP}; the other data
    // registers are not in the frame and so cannot be disturbed.
    Program program;
    program.ld_imm(8, 0x11223344);
    program.ld_imm(9, 0x55667788);
    program.ld_imm(10, 0x99AABBCC);
    program.emit({0x77});  // iret
    // Frame at 0x6000: previous cell 0, saved R12 0xCAFEBABE, return PC 0x2000,
    // flags 0, saved SP 0x7000.
    (void)program.machine.memory().write32(0x6000, 0x00000000);
    (void)program.machine.memory().write32(0x6004, 0xCAFEBABE);
    (void)program.machine.memory().write32(0x6008, 0x00002000);
    (void)program.machine.memory().write32(0x600C, 0x00000000);
    (void)program.machine.memory().write32(0x6010, 0x00007000);
    (void)program.machine.memory().write32(0x6014, 0x00000000);
    (void)program.machine.memory().write32(kr232::Machine::kTrapFrameCell, 0x6000);
    program.run(3);  // the three loads retire
    const auto result = program.machine.step();
    CHECK(result.stop == Stop::Retired);
    CHECK(result.jumped);
    check_preserved(program.machine,
                    {{8, 0x11223344}, {9, 0x55667788}, {10, 0x99AABBCC}});
    CHECK(program.machine.pc() == 0x2000);
    CHECK(program.machine.reg(15) == 0x7000);
    CHECK(program.machine.reg(12) == 0xCAFEBABE);
}

TEST_CASE(a_user_mode_syscall_trap_preserves_the_general_registers) {
    // SYSCALL is the one system instruction user mode may execute; it enters
    // vector 9 with the next PC saved. The frozen trampoline in
    // targets/kr232/runtime/syscall.s relies on the trap not carrying R8-R10, and
    // a kernel handler in guest code would rely on the same frame shape.
    Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    machine.set_reg(8, 0x11223344);
    machine.set_reg(9, 0x55667788);
    machine.set_reg(10, 0x99AABBCC);
    (void)machine.memory().write8(0x08000100, 0x79);  // syscall
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 9);
    CHECK(machine.kernel_mode());
    check_preserved(machine,
                    {{8, 0x11223344}, {9, 0x55667788}, {10, 0x99AABBCC}});
    std::uint32_t frame = 0;
    (void)machine.memory().read32(kr232::Machine::kTrapFrameCell, frame);
    CHECK(frame == 0x08000000u - 24u);
    std::uint32_t frame_r12 = 0;
    std::uint32_t frame_pc = 0;
    std::uint32_t frame_flags = 0;
    std::uint32_t frame_sp = 0;
    CHECK(machine.memory().read32(frame + 4, frame_r12) == kr232::Access::Ok);
    CHECK(machine.memory().read32(frame + 8, frame_pc) == kr232::Access::Ok);
    CHECK(machine.memory().read32(frame + 12, frame_flags) == kr232::Access::Ok);
    CHECK(machine.memory().read32(frame + 16, frame_sp) == kr232::Access::Ok);
    CHECK(frame_r12 == 0);
    CHECK(frame_pc == 0x08000101);  // the instruction after SYSCALL
    CHECK((frame_flags & 0x40u) == 0);  // K as it was: user
    CHECK(frame_sp == 0x00000100);
}
