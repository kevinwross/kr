// Trap tests: every vector, the six-byte frame, EFP chaining, IRET, the trace flag, a trap
// inside a handler, and the two cases where the machine cannot build a frame at all.

#include <cstdint>
#include <cstdio>

#include "kr216/machine.h"

namespace {

int failures = 0;

constexpr std::uint16_t kZ = 0x0001;
constexpr std::uint16_t kN = 0x0002;
constexpr std::uint16_t kC = 0x0004;
constexpr std::uint16_t kI = 0x0010;
constexpr std::uint16_t kT = 0x0020;
constexpr std::uint16_t kStartSp = 0xFEF0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

struct Program {
    kr216::Machine machine;

    explicit Program(std::initializer_list<std::uint8_t> code) {
        std::uint8_t buffer[64] = {};
        std::size_t count = 0;
        for (const auto byte : code) {
            if (count < sizeof buffer) buffer[count++] = byte;
        }
        machine.load_image(buffer, count, 0x0200);
        machine.state().r[14] = 0x0200;
        machine.state().r[15] = kStartSp;
    }

    void vector(kr216::TrapCode code, std::uint16_t handler) {
        machine.write_memory_word(static_cast<std::uint16_t>(0x0100 + 2 * static_cast<int>(code)),
                                  handler);
    }

    void set(int index, std::uint16_t value) { machine.state().r[index] = value; }
    [[nodiscard]] std::uint16_t reg(int index) const { return machine.state().r[index]; }
    [[nodiscard]] std::uint16_t word(std::uint16_t address) const {
        return machine.read_memory_word(address);
    }
    void run(std::size_t count) { machine.run(count); }
};

void expect_frame(Program& program, const char* name, std::uint16_t saved_pc,
                  std::uint16_t old_flags) {
    const std::uint16_t frame = static_cast<std::uint16_t>(kStartSp - 6);
    check(program.reg(12) == frame, name);
    check(program.reg(15) == frame, name);
    check(program.word(frame) == 0, name);          // the caller's EFP was zero
    check(program.word(static_cast<std::uint16_t>(frame + 2)) == saved_pc, name);
    check(program.word(static_cast<std::uint16_t>(frame + 4)) == old_flags, name);
    check((program.reg(11) & kI) == 0, name);       // interrupts are off in a handler
}

void test_each_vector() {
    // Vector 1: BRK.
    {
        Program program({0x72});
        program.vector(kr216::TrapCode::Breakpoint, 0x0300);
        program.run(1);
        check(program.reg(14) == 0x0300, "BRK enters vector 1");
        expect_frame(program, "BRK frame", 0x0200, 0);
    }
    // Vector 2: an unallocated encoding.
    {
        Program program({0xDD, 0x00});
        program.vector(kr216::TrapCode::IllegalInstruction, 0x0310);
        program.run(1);
        check(program.reg(14) == 0x0310, "illegal encoding enters vector 2");
        expect_frame(program, "illegal-instruction frame", 0x0200, 0);
    }
    // Vector 3: an unknown SYS number and a divide by zero.
    {
        Program program({0x57, 0x09, 0x00, 0x73});
        program.vector(kr216::TrapCode::IllegalOperand, 0x0320);
        program.run(2);
        check(program.reg(14) == 0x0320, "unknown SYS enters vector 3");
        expect_frame(program, "SYS frame", 0x0203, 0);
    }
    {
        Program program({0x52, 0x01, 0x00, 0x53, 0x00, 0x00, 0xD9, 0x23});
        program.vector(kr216::TrapCode::IllegalOperand, 0x0330);
        program.run(3);
        check(program.reg(14) == 0x0330, "divide by zero enters vector 3");
        expect_frame(program, "divide frame", 0x0206, 0);
    }
    // Vector 4: the null page and the reserved window.
    {
        Program program({0x52, 0x00, 0x00, 0x8E, 0x20});  // ld r2, [r0]
        program.vector(kr216::TrapCode::AddressError, 0x0340);
        program.run(2);
        check(program.reg(14) == 0x0340, "null-page access enters vector 4");
        expect_frame(program, "address frame", 0x0203, 0);
    }
    {
        // ldbu r2, [0xFF80] through the F1 absolute form (op 0 is the byte load, not a word
        // load; the access still enters the address-error vector).
        Program reserved({0xF1, 0x02, 0x80, 0xFF});
        reserved.vector(kr216::TrapCode::AddressError, 0x0360);
        reserved.run(1);
        check(reserved.reg(14) == 0x0360, "reserved-window access enters vector 4");
    }
}

void test_iret_restores() {
    Program program({0x72});  // brk
    program.vector(kr216::TrapCode::Breakpoint, 0x0300);
    program.machine.write_memory(0x0300, 0x77);  // iret
    program.run(1);                              // brk
    // A breakpoint saves the BRK's own address: IRET resumes the instruction, which is what a
    // debugger wants. A handler that wants to skip it advances [EFP+2].
    const std::uint16_t frame = static_cast<std::uint16_t>(kStartSp - 6);
    program.machine.write_memory_word(static_cast<std::uint16_t>(frame + 2), 0x0201);
    program.run(1);  // iret
    check(program.reg(14) == 0x0201, "IRET resumes at the handler-adjusted PC");
    check(program.reg(15) == kStartSp, "IRET restores SP");
    check(program.reg(12) == 0, "IRET restores EFP");
}

void test_iret_restores_flags() {
    Program program({0x72});
    program.vector(kr216::TrapCode::Breakpoint, 0x0300);
    program.machine.write_memory(0x0300, 0x77);
    // T stays clear so the IRET does not trace itself; the other bits must survive the round
    // trip through the frame.
    program.set(11, static_cast<std::uint16_t>(kZ | kN | kC | kI));
    program.run(2);  // brk, iret
    check(program.reg(11) == (kZ | kN | kC | kI), "IRET restores the flags exactly");
}

void test_trace() {
    // With T set, one instruction raises the breakpoint vector and saves the next PC.
    Program program({0x78, 0x00});  // rdcycle, nop
    program.vector(kr216::TrapCode::Breakpoint, 0x0300);
    program.machine.write_memory(0x0300, 0x77);  // iret
    program.set(11, kT);
    program.run(1);  // rdcycle, then the trace trap
    check(program.reg(14) == 0x0300, "trace raises vector 1");
    check(program.word(static_cast<std::uint16_t>(kStartSp - 4)) == 0x0201,
          "trace saves the next instruction address");
    // IRET restores T, so the IRET instruction itself is traced: the next trap saves the PC the
    // IRET returned to, which proves it resumed at 0x0201.
    program.run(1);  // iret, then its own trace trap
    check(program.reg(14) == 0x0300, "the traced IRET re-enters the handler");
    check(program.word(static_cast<std::uint16_t>(program.reg(12) + 2)) == 0x0201,
          "the IRET resumed at the instruction after the traced one");
}
void test_nested_traps() {
    // A handler that itself traps: the second frame chains through EFP.
    Program program({0x72});  // brk
    program.vector(kr216::TrapCode::Breakpoint, 0x0300);
    program.machine.write_memory(0x0300, 0x72);  // brk again inside the handler
    program.run(2);
    const std::uint16_t outer = static_cast<std::uint16_t>(kStartSp - 6);
    const std::uint16_t inner = static_cast<std::uint16_t>(outer - 6);
    check(program.reg(12) == inner, "nested trap builds a second frame");
    check(program.word(inner) == outer, "the inner frame chains to the outer EFP");
    check(program.word(static_cast<std::uint16_t>(inner + 2)) == 0x0300,
          "the inner frame saves the handler address");
}

void test_no_room_for_frame() {
    // SP too low for six bytes: the machine stops rather than recursing.
    Program program({0x72});
    program.vector(kr216::TrapCode::Breakpoint, 0x0300);
    program.set(15, 0x0002);
    program.run(1);
    check(program.machine.reason() == kr216::StopReason::Faulted,
          "a trap with no room for a frame faults");
    check(program.reg(12) == 0, "the failed frame leaves EFP untouched");

    // IRET with no frame is a fault, not a jump to address zero.
    Program iret({0x77});
    iret.run(1);
    check(iret.machine.reason() == kr216::StopReason::Faulted, "IRET without a frame faults");
}

void test_trap_record() {
    // A word read through the null page records the access, and the cascade that
    // follows a zero vector keeps the first cause instead of replacing it with the
    // fetch fault at PC 0.
    {
        Program program({0x8E, 0x23});  // ld r2, [r3]
        program.set(3, 0);
        program.run(1);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid, "a data fault is recorded");
        check(trap.code == kr216::TrapCode::AddressError, "the data fault is an address error");
        check(trap.address == 0, "the fault address is the null page");
        check(trap.width == 2, "the word read records its width");
        check(!trap.write, "a read records its direction");
        check(!trap.fetch, "a data fault is not a fetch");
        check(trap.pc == 0x0200, "the faulting instruction is the recorded PC");
        check(trap.sp == kStartSp, "the recorded SP is the pre-trap stack pointer");
        program.run(20000);
        check(program.machine.reason() == kr216::StopReason::Faulted,
              "a zero vector cascades to Faulted");
        check(program.machine.trap().code == kr216::TrapCode::AddressError &&
                  !program.machine.trap().fetch && program.machine.trap().address == 0,
              "the cascade keeps the first cause");
    }
    // A byte store records width 1 and the write direction.
    {
        Program program({0x92, 0x23});  // stb [r3], r2
        program.set(3, 0);
        program.run(1);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.address == 0 && trap.width == 1 && trap.write,
              "a byte store records width, address and direction");
    }
    // An undefined I/O register is an address error at that register.
    {
        Program program({0x8F, 0x23});  // st [r3], r2
        program.set(3, 0xFF06);
        program.run(1);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.address == 0xFF06 && trap.width == 2 && trap.write,
              "an undefined I/O register records the register address");
    }
    // A fetch fault marks itself as one.
    {
        Program program({0x00});
        program.set(14, 0);
        program.run(1);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.fetch && trap.address == 0 && trap.width == 1,
              "a fetch fault records fetch and its address");
        check(trap.pc == 0, "the fetch fault records the fetch PC");
    }
    // Breakpoint and illegal operand record their code and PC, no access details.
    {
        Program program({0x72});  // BRK
        program.vector(kr216::TrapCode::Breakpoint, 0x0300);
        program.run(1);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.code == kr216::TrapCode::Breakpoint && trap.pc == 0x0200 &&
                  trap.width == 0,
              "a breakpoint records its code and PC");
    }
    {
        Program program({0x52, 0x01, 0x00, 0x53, 0x00, 0x00, 0xD9, 0x23});  // div by zero
        program.run(3);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.code == kr216::TrapCode::IllegalOperand &&
                  trap.pc == 0x0206 && trap.width == 0,
              "an illegal operand records its code and PC");
    }
    // IRET clears the record: a later fault is a new report.
    {
        Program program({0x72, 0x77});  // BRK; IRET
        program.vector(kr216::TrapCode::Breakpoint, 0x0300);
        program.machine.write_memory(0x0300, 0x77);
        program.run(2);
        check(program.machine.reason() == kr216::StopReason::Running &&
                  !program.machine.trap().valid,
              "a successful IRET clears the trap record");
    }
}

void test_mmio_word_only() {
    const auto expect_address_error = [](Program& program, std::uint16_t address,
                                         std::uint8_t width, bool write,
                                         const char* what) {
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.code == kr216::TrapCode::AddressError &&
                  trap.address == address && trap.width == width && trap.write == write &&
                  !trap.fetch,
              what);
    };
    const auto read_next_console_word = [](Program& program, std::uint16_t expected,
                                           const char* what) {
        program.machine.write_memory(0x0480, 0x8E);  // ld r2, [r3]
        program.machine.write_memory(0x0481, 0x23);
        program.set(3, 0xFF02);
        program.set(14, 0x0480);
        program.run(1);
        check(program.reg(2) == expected, what);
    };

    // A 16-bit store to OUT calls the register handler once and emits exactly the low
    // byte; a 16-bit load of IN consumes exactly one byte.
    {
        Program program({0x53, 0x00, 0xFF, 0x52, 0x41, 0x01, 0x8F, 0x23});  // st [r3], r2
        program.run(3);
        check(program.machine.console_output() == "A",
              "a 16-bit OUT store emits exactly the low byte once");
        check(program.reg(14) == 0x0208 && !program.machine.trap().valid,
              "the valid 16-bit OUT store retires cleanly");
    }
    {
        Program program({0x53, 0x02, 0xFF, 0x8E, 0x23, 0x8E, 0x23});  // two ld r2, [r3]
        program.machine.set_console_input("ab");
        program.run(2);
        check(program.reg(2) == 'a', "a 16-bit IN read returns the next byte zero-extended");
        program.run(1);
        check(program.reg(2) == 'b', "a 16-bit IN read consumes exactly one byte");
    }
    {
        Program program({0x53, 0x02, 0xFF, 0x52, 0x41, 0x00, 0x8F, 0x23, 0x8E, 0x23});
        program.machine.set_console_input("z");
        program.run(4);
        check(program.reg(2) == 'z' && !program.machine.trap().valid,
              "a 16-bit store to IN is ignored and consumes no input");
    }

    // Byte accesses never reach a register handler, even at a listed register.
    {
        Program program({0x53, 0x02, 0xFF, 0x90, 0x23});  // ldbu r2, [r3]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.set_console_input("z");
        program.run(2);
        expect_address_error(program, 0xFF02, 1, false,
                             "a byte read of IN records width 1 and read direction");
        check(program.reg(14) == 0x0300, "a byte read of IN enters vector 4");
        read_next_console_word(program, 'z', "a rejected byte read of IN consumes no input");
    }
    {
        Program program({0x53, 0x00, 0xFF, 0x52, 0x41, 0x00, 0x92, 0x23});  // stb [r3], r2
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.run(3);
        expect_address_error(program, 0xFF00, 1, true,
                             "a byte write of OUT records width 1 and write direction");
        check(program.reg(14) == 0x0300 && program.machine.console_output().empty(),
              "a byte write of OUT traps without emitting a byte");
    }

    // Odd and boundary-straddling 16-bit accesses trap before touching either side.
    {
        Program program({0x53, 0x03, 0xFF, 0x8E, 0x23});  // ld r2, [r3]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.set_console_input("z");
        program.run(2);
        expect_address_error(program, 0xFF03, 2, false,
                             "an odd word read records width 2, address and read direction");
        check(program.reg(14) == 0x0300, "an odd word read enters vector 4");
        read_next_console_word(program, 'z', "an odd word read consumes no input");
    }
    {
        Program program({0x53, 0x21, 0xFF, 0x52, 0x01, 0x00, 0x8F, 0x23});
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.run(3);
        expect_address_error(program, 0xFF21, 2, true,
                             "an odd word write records width 2, address and write direction");
        check(program.reg(14) == 0x0300 &&
                  program.machine.reason() == kr216::StopReason::Running,
              "an odd word write to 0xFF21 traps without halting");
    }
    {
        Program program({0x53, 0xFF, 0xFE, 0x52, 0x41, 0x00, 0x8F, 0x23});  // st [0xFEFF], r2
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.write_memory(0xFEFF, 0xEE);
        program.run(3);
        expect_address_error(program, 0xFEFF, 2, true,
                             "a word write straddling 0xFEFF-0xFF00 records the base address");
        check(program.machine.read_memory(0xFEFF) == 0xEE &&
                  program.machine.console_output().empty(),
              "a boundary-straddling word store traps before touching either window");
    }

    // 32/64-bit FP accesses may not compose register commands: both widths trap with
    // the requested width, base address and direction, and leave OUT/IN untouched.
    {
        Program program({0x52, 0x00, 0xFF, 0xF4, 0x30, 0x20});  // fsts f0, [r2]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.state().f[0] = 0x4142434445464748ULL;
        program.run(2);
        expect_address_error(program, 0xFF00, 4, true,
                             "a 32-bit FSTS to OUT records width 4 and write direction");
        check(program.machine.console_output().empty() && program.reg(14) == 0x0300,
              "a 32-bit FSTS to OUT traps without emitting a byte");
    }
    {
        Program program({0x52, 0x00, 0xFF, 0xF4, 0x10, 0x20});  // fst f0, [r2]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.state().f[0] = 0x4142434445464748ULL;
        program.run(2);
        expect_address_error(program, 0xFF00, 8, true,
                             "a 64-bit FST to OUT records width 8 and write direction");
        check(program.machine.console_output().empty() && program.reg(14) == 0x0300,
              "a 64-bit FST to OUT traps without emitting a byte");
    }
    {
        Program program({0x52, 0x02, 0xFF, 0xF4, 0x20, 0x20});  // flds f0, [r2]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.set_console_input("z");
        program.run(2);
        expect_address_error(program, 0xFF02, 4, false,
                             "a 32-bit FLDS from IN records width 4 and read direction");
        read_next_console_word(program, 'z', "a rejected 32-bit FLDS consumes no input");
    }
    {
        Program program({0x52, 0x02, 0xFF, 0xF4, 0x00, 0x20});  // fld f0, [r2]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.set_console_input("z");
        program.run(2);
        expect_address_error(program, 0xFF02, 8, false,
                             "a 64-bit FLD from IN records width 8 and read direction");
        read_next_console_word(program, 'z', "a rejected 64-bit FLD consumes no input");
    }
    {
        Program program({0x52, 0xFE, 0xFE, 0xF4, 0x30, 0x20});  // fsts f0, [0xFEFE]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.machine.write_memory(0xFEFE, 0xEE);
        program.machine.write_memory(0xFEFF, 0xEE);
        program.run(2);
        expect_address_error(program, 0xFEFE, 4, true,
                             "a 32-bit FSTS straddling 0xFEFF-0xFF00 records the base address");
        check(program.machine.read_memory(0xFEFE) == 0xEE &&
                  program.machine.read_memory(0xFEFF) == 0xEE &&
                  program.machine.console_output().empty(),
              "a boundary-straddling 32-bit store traps before touching memory");
    }
    {
        Program program({0x52, 0xFC, 0xFE, 0xF4, 0x10, 0x20});  // fst f0, [0xFEFC]
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        for (std::uint16_t address = 0xFEFC; address < 0xFF00; ++address) {
            program.machine.write_memory(address, 0xEE);
        }
        program.run(2);
        expect_address_error(program, 0xFEFC, 8, true,
                             "a 64-bit FST straddling 0xFEFF-0xFF00 records the base address");
        bool untouched = program.machine.console_output().empty();
        for (std::uint16_t address = 0xFEFC; address < 0xFF00; ++address) {
            untouched = untouched && program.machine.read_memory(address) == 0xEE;
        }
        check(untouched, "a boundary-straddling 64-bit store traps before touching memory");
    }

    // An instruction fetch from the I/O window is a width-1 fetch fault.
    {
        Program program({0x71});
        program.vector(kr216::TrapCode::AddressError, 0x0300);
        program.set(14, 0xFF00);
        program.run(1);
        const kr216::Trap& trap = program.machine.trap();
        check(trap.valid && trap.code == kr216::TrapCode::AddressError &&
                  trap.fetch && trap.address == 0xFF00 && trap.width == 1 &&
                  !trap.write && trap.pc == 0xFF00,
              "an instruction fetch from the I/O window records a width-1 fetch fault");
        check(program.reg(14) == 0x0300, "a fetch from the I/O window enters vector 4");
    }
}

}  // namespace

int main() {
    test_each_vector();
    test_iret_restores();
    test_iret_restores_flags();
    test_trace();
    test_nested_traps();
    test_no_room_for_frame();
    test_trap_record();
    test_mmio_word_only();

    if (failures != 0) {
        std::fprintf(stderr, "traps_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("traps_test: traps passed\n");
    return 0;
}
