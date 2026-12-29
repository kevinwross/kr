#include "harness.h"

#include "../../../krcm/tests/unit/display_parity_matrix.h"

#include <kr232/machine.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using kr232::Machine;
using kr232::Stop;

namespace {

// Process CPU time in milliseconds, so the sleep case can tell a host sleep
// (little CPU used) from a host spin (CPU time close to wall time).
double process_cpu_milliseconds() {
#if defined(_WIN32)
    FILETIME created {};
    FILETIME exited {};
    FILETIME kernel {};
    FILETIME user {};
    if (::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user) == 0) {
        return 0.0;
    }
    ULARGE_INTEGER kernel_ticks {};
    ULARGE_INTEGER user_ticks {};
    kernel_ticks.LowPart = kernel.dwLowDateTime;
    kernel_ticks.HighPart = kernel.dwHighDateTime;
    user_ticks.LowPart = user.dwLowDateTime;
    user_ticks.HighPart = user.dwHighDateTime;
    // FILETIME counts 100 ns units: 10,000 ticks per millisecond.
    return static_cast<double>(kernel_ticks.QuadPart + user_ticks.QuadPart) / 10000.0;
#else
    return static_cast<double>(std::clock()) * 1000.0 /
           static_cast<double>(CLOCKS_PER_SEC);
#endif
}

double wall_milliseconds(std::chrono::steady_clock::time_point start,
                         std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// Loads a byte sequence at 0x1000, which is inside kernel RAM, and points PC at
// it. Each test then steps a known number of instructions.
struct Program {
    Machine machine;

    // The default machine is 64 KiB: enough for the code page and a stack, and
    // too small to hold user RAM at 0x08000000. A test that writes there needs
    // the bigger size; `write8` answers Unmapped rather than pretending, and
    // `the_default_test_machine_cannot_address_user_ram` pins that.
    explicit Program(std::initializer_list<std::uint8_t> code,
                     std::uint32_t bytes = 0x10000)
        : machine(bytes) {
        std::uint32_t at = 0x1000;
        for (const std::uint8_t byte : code) {
            (void)machine.memory().write8(at++, byte);
        }
        // The reset SP is at the top of 256 MiB of RAM; a short test machine has
        // to put the stack inside it or every push traps.
        machine.set_sp(0x8000);
        machine.set_pc(0x1000);
    }

    void run(unsigned steps) {
        for (unsigned i = 0; i < steps; ++i) {
            const auto result = machine.step();
            CHECK(result.stop == Stop::Retired);
        }
    }
};

}  // namespace

TEST_CASE(reset_places_the_stack_and_the_kernel_bit) {
    Machine machine(0x10000);
    CHECK(machine.sp() == Machine::kResetSp);
    CHECK(machine.flag(6));   // K
    CHECK(!machine.flag(4));  // I
    CHECK(machine.reg(2) == 0);
}

TEST_CASE(a_machine_without_a_reset_vector_starts_at_the_vector_table) {
    // Short RAM cannot hold the reset word at 0x100, so reset keeps the default
    // entry at the vector table; the read32 failure must not move it.
    Machine machine(0x100);
    CHECK(machine.pc() == Machine::kResetWord + 4);
}

TEST_CASE(r0_and_r1_read_as_their_constants) {
    Machine machine(0x10000);
    CHECK(machine.reg(0) == 0);
    CHECK(machine.reg(1) == 1);
}

TEST_CASE(the_machine_exposes_the_display_and_its_input_to_a_front_end) {
    // The debugger adapter renders machine.display() and forwards input through it:
    // terminal page writes show up as shared-display cells, and keys, text and clicks
    // queue on the same display.
    Machine machine(0x10000);
    const std::uint32_t data = kr232::Devices::kBase + 8u * kr232::Devices::kPageSize;
    CHECK(machine.devices().write(data, 4, 'H') == kr232::DeviceResult::Ok);
    CHECK(machine.display().cell(0, 0).code == static_cast<std::uint16_t>('H'));
    CHECK(machine.display().cursor_col() == 1);

    machine.push_display_text("ok");
    CHECK(machine.display().get_key() == 'o');
    CHECK(machine.display().get_key() == 'k');

    machine.push_display_key(krcm::display::kKeyEnter);
    CHECK(machine.display().get_key() == krcm::display::kKeyEnter);

    machine.push_display_click(2, 3, krcm::display::kButtonLeft);
    krcm::display::Click click;
    CHECK(machine.display().take_click(click));
    CHECK(click.row == 2);
    CHECK(click.col == 3);
    CHECK(click.buttons == krcm::display::kButtonLeft);
}

TEST_CASE(instruction_cache_notices_code_changes) {
    // The execution cache stores the decoded instruction beside its bytes. A
    // guest that overwrites code must not keep executing the old decoding.
    Program program{0x52, 0x05, 0x00, 0x00, 0x00};
    program.run(1);
    CHECK(program.machine.reg(2) == 5);
    (void)program.machine.memory().write8(0x1001, 0x06);
    program.machine.set_pc(0x1000);
    program.run(1);
    CHECK(program.machine.reg(2) == 6);
}

TEST_CASE(writes_to_r0_and_r1_are_discarded) {    // ISA 2.1: R0 reads as 0 and R1 as 1, and a write to either is discarded.
    // `ld r0,#5 ; ld r1,#5` leaves both at their constants, so a program that
    // uses R0 as the zero base and R1 as a count cannot be corrupted by them.
    Program program{0x50, 0x05, 0x00, 0x00, 0x00, 0x51, 0x05, 0x00, 0x00, 0x00};
    program.run(2);
    CHECK(program.machine.reg(0) == 0);
    CHECK(program.machine.reg(1) == 1);
}

TEST_CASE(a_write_to_r0_through_set_reg_is_discarded) {
    Machine machine(0x10000);
    machine.set_reg(0, 0xDEADBEEFu);
    machine.set_reg(1, 0xDEADBEEFu);
    CHECK(machine.reg(0) == 0);
    CHECK(machine.reg(1) == 1);
}
TEST_CASE(load_immediate_then_add_registers) {
    // ld r2,#0x1234 ; ld r3,#0x10 ; add r2,r3
    Program program{0x52, 0x34, 0x12, 0x00, 0x00, 0x53, 0x10, 0x00, 0x00, 0x00, 0x81, 0x23};
    program.run(3);
    CHECK(program.machine.reg(2) == 0x1244);
}

TEST_CASE(subtraction_below_zero_sets_n_and_clears_carry) {
    // ld r2,#5 ; sub r2,#7  (Normal op 8, signed imm8)
    Program program{0x52, 0x05, 0x00, 0x00, 0x00, 0xC8, 0x20, 0x07};
    program.run(2);
    CHECK(program.machine.reg(2) == 0xFFFFFFFEu);
    CHECK(program.machine.flag(1));   // N
    CHECK(!program.machine.flag(0));  // Z
    CHECK(!program.machine.flag(2));  // C: a borrow happened
}

TEST_CASE(push_decrements_sp_and_pop_restores_it) {
    // ld r2,#0xAA ; push r2 ; pop r3
    Program program{0x52, 0xAA, 0x00, 0x00, 0x00, 0x02, 0x13};
    program.run(1);
    const std::uint32_t sp_before = program.machine.sp();
    program.run(1);
    CHECK(program.machine.sp() == sp_before - 4);
    std::uint32_t value = 0;
    CHECK(program.machine.memory().read32(program.machine.sp(), value) == kr232::Access::Ok);
    CHECK(value == 0xAA);
    program.run(1);
    CHECK(program.machine.reg(3) == 0xAA);
    CHECK(program.machine.sp() == sp_before);
}

TEST_CASE(call_pushes_the_return_address_and_ret_returns) {
    // call +1  (target 0x1004) ; nop ; ret
    Program program{0xD0, 0x01, 0x00, 0x71, 0x70};
    program.run(1);
    CHECK(program.machine.pc() == 0x1004);
    std::uint32_t saved = 0;
    CHECK(program.machine.memory().read32(program.machine.sp(), saved) == kr232::Access::Ok);
    CHECK(saved == 0x1003);
    program.run(1);
    CHECK(program.machine.pc() == 0x1003);
}

TEST_CASE(a_taken_branch_moves_pc_and_an_untaken_one_does_not) {
    // ld r2,#0 ; cmp r2,#0 ; beq +4 ; nop ; nop ; nop
    Program taken{0x52, 0x00, 0x00, 0x00, 0x00, 0xC9, 0x20, 0x00, 0xA0, 0x04, 0x71, 0x71, 0x71};
    taken.run(3);
    CHECK(taken.machine.pc() == 0x100E);

    // The same compare against 1 leaves the branch untaken.
    Program untaken{0x52, 0x01, 0x00, 0x00, 0x00, 0xC9, 0x20, 0x00, 0xA0, 0x04, 0x71, 0x71, 0x71};
    untaken.run(3);
    CHECK(untaken.machine.pc() == 0x100A);
}

TEST_CASE(byte_loads_zero_and_sign_extend) {
    // ld r3,#0x2000 ; ldbu r2,[r3] ; ldbs r4,[r3]
    Program program{0x53, 0x00, 0x20, 0x00, 0x00, 0x90, 0x23, 0x91, 0x43};
    (void)program.machine.memory().write8(0x2000, 0xFF);
    program.run(3);
    CHECK(program.machine.reg(2) == 0x000000FFu);
    CHECK(program.machine.reg(4) == 0xFFFFFFFFu);
}

TEST_CASE(enter_and_leave_leave_the_stack_where_they_found_it) {
    // enter #8,#0 ; leave #0
    Program program{0xF7, 0x08, 0x00, 0x00, 0xDC, 0x00, 0x00};
    const std::uint32_t sp_before = program.machine.sp();
    program.run(1);
    CHECK(program.machine.sp() == sp_before - 12);
    CHECK(program.machine.reg(13) == sp_before - 4);
    program.run(1);
    CHECK(program.machine.sp() == sp_before);
    CHECK(program.machine.reg(13) == 0);
}

TEST_CASE(syscall_vectors_to_the_handler_and_the_frame_saves_the_next_pc) {
    Program program{0x79};
    (void)program.machine.memory().write32(0x100 + 4 * 9, 0x3000);  // vector 9 handler
    const auto result = program.machine.step();
    // A vector with a handler installed continues into it: the step retires and
    // the vector is still reported. Only a vector whose handler word is zero
    // stops as Trapped, which is what the protection tests rely on.
    CHECK(result.stop == Stop::Retired);
    CHECK(result.vector == 9);
    CHECK(program.machine.pc() == 0x3000);
    std::uint32_t frame = 0;
    (void)program.machine.memory().read32(kr232::Machine::kTrapFrameCell, frame);
    CHECK(frame == program.machine.sp());
    std::uint32_t saved_pc = 0;
    CHECK(program.machine.memory().read32(frame + 8, saved_pc) ==
          kr232::Access::Ok);
    CHECK(saved_pc == 0x1001);
}

TEST_CASE(an_unhandled_syscall_traps_with_the_zero_handler_as_pc) {
    // A user image run without its kernel: the vector-table word for vector 9
    // is zero, so the trap is the stop and PC becomes that zero handler word.
    // The CLI and the debugger report this as a SYSCALL with no kernel handler;
    // this pins the architectural state they describe.
    kr232::Machine machine(0x08000200);
    (void)machine.memory().write8(0x08000100, 0x79);  // SYSCALL
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 9);
    CHECK(machine.pc() == 0U);
    CHECK(machine.kernel_mode());
}

TEST_CASE(a_trap_from_user_mode_lands_on_the_kernel_stack) {
    // 128 MiB of RAM, because a trap taken with K = 0 moves SP to 0x08000000.
    kr232::Machine machine(0x08000200);
    (void)machine.memory().write32(0x6000, 0x00000000);  // previous cell
    (void)machine.memory().write32(0x6004, 0x12345678);  // user R12 sentinel
    (void)machine.memory().write32(0x6008, 0x08000100);  // user PC, inside user RAM
    (void)machine.memory().write32(0x600C, 0x00000000);  // K = 0
    (void)machine.memory().write32(0x6010, 0x00000100);  // user SP
    (void)machine.memory().write32(0x6014, 0x00000000);  // padding
    (void)machine.memory().write32(kr232::Machine::kTrapFrameCell, 0x6000);
    (void)machine.memory().write8(0x1000, 0x77);         // IRET into user mode
    (void)machine.memory().write8(0x08000100, 0x72);     // BRK in user mode

    machine.set_pc(0x1000);
    CHECK(machine.step().stop == Stop::Retired);
    CHECK(!machine.kernel_mode());
    CHECK(machine.reg(12) == 0x12345678);

    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 1);
    CHECK(machine.kernel_mode());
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
    CHECK(frame_r12 == 0x12345678);
    CHECK(frame_pc == 0x08000100);
    CHECK((frame_flags & 0x40u) == 0);  // K as it was: user
    CHECK(frame_sp == 0x00000100);
}

namespace {

// IRETs into user mode at `user_pc`, leaving the machine in user mode.
void enter_user_mode(kr232::Machine& machine, std::uint32_t user_pc) {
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

}  // namespace

TEST_CASE(a_user_mode_load_from_kernel_ram_traps_8) {
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    (void)machine.memory().write8(0x08000100, 0x90);  // ldbu r2,[r3]
    (void)machine.memory().write8(0x08000101, 0x23);
    machine.set_reg(3, 0x3000);  // kernel RAM
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 8);
    CHECK(machine.kernel_mode());
}

TEST_CASE(a_user_mode_load_from_the_gap_is_an_address_error_not_protection) {
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    (void)machine.memory().write8(0x08000100, 0x90);
    (void)machine.memory().write8(0x08000101, 0x23);
    machine.set_reg(3, 0x10000000);  // unbacked gap
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 4);
}

TEST_CASE(a_kernel_mode_load_from_the_null_page_traps_4) {
    Program program{0x90, 0x23};  // ldbu r2,[r3]
    program.machine.set_reg(3, 0x10);
    const auto result = program.machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 4);
}

TEST_CASE(a_user_mode_fetch_outside_user_ram_traps_8) {
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    machine.set_pc(0x3000);  // kernel RAM: protection, not a gap
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 8);
}

TEST_CASE(kernel_only_instructions_trap_in_user_mode) {
    kr232::Machine machine(0x08000200);
    const std::uint8_t kernel_only[] = {0x73, 0x74, 0x75, 0x76, 0x77};  // SYS, EI, DI, HALT, IRET
    for (const std::uint8_t opcode : kernel_only) {
        enter_user_mode(machine, 0x08000100);
        CHECK(!machine.kernel_mode());
        (void)machine.memory().write8(0x08000100, opcode);
        machine.set_pc(0x08000100);
        const auto result = machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 8);
        CHECK(machine.kernel_mode());
        std::uint32_t frame = 0;
        (void)machine.memory().read32(kr232::Machine::kTrapFrameCell, frame);
        std::uint32_t frame_pc = 0;
        CHECK(machine.memory().read32(frame + 8, frame_pc) == kr232::Access::Ok);
        CHECK(frame_pc == 0x08000100);
    }
}

TEST_CASE(syscall_is_the_one_system_instruction_user_mode_may_execute) {
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    (void)machine.memory().write8(0x08000100, 0x79);  // SYSCALL
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 9);
    CHECK(machine.kernel_mode());
}

TEST_CASE(iret_restores_the_interrupt_flag_from_the_frame) {
    Program program{0x77};  // IRET
    (void)program.machine.memory().write32(0x6000, 0x00000000);
    (void)program.machine.memory().write32(0x6004, 0x00000000);
    (void)program.machine.memory().write32(0x6008, 0x00003000);
    (void)program.machine.memory().write32(0x600C, 0x00000010);  // I set, K clear
    (void)program.machine.memory().write32(0x6010, 0x00008000);
    (void)program.machine.memory().write32(0x6014, 0x00000000);
    (void)program.machine.memory().write32(kr232::Machine::kTrapFrameCell, 0x6000);
    program.run(1);
    CHECK(program.machine.flag(4));       // I restored
    CHECK(!program.machine.kernel_mode());  // K restored
    CHECK(program.machine.sp() == 0x8000);
}

TEST_CASE(the_gaps_are_address_errors_in_kernel_mode_and_protection_above_fc_in_user) {
    // Kernel mode: both unbacked gaps are address errors.
    Program low_gap{0x90, 0x23};
    low_gap.machine.set_reg(3, 0x10000000);
    const auto low = low_gap.machine.step();
    CHECK(low.stop == Stop::Trapped);
    CHECK(low.vector == 4);

    Program high_gap{0x90, 0x23};
    high_gap.machine.set_reg(3, 0xFE000000);
    const auto high = high_gap.machine.step();
    CHECK(high.stop == Stop::Trapped);
    CHECK(high.vector == 4);

    // User mode at or above 0xFC000000 is protection, not an address error.
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    (void)machine.memory().write8(0x08000100, 0x90);
    (void)machine.memory().write8(0x08000101, 0x23);
    machine.set_reg(3, 0xFE000000);
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 8);
}

TEST_CASE(a_kernel_narrow_or_unaligned_device_write_traps_4_without_console_output) {
    const std::uint32_t console_out =
        kr232::Devices::kBase + 2u * kr232::Devices::kPageSize + 0x00u;

    // A legal word store is the control: it reaches OUT and emits one byte.
    {
        Program program{0x8F, 0x23};  // st [r3], r2
        program.machine.set_reg(2, 0x43u);
        program.machine.set_reg(3, console_out);
        program.run(1);
        CHECK(program.machine.devices().console_output().size() == 1u);
        CHECK(program.machine.devices().console_output().front() == 0x43u);
    }

    // Byte store: stb [r3], r2
    {
        Program program{0x92, 0x23};
        program.machine.set_reg(2, 0x41u);
        program.machine.set_reg(3, console_out);
        const auto result = program.machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 4);
        CHECK(program.machine.devices().console_output().empty());
    }

    // Halfword store: sth [r3], r2
    {
        Program program{0xDE, 0x23, 0x00};
        program.machine.set_reg(2, 0x42u);
        program.machine.set_reg(3, console_out);
        const auto result = program.machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 4);
        CHECK(program.machine.devices().console_output().empty());
    }

    // Unaligned word store at the page base + 2.
    {
        Program program{0x8F, 0x23};  // st [r3], r2
        program.machine.set_reg(2, 0x44u);
        program.machine.set_reg(3, console_out + 2u);
        const auto result = program.machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 4);
        CHECK(program.machine.devices().console_output().empty());
    }
}

TEST_CASE(a_kernel_narrow_or_unaligned_device_read_traps_4_and_keeps_console_input) {
    const std::uint32_t console_in =
        kr232::Devices::kBase + 2u * kr232::Devices::kPageSize + 0x04u;
    const auto check_input_preserved = [](kr232::Machine& machine,
                                          std::uint32_t address) {
        std::uint32_t value = 0;
        CHECK(machine.devices().read(address, 4, value) == kr232::DeviceResult::Ok);
        CHECK(value == 0x5Au);
    };

    // Byte read: ldbu r2, [r3]
    {
        Program program{0x90, 0x23};
        program.machine.devices().console_push_input(0x5Au);
        program.machine.set_reg(3, console_in);
        const auto result = program.machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 4);
        check_input_preserved(program.machine, console_in);
    }

    // Halfword read: ldhu r2, [r3]
    {
        Program program{0xDD, 0x23, 0x00};
        program.machine.devices().console_push_input(0x5Au);
        program.machine.set_reg(3, console_in);
        const auto result = program.machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 4);
        check_input_preserved(program.machine, console_in);
    }

    // Unaligned word read at the IN register + 2.
    {
        Program program{0x8E, 0x23};  // ld r2, [r3]
        program.machine.devices().console_push_input(0x5Au);
        program.machine.set_reg(3, console_in + 2u);
        const auto result = program.machine.step();
        CHECK(result.stop == Stop::Trapped);
        CHECK(result.vector == 4);
        check_input_preserved(program.machine, console_in);
    }
}

TEST_CASE(a_user_mode_byte_device_read_gets_protection_8_before_shape) {
    const std::uint32_t console_in =
        kr232::Devices::kBase + 2u * kr232::Devices::kPageSize + 0x04u;
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    (void)machine.memory().write8(0x08000100, 0x90);  // ldbu r2, [r3]
    (void)machine.memory().write8(0x08000101, 0x23);
    machine.devices().console_push_input(0x5Au);
    machine.set_reg(3, console_in);
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 8);
    CHECK(machine.kernel_mode());
    std::uint32_t value = 0;
    CHECK(machine.devices().read(console_in, 4, value) == kr232::DeviceResult::Ok);
    CHECK(value == 0x5Au);
}

TEST_CASE(a_user_mode_byte_device_write_gets_protection_8_before_shape) {
    const std::uint32_t console_out =
        kr232::Devices::kBase + 2u * kr232::Devices::kPageSize + 0x00u;
    kr232::Machine machine(0x08000200);
    enter_user_mode(machine, 0x08000100);
    (void)machine.memory().write8(0x08000100, 0x92);  // stb [r3], r2
    (void)machine.memory().write8(0x08000101, 0x23);
    machine.set_reg(2, 0x41u);
    machine.set_reg(3, console_out);
    machine.set_pc(0x08000100);
    const auto result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 8);
    CHECK(machine.kernel_mode());
    CHECK(machine.devices().console_output().empty());
}

TEST_CASE(sys_exit_halts_with_the_status_in_r2) {
    Program program{0x73};
    program.machine.set_reg(7, 0);
    program.machine.set_reg(2, 42);
    const auto result = program.machine.step();
    CHECK(result.stop == Stop::Halted);
    CHECK(result.status == 42);
    CHECK(program.machine.halted());
}

TEST_CASE(sys_sleep_releases_the_host_for_the_requested_milliseconds) {
    // SYS 64 (ADR 0081): R2 is milliseconds and R2 is 0 on return. An 80 ms
    // request must take about 80 ms of wall time with little process CPU time,
    // proving the host blocks instead of spinning and does not treat the value
    // as seconds.
    Program program{0x73}; // sys
    program.machine.set_reg(7, 64);
    program.machine.set_reg(2, 80);

    const double cpu_before = process_cpu_milliseconds();
    const auto wall_before = std::chrono::steady_clock::now();
    const kr232::StepResult result = program.machine.step();
    const auto wall_after = std::chrono::steady_clock::now();
    const double cpu_after = process_cpu_milliseconds();

    const double wall_ms = wall_milliseconds(wall_before, wall_after);
    const double cpu_ms = cpu_after - cpu_before;
    std::printf("kr232 sleep: requested 80 ms, wall %.2f ms, process CPU %.2f ms\n",
                wall_ms, cpu_ms);

    CHECK(result.stop == Stop::Retired);
    CHECK(program.machine.reg(2) == 0);
    CHECK(wall_ms >= 50.0);
    CHECK(wall_ms < 2000.0);
    CHECK(cpu_ms >= 0.0);
    CHECK(cpu_ms < wall_ms / 2.0);
}

TEST_CASE(sys_sleep_reports_to_a_debugger_handler_without_blocking) {
    // With a handler installed the machine reports the request and retires at
    // once; the debugger adapter turns these reports into recoverable frames.
    Program program{0x73}; // sys
    program.machine.set_reg(7, 64);
    program.machine.set_reg(2, 80);
    std::uint32_t reported = 0;
    program.machine.set_sleep_handler([&reported](std::uint32_t milliseconds) {
        reported = milliseconds;
    });

    const auto wall_before = std::chrono::steady_clock::now();
    const kr232::StepResult result = program.machine.step();
    const auto wall_after = std::chrono::steady_clock::now();
    const double wall_ms = wall_milliseconds(wall_before, wall_after);

    CHECK(result.stop == Stop::Retired);
    CHECK(reported == 80U);
    CHECK(program.machine.reg(2) == 0);
    CHECK(wall_ms < 100.0);
}

TEST_CASE(sys_sleep_zero_returns_immediately) {
    Program program{0x73}; // sys
    program.machine.set_reg(7, 64);
    program.machine.set_reg(2, 0);

    const auto wall_before = std::chrono::steady_clock::now();
    const kr232::StepResult result = program.machine.step();
    const auto wall_after = std::chrono::steady_clock::now();
    const double wall_ms = wall_milliseconds(wall_before, wall_after);
    std::printf("kr232 sleep(0): wall %.2f ms\n", wall_ms);

    CHECK(result.stop == Stop::Retired);
    CHECK(program.machine.reg(2) == 0);
    CHECK(wall_ms < 100.0);
}

TEST_CASE(division_by_zero_is_an_illegal_operand_trap) {
    // ld r2,#5 ; div r2,r3 with r3 = 0
    Program program{0x52, 0x05, 0x00, 0x00, 0x00, 0xD9, 0x23, 0x00};
    program.run(1);
    const auto result = program.machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 3);
}

TEST_CASE(the_generic_form_moves_between_registers) {
    // F0 00 02 03: mov r2, r3
    Program program{0xF0, 0x00, 0x02, 0x03};
    program.machine.set_reg(3, 0xDEADBEEFu);
    program.run(1);
    CHECK(program.machine.reg(2) == 0xDEADBEEFu);
}

TEST_CASE(user_mode_cannot_load_or_call_into_kernel_memory) {
    // The Program helper's machine is 64 KiB, which cannot hold user RAM at
    // 0x08000000; this case builds the full 256 MiB machine the ISA describes.
    constexpr std::uint32_t kUserPc = 0x08000000u;
    Machine machine{256u * 1024u * 1024u};
    (void)machine.memory().write8(0x1000, 0x77);              // iret
    (void)machine.memory().write8(kUserPc, 0xC0);             // ld r2, [r0+0x10]
    (void)machine.memory().write8(kUserPc + 1, 0x20);
    (void)machine.memory().write8(kUserPc + 2, 0x10);
    (void)machine.memory().write32(0x2000, 0);
    (void)machine.memory().write32(0x2004, 0);
    (void)machine.memory().write32(0x2008, kUserPc);
    (void)machine.memory().write32(0x200C, 0);                // K clear
    (void)machine.memory().write32(0x2010, 0x0FFFFFF0u);
    (void)machine.memory().write32(0x2014, 0);
    (void)machine.memory().write32(kr232::Machine::kTrapFrameCell, 0x2000);
    machine.set_pc(0x1000);
    machine.set_sp(0x8000);
    (void)machine.step();                                     // iret
    CHECK(!machine.kernel_mode());
    CHECK(machine.pc() == kUserPc);
    const kr232::StepResult result = machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 8);
}

TEST_CASE(a_byte_store_keeps_every_bit_of_its_value) {
    // `stb [r10], r6` is 0x92 with A = source (6) and B = base (10) in one byte.
    // A bug that clears one bit survives any test that only writes text, so this
    // walks the whole range and compares every value.
    const std::uint8_t code[] = {0x92, 0x6A};
    for (std::uint32_t value = 0; value < 256; ++value) {
        Program program{code[0], code[1]};
        program.machine.set_reg(6, value);
        program.machine.set_reg(10, 0x2000);
        (void)program.machine.step();
        std::uint8_t stored = 0;
        CHECK(program.machine.memory().read8(0x2000, stored) == kr232::Access::Ok);
        CHECK(stored == static_cast<std::uint8_t>(value));
        if (stored != static_cast<std::uint8_t>(value)) {
            return;  // one failure names the value; the rest repeat it
        }
    }
}

TEST_CASE(a_load_into_r11_cannot_write_the_hardware_flags) {
    // R11 is the flags word. `ld r11, [r10]` loads 0x50, but bit 4 is I and bit 6
    // is K: the hardware owns them, so the value lands with those bits as they
    // were. Data must not live in R11 -- a byte held there loses bit 4, which is
    // what made a kernel's console output arrive 0x10 low.
    Program program{0x8E, 0xBA};
    program.machine.set_reg(10, 0x2000);
    (void)program.machine.memory().write8(0x2000, 0x50);
    program.run(1);
    CHECK((program.machine.reg(11) & 0x10u) == 0u);        // I stayed clear
    CHECK((program.machine.reg(11) & 0x2Fu) == 0x00u);     // Z N C V T all clear
    CHECK(program.machine.kernel_mode());
}

TEST_CASE(the_exit_status_is_the_whole_word) {
    // A test that exits 300 must read 300 back, not 44: the status is a full
    // 32-bit value in the machine and in the process the emulator returns.
    Program program{0x73};  // sys
    program.machine.set_reg(7, 0);
    program.machine.set_reg(2, 300);
    const kr232::StepResult result = program.machine.step();
    CHECK(result.stop == Stop::Halted);
    CHECK(result.status == 300u);
    CHECK(program.machine.exit_status() == 300u);

    // And a value with every byte set survives unchanged.
    Program wide{0x73};
    wide.machine.set_reg(7, 0);
    wide.machine.set_reg(2, 0x12345678u);
    (void)wide.machine.step();
    CHECK(wide.machine.exit_status() == 0x12345678u);
}

TEST_CASE(sys_write_sends_guest_bytes_to_the_display) {
    // R7 = 1, R2 = fd 1 (standard output), R3 = address, R4 = length.
    Program program{0x73};
    std::string stdio_bytes;
    int stdio_stream = 0;
    program.machine.set_stdio_output_sink(
        [&stdio_bytes, &stdio_stream](int stream, char byte) {
            stdio_stream = stream;
            stdio_bytes.push_back(byte);
        });
    (void)program.machine.memory().write8(0x2000, 'h');
    (void)program.machine.memory().write8(0x2001, 'i');
    program.machine.set_reg(7, 1);
    program.machine.set_reg(2, 1);
    program.machine.set_reg(3, 0x2000);
    program.machine.set_reg(4, 2);
    (void)program.machine.step();
    CHECK(program.machine.reg(2) == 2u);
    const auto& display = program.machine.display();
    CHECK(display.cell(0, 0).code == static_cast<std::uint16_t>('h'));
    CHECK(display.cell(0, 1).code == static_cast<std::uint16_t>('i'));
    CHECK(display.cursor_col() == 2);
    // Standard output is the display; the console page is the debug serial stream
    // and a write through SYS does not reach it.
    CHECK(program.machine.devices().console_output().empty());
    CHECK(stdio_stream == 1);
    CHECK(stdio_bytes == "hi");

    // Standard error is the second standard stream, not a refused descriptor:
    // it reaches the display and is tagged as stream 2 for the host mirror.
    Program error_out{0x73};
    std::string error_bytes;
    int error_stream = 0;
    error_out.machine.set_stdio_output_sink(
        [&error_bytes, &error_stream](int stream, char byte) {
            error_stream = stream;
            error_bytes.push_back(byte);
        });
    (void)error_out.machine.memory().write8(0x2000, 'x');
    error_out.machine.set_reg(7, 1);
    error_out.machine.set_reg(2, 2);
    error_out.machine.set_reg(3, 0x2000);
    error_out.machine.set_reg(4, 1);
    (void)error_out.machine.step();
    CHECK(error_out.machine.reg(2) == 1u);
    CHECK(error_out.machine.devices().console_output().empty());
    CHECK(error_out.machine.display().cell(0, 0).code ==
          static_cast<std::uint16_t>('x'));
    CHECK(error_stream == 2);
    CHECK(error_bytes == "x");

    // A descriptor outside the three standard streams answers -1 and writes
    // nothing.
    Program refusal{0x73};
    (void)refusal.machine.memory().write8(0x2000, 'x');
    refusal.machine.set_reg(7, 1);
    refusal.machine.set_reg(2, 3);
    refusal.machine.set_reg(3, 0x2000);
    refusal.machine.set_reg(4, 1);
    (void)refusal.machine.step();
    CHECK(refusal.machine.reg(2) == 0xFFFFFFFFu);
    CHECK(refusal.machine.devices().console_output().empty());
    CHECK(refusal.machine.display().cell(0, 0).code == 0);
}

TEST_CASE(no_block_display_commands_ignore_the_block_registers) {
    // CLEAR and GET_KEY carry no block. A caller that leaves R3/R4 stale still
    // gets the command's ordinary answer instead of an unknown-command refusal.
    Program clear{0x73};
    clear.machine.set_reg(7, 5);
    clear.machine.set_reg(2, 1);  // CLEAR
    clear.machine.set_reg(3, 0x2000);
    clear.machine.set_reg(4, 16);
    (void)clear.machine.step();
    CHECK(clear.machine.reg(2) == 0u);

    Program key{0x73};
    key.machine.display().push_text("x");
    key.machine.set_reg(7, 5);
    key.machine.set_reg(2, 8);  // GET_KEY
    key.machine.set_reg(3, 0x2000);
    key.machine.set_reg(4, 16);
    (void)key.machine.step();
    CHECK(key.machine.reg(2) == static_cast<std::uint32_t>('x'));
}

TEST_CASE(the_display_grid_fixed_status_comes_from_the_host_policy) {
    // SYS 5 SET_GRID: R2 = command 10, R3 = the three-word block, R4 = 12.
    Program program{0x73};  // sys
    program.machine.display().set_grid_fixed(true);
    (void)program.machine.memory().write32(0x2000, 10);
    (void)program.machine.memory().write32(0x2004, 20);
    (void)program.machine.memory().write32(0x2008, 0);
    program.machine.set_reg(7, 5);
    program.machine.set_reg(2, 10);
    program.machine.set_reg(3, 0x2000);
    program.machine.set_reg(4, 12);
    (void)program.machine.step();
    CHECK(program.machine.reg(2) ==
          static_cast<std::uint32_t>(krcm::display::kStatusGridFixed));
    CHECK(program.machine.display().rows() == 30);
    CHECK(program.machine.display().cols() == 80);

    // A lock-only request at the fixed geometry is still applied.
    (void)program.machine.memory().write32(0x2000, 30);
    (void)program.machine.memory().write32(0x2004, 80);
    (void)program.machine.memory().write32(0x2008, 1);
    program.machine.set_pc(0x1000);
    program.machine.set_reg(7, 5);
    program.machine.set_reg(2, 10);
    program.machine.set_reg(3, 0x2000);
    program.machine.set_reg(4, 12);
    (void)program.machine.step();
    CHECK(program.machine.reg(2) == 0u);
    CHECK(program.machine.display().grid_locked());

    // A geometry the host could never satisfy is -1, not a policy refusal.
    (void)program.machine.memory().write32(0x2000, 0);
    (void)program.machine.memory().write32(0x2004, 80);
    (void)program.machine.memory().write32(0x2008, 0);
    program.machine.set_pc(0x1000);
    program.machine.set_reg(7, 5);
    program.machine.set_reg(2, 10);
    program.machine.set_reg(3, 0x2000);
    program.machine.set_reg(4, 12);
    (void)program.machine.step();
    CHECK(program.machine.reg(2) == 0xFFFFFFFFu);
}

TEST_CASE(sys_read_takes_display_input_and_time_answers_two_words) {
    // A queued key is one byte of standard input.
    Program read{0x73};
    read.machine.display().push_text("A");
    read.machine.set_reg(7, 2);
    read.machine.set_reg(2, 0);
    read.machine.set_reg(3, 0x2000);
    read.machine.set_reg(4, 4);
    (void)read.machine.step();
    CHECK(read.machine.reg(2) == 1u);
    std::uint8_t got = 0;
    CHECK(read.machine.memory().read8(0x2000, got) == kr232::Access::Ok);
    CHECK(got == 'A');

    // The console page is separate: its queued input is not display input.
    Program console{0x73};
    (void)console.machine.devices().console_push_input('Z');
    console.machine.set_reg(7, 2);
    console.machine.set_reg(2, 0);
    console.machine.set_reg(3, 0x2000);
    console.machine.set_reg(4, 1);
    (void)console.machine.step();
    CHECK(console.machine.reg(2) == 0xFFFFFFFFu);  // nothing typed on the display

    // A source that is open with nothing queued answers -1: not ready, not end.
    // Closing it makes the empty read end of input: 0 bytes (ISA §13).
    Program waiting{0x73};
    waiting.machine.set_reg(7, 2);
    waiting.machine.set_reg(2, 0);
    waiting.machine.set_reg(3, 0x2000);
    waiting.machine.set_reg(4, 4);
    (void)waiting.machine.step();
    CHECK(waiting.machine.reg(2) == 0xFFFFFFFFu);
    waiting.machine.devices().close_terminal_input();
    waiting.machine.set_reg(2, 0);  // R2 is the descriptor and then the result
    waiting.machine.set_pc(0x1000);
    (void)waiting.machine.step();
    CHECK(waiting.machine.reg(2) == 0u);

    // The host line editor: the first read arms it and answers -1, typing completes
    // a line, and the next read serves the line and its newline.
    Program line{0x73};
    line.machine.set_reg(7, 2);
    line.machine.set_reg(2, 0);
    line.machine.set_reg(3, 0x2000);
    line.machine.set_reg(4, 8);
    (void)line.machine.step();
    CHECK(line.machine.reg(2) == 0xFFFFFFFFu);
    CHECK(line.machine.display().editor_active());
    line.machine.display().push_text("hi\n");
    line.machine.set_reg(2, 0);  // R2 is the descriptor and then the result
    line.machine.set_pc(0x1000);
    (void)line.machine.step();
    CHECK(line.machine.reg(2) == 3u);
    std::uint8_t served[3] = {};
    for (std::uint32_t i = 0; i < 3; ++i) {
        CHECK(line.machine.memory().read8(0x2000 + i, served[i]) == kr232::Access::Ok);
    }
    CHECK(served[0] == 'h');
    CHECK(served[1] == 'i');
    CHECK(served[2] == '\n');

    // time fills R2:R3 with 64-bit seconds. The high word is zero until 2106,
    // which is why no test can reach the carry through it: the contract is
    // checked, the top half is not exercisable on a host clock today.
    Program time_call{0x73};
    time_call.machine.set_reg(7, 3);
    (void)time_call.machine.step();
    CHECK(time_call.machine.reg(2) != 0u);
    CHECK(time_call.machine.reg(3) == 0u);
}

TEST_CASE(sys_debug_write_and_a_reserved_number) {
    // R7 = 4 writes guest bytes to the host's debug stream: the result is 0 for
    // a valid range and -1 for one that is not mapped.
    Program debug{0x73};
    (void)debug.machine.memory().write8(0x2000, 'd');
    debug.machine.set_reg(7, 4);
    debug.machine.set_reg(2, 0x2000);
    debug.machine.set_reg(3, 1);
    (void)debug.machine.step();
    CHECK(debug.machine.reg(2) == 0u);

    Program bad{0x73};
    bad.machine.set_reg(7, 4);
    bad.machine.set_reg(2, 0x00010000u);  // outside this machine's 64 KiB
    bad.machine.set_reg(3, 1);
    (void)bad.machine.step();
    CHECK(bad.machine.reg(2) == 0xFFFFFFFFu);

    // 5 is the display hypercall and 6 the memory hypercall; 7 and above are
    // reserved: vector 3, not a silent no-op.
    Program reserved{0x73};
    reserved.machine.set_reg(7, 7);
    const kr232::StepResult result = reserved.machine.step();
    CHECK(result.stop == Stop::Trapped);
    CHECK(result.vector == 3u);
}

namespace {

// The guest-visible request block of the family memory hypercall
// (krcm/docs/memory-abi.md): six 32-bit words. It is deliberately not the
// runtime's private struct, so a layout drift is a test failure.
constexpr std::uint32_t kMemoryBlock = 0x2000;

void write_bytes(kr232::Machine& machine, std::uint32_t address,
                 std::initializer_list<std::uint8_t> bytes) {
    std::uint32_t at = address;
    for (const std::uint8_t byte : bytes) {
        (void)machine.memory().write8(at++, byte);
    }
}

std::uint8_t read_byte(const kr232::Machine& machine, std::uint32_t address) {
    std::uint8_t byte = 0;
    (void)machine.memory().read8(address, byte);
    return byte;
}

// Runs one SYS 6 call and returns what the machine left in R2.
std::uint32_t sys_memory(kr232::Machine& machine, std::uint32_t operation,
                         std::uint32_t destination, std::uint32_t source,
                         std::uint32_t count, std::uint32_t value,
                         std::uint32_t element_size, std::uint32_t length = 24) {
    (void)machine.memory().write32(kMemoryBlock + 0, operation);
    (void)machine.memory().write32(kMemoryBlock + 4, destination);
    (void)machine.memory().write32(kMemoryBlock + 8, source);
    (void)machine.memory().write32(kMemoryBlock + 12, count);
    (void)machine.memory().write32(kMemoryBlock + 16, value);
    (void)machine.memory().write32(kMemoryBlock + 20, element_size);
    machine.set_pc(0x1000);  // the Program's `sys`
    machine.set_reg(7, 6);
    machine.set_reg(2, kMemoryBlock);
    machine.set_reg(3, length);
    (void)machine.step();
    return machine.reg(2);
}

}  // namespace

TEST_CASE(sys_memory_copies_moves_and_fills_from_the_shared_block) {
    Program program{0x73};

    // Copy: destination above the source, eight bytes, the byte count returned.
    write_bytes(program.machine, 0x2200,
                {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'});
    CHECK(sys_memory(program.machine, 0, 0x2400, 0x2200, 8, 0, 1) == 8u);
    for (std::uint32_t index = 0; index < 8; ++index) {
        CHECK(read_byte(program.machine, 0x2400 + index) == 'a' + index);
    }

    // Move picks the direction: a destination above the source reads before it
    // writes, the below case copies backwards. Both are the host memmove.
    write_bytes(program.machine, 0x2200,
                {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'});
    CHECK(sys_memory(program.machine, 1, 0x2202, 0x2200, 8, 0, 1) == 8u);
    write_bytes(program.machine, 0x2600,
                {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'});
    CHECK(sys_memory(program.machine, 1, 0x2600, 0x2602, 8, 0, 1) == 8u);
    const char upward[10] = {'0', '1', '0', '1', '2', '3', '4', '5', '6', '7'};
    const char downward[10] = {'2', '3', '4', '5', '6', '7', '8', '9', '8', '9'};
    for (std::uint32_t index = 0; index < 10; ++index) {
        CHECK(read_byte(program.machine, 0x2200 + index) ==
              static_cast<std::uint8_t>(upward[index]));
        CHECK(read_byte(program.machine, 0x2600 + index) ==
              static_cast<std::uint8_t>(downward[index]));
    }

    // Fill: the unit repeats little-endian, a trailing partial unit takes the low
    // bytes of the pattern, and the source word is ignored.
    CHECK(sys_memory(program.machine, 2, 0x2400, 0xFFFFFFFFu, 16, 0xAB, 1) == 16u);
    for (std::uint32_t index = 0; index < 16; ++index) {
        CHECK(read_byte(program.machine, 0x2400 + index) == 0xAB);
    }
    CHECK(sys_memory(program.machine, 2, 0x2400, 0, 6, 0xBEEF, 2) == 6u);
    CHECK(read_byte(program.machine, 0x2400) == 0xEF);
    CHECK(read_byte(program.machine, 0x2401) == 0xBE);
    CHECK(read_byte(program.machine, 0x2404) == 0xEF);
    CHECK(sys_memory(program.machine, 2, 0x2400, 0, 10, 0x11223344, 4) == 10u);
    const std::uint8_t words[4] = {0x44, 0x33, 0x22, 0x11};
    for (std::uint32_t index = 0; index < 10; ++index) {
        CHECK(read_byte(program.machine, 0x2400 + index) == words[index & 3u]);
    }
}

TEST_CASE(sys_memory_moves_a_large_range_and_accepts_a_zero_count) {
    // 196 KiB: the block at 0x2000, then two 64 KiB windows and a sentinel byte.
    Program program({0x73}, 0x31000);
    constexpr std::uint32_t kSource = 0x10000;
    constexpr std::uint32_t kDestination = 0x20000;
    constexpr std::uint32_t kLarge = 0x10000;  // 64 KiB
    for (std::uint32_t index = 0; index < kLarge; ++index) {
        (void)program.machine.memory().write8(
            kSource + index, static_cast<std::uint8_t>((index * 7u) & 0xFFu));
    }
    (void)program.machine.memory().write8(kDestination + kLarge, 0x5A);
    CHECK(sys_memory(program.machine, 0, kDestination, kSource, kLarge, 0, 1) ==
          kLarge);
    for (std::uint32_t index = 0; index < kLarge; index += 4097) {
        CHECK(read_byte(program.machine, kDestination + index) ==
              static_cast<std::uint8_t>((index * 7u) & 0xFFu));
    }
    CHECK(read_byte(program.machine, kDestination + kLarge) == 0x5A);

    // A zero count touches nothing, so an arbitrary address is in range: the call
    // answers the zero byte count instead of a status.
    CHECK(sys_memory(program.machine, 0, 0, 0, 0, 0, 1) == 0u);
    CHECK(sys_memory(program.machine, 1, 0, 0x10000000u, 0, 0, 1) == 0u);
    CHECK(sys_memory(program.machine, 2, 0x10000000u, 0, 0, 0, 1) == 0u);
}

TEST_CASE(sys_memory_rejects_a_bad_request_and_changes_nothing) {
    Program program{0x73};
    write_bytes(program.machine, 0x2400,
                {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11});
    write_bytes(program.machine, 0x2200,
                {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'});

    // The call carries the exact block length: the 24-byte shape is the only one
    // this machine reads.
    CHECK(sys_memory(program.machine, 0, 0x2400, 0x2200, 4, 0, 1, 23) == 0xFFFFFFFFu);
    CHECK(sys_memory(program.machine, 0, 0x2400, 0x2200, 4, 0, 1, 25) == 0xFFFFFFFFu);

    // The block itself must be backed RAM: the null page and the unbacked gap are
    // refused before any field is trusted.
    Program null_block{0x73};
    null_block.machine.set_reg(7, 6);
    null_block.machine.set_reg(2, 0x0080);
    null_block.machine.set_reg(3, 24);
    (void)null_block.machine.step();
    CHECK(null_block.machine.reg(2) == 0xFFFFFFFFu);
    program.machine.set_reg(2, 0x10000000u);  // unbacked gap
    program.machine.set_reg(3, 24);
    program.machine.set_pc(0x1000);
    (void)program.machine.step();
    CHECK(program.machine.reg(2) == 0xFFFFFFFFu);

    // An operation outside copy/move/fill is a status, not a trap.
    CHECK(sys_memory(program.machine, 3, 0x2400, 0x2200, 4, 0, 1) == 0xFFFFFFFFu);

    // A fill unit outside 1/2/4 is refused; copy and move ignore the unit.
    CHECK(sys_memory(program.machine, 2, 0x2400, 0, 4, 0, 3) == 0xFFFFFFFFu);
    CHECK(sys_memory(program.machine, 2, 0x2400, 0, 4, 0, 0) == 0xFFFFFFFFu);
    CHECK(sys_memory(program.machine, 0, 0x2500, 0x2200, 4, 0, 3) == 4u);

    // A source in the null page or a destination that runs past RAM is refused,
    // and the destination keeps every byte it had.
    CHECK(sys_memory(program.machine, 0, 0x2408, 0, 4, 0, 1) == 0xFFFFFFFFu);
    program.machine.set_pc(0x1000);
    CHECK(sys_memory(program.machine, 0, 0xFFFC, 0x2200, 8, 0, 1) == 0xFFFFFFFFu);
    CHECK(sys_memory(program.machine, 0, 0x2200, 0xFFFFFFF0u, 0xFFFFFFF0u, 0, 1) ==
          0xFFFFFFFFu);
    CHECK(sys_memory(program.machine, 2, 0x10000000u, 0, 4, 0, 1) == 0xFFFFFFFFu);
    CHECK(sys_memory(program.machine, 1, 0x2400, 0x10000000u, 4, 0, 1) ==
          0xFFFFFFFFu);
    for (std::uint32_t index = 0; index < 8; ++index) {
        CHECK(read_byte(program.machine, 0x2400 + index) == 0x11);
    }
}

TEST_CASE(the_default_test_machine_cannot_address_user_ram) {
    // The hazard this documents: a write to user RAM in the 64 KiB machine fails
    // silently unless the test looks at the result, which cost four rounds of
    // wrong conclusions about the protection path.
    Machine small{0x10000};
    CHECK(small.memory().write8(0x08000000u, 0x50) == kr232::Access::Unmapped);
    Machine full{256u * 1024u * 1024u};
    CHECK(full.memory().write8(0x08000000u, 0x50) == kr232::Access::Ok);
}
TEST_CASE(a_shift_by_an_immediate_selects_its_own_direction) {
    // `ld r7, #1` then one immediate shift of each kind. The emulator sent every
    // immediate shift to the arithmetic-right default, so `shl r7, #2` shifted
    // right instead and produced 0: every scaled index in every compiled program
    // came out zero, and the resulting misaligned pointers cost twenty-five rounds
    // of investigation in the compiler.
    const struct {
        std::uint8_t opcode;
        std::uint32_t expected;
    } cases[] = {
        {0xD4, 4u},   // SHL by 2: 1 << 2
        {0xD5, 0u},   // SHR by 2: 1 >> 2
        {0xD6, 0u},   // SAR by 2: 1 >> 2
    };
    for (const auto& shift : cases) {
        Program program{0xC6, 0x70, 0x01, shift.opcode, 0x70, 0x02};
        CHECK(program.machine.step().stop == Stop::Retired);
        CHECK(program.machine.step().stop == Stop::Retired);
        CHECK(program.machine.reg(7) == shift.expected);
    }
}

// The cross-VM display parity matrix (krcm/tests/unit/display_parity_matrix.h) over the
// kr232 SYS 5 binding: the shared case table the other VMs' suites run, driven through
// SYS 5 with the canonical 32-bit block, so a case that fails here names the kr232 front
// end rather than a VM-specific reading of a family rule.
namespace {

using krcm::display::Command;

class ParityBinding final : public display_parity::Binding {
public:
    ParityBinding() { reset(); }

    void reset() override {
        machine_ = std::make_unique<Machine>(0x10000);
        (void)machine_->memory().write8(0x1000, 0x73);  // SYS
        machine_->set_sp(0x8000);
        machine_->set_pc(0x1000);
    }

    [[nodiscard]] krcm::display::TextDisplay& display() override {
        return machine_->display();
    }

    bool write_guest(std::uint32_t address, const void* data, std::size_t size) override {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t index = 0; index < size; ++index) {
            if (machine_->memory().write8(address + static_cast<std::uint32_t>(index),
                                          bytes[index]) != kr232::Access::Ok) {
                return false;
            }
        }
        return true;
    }
    bool read_guest(std::uint32_t address, void* data, std::size_t size) override {
        auto* bytes = static_cast<std::uint8_t*>(data);
        for (std::size_t index = 0; index < size; ++index) {
            if (machine_->memory().read8(address + static_cast<std::uint32_t>(index),
                                         bytes[index]) != kr232::Access::Ok) {
                return false;
            }
        }
        return true;
    }

    std::int32_t execute(Command command, const std::vector<std::uint32_t>& fields,
                         std::vector<std::uint32_t>* out) override {
        const std::uint32_t words =
            krcm::display::DisplayService::required_words(command);
        for (std::size_t index = 0; index < fields.size() && index < words; ++index) {
            (void)machine_->memory().write32(
                kBlock + static_cast<std::uint32_t>(index) * 4u, fields[index]);
        }
        const std::int32_t status =
            execute_raw(command, kBlock, words * 4u);
        if (out != nullptr) {
            out->assign(words, 0);
            for (std::size_t index = 0; index < out->size(); ++index) {
                std::uint32_t word = 0;
                (void)machine_->memory().read32(
                    kBlock + static_cast<std::uint32_t>(index) * 4u, word);
                (*out)[index] = word;
            }
        }
        return status;
    }

    std::int32_t execute_raw(Command command, std::uint32_t block_address,
                             std::uint32_t block_length) override {
        machine_->set_pc(0x1000);
        machine_->set_reg(7, 5);
        machine_->set_reg(2, static_cast<std::uint32_t>(command));
        machine_->set_reg(3, block_address);
        machine_->set_reg(4, block_length);
        (void)machine_->step();
        return static_cast<std::int32_t>(machine_->reg(2));
    }

    [[nodiscard]] std::uint32_t block_address() const override { return kBlock; }
    [[nodiscard]] std::uint32_t buffer_address() const override { return kBuffer; }
    [[nodiscard]] std::uint32_t string_address() const override { return kString; }
    [[nodiscard]] std::uint32_t block_bytes(Command command) const override {
        return krcm::display::DisplayService::required_words(command) * 4u;
    }
    [[nodiscard]] bool wide_block() const override { return true; }

private:
    static constexpr std::uint32_t kBlock = 0x2000;
    static constexpr std::uint32_t kBuffer = 0x3000;
    static constexpr std::uint32_t kString = 0x4000;
    std::unique_ptr<Machine> machine_;
};

}  // namespace

TEST_CASE(the_display_parity_matrix_passes_on_the_kr232_binding) {
    for (const auto& parity_case : display_parity::all_cases()) {
        ParityBinding binding;
        const display_parity::Outcome outcome =
            display_parity::run_case(binding, parity_case);
        for (const std::string& message : outcome.messages) {
            std::fprintf(stderr, "FAIL display parity '%s': %s\n", parity_case.name,
                         message.c_str());
        }
        CHECK(outcome.ok());
    }
}
