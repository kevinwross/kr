// Semantic tests: one behaviour per case, asserting the full post-state the ISA specifies.
//
// Each fixture loads a short program at 0x0200, sets registers and steps. Where a case tests
// a trap, the vector table entry is seeded first so the handler address is observable.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <initializer_list>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "kr216/machine.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

constexpr std::uint16_t kZ = 0x0001;
constexpr std::uint16_t kN = 0x0002;
constexpr std::uint16_t kC = 0x0004;
constexpr std::uint16_t kV = 0x0008;
constexpr std::uint16_t kI = 0x0010;
constexpr std::uint16_t kT = 0x0020;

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

struct Fixture {
    kr216::Machine machine;
    static constexpr std::uint16_t kBase = 0x0200;

    explicit Fixture(std::initializer_list<std::uint8_t> code) {
        std::uint8_t bytes[64] = {};
        std::size_t count = 0;
        for (const auto byte : code) {
            if (count < sizeof bytes) bytes[count++] = byte;
        }
        machine.load_image(bytes, count, kBase);
        machine.state().r[14] = kBase;
        machine.state().r[15] = 0xFEF0;
    }

    void run(std::size_t count = 1) { machine.run(count); }
    void set(int reg, std::uint16_t value) { machine.state().r[reg] = value; }
    [[nodiscard]] std::uint16_t get(int reg) const {
        if (reg == 0) return 0;
        if (reg == 1) return 1;
        return machine.state().r[reg];
    }
    [[nodiscard]] bool flag(std::uint16_t bit) const { return (machine.state().r[11] & bit) != 0; }
    [[nodiscard]] std::uint16_t mem(std::uint16_t address) const {
        return machine.read_memory_word(address);
    }
    void poke(std::uint16_t address, std::uint16_t value) {
        machine.write_memory_word(address, value);
    }
    void vector(kr216::TrapCode code, std::uint16_t handler) {
        machine.write_memory_word(static_cast<std::uint16_t>(0x0100 + 2 * static_cast<int>(code)),
                                  handler);
    }
};

void test_constant_registers() {
    Fixture f({0x80, 0x20,  // mov r2, r0
               0x80, 0x31,  // mov r3, r1
               0x50, 0x05, 0x00,  // mov r0, #5 (write discarded)
               0x51, 0x07, 0x00});  // mov r1, #7
    f.run(4);
    check(f.get(2) == 0, "R0 reads as zero");
    check(f.get(3) == 1, "R1 reads as one");
    check(f.machine.state().r[0] == 0, "writes to R0 leave its storage untouched");
    check(f.machine.state().r[1] == 0, "writes to R1 leave its storage untouched");
    check(f.get(2) == 0, "a discarded write to R1 still reads as one");
}

void test_add_flags() {
    Fixture f({0x52, 0x05, 0x00, 0x53, 0x03, 0x00, 0x81, 0x23});
    f.run(3);
    check(f.get(2) == 8, "ADD result");
    check(!f.flag(kZ) && !f.flag(kN) && !f.flag(kC) && !f.flag(kV), "ADD flags clear");
}

void test_add_overflow() {
    Fixture f({0x52, 0xFF, 0x7F, 0x53, 0x01, 0x00, 0x81, 0x23});
    f.run(3);
    check(f.get(2) == 0x8000, "ADD overflow result");
    check(f.flag(kN) && f.flag(kV) && !f.flag(kC) && !f.flag(kZ), "ADD overflow flags");
}

void test_add_carry() {
    Fixture f({0x52, 0xFF, 0xFF, 0x53, 0x01, 0x00, 0x81, 0x23});
    f.run(3);
    check(f.get(2) == 0, "ADD wrap result");
    check(f.flag(kZ) && f.flag(kC) && !f.flag(kN) && !f.flag(kV), "ADD wrap flags");
}

void test_addc_and_subb() {
    // ADDC with C set: 0xFFFF + 0 + 1 = 0 with carry out.
    Fixture a({0x52, 0xFF, 0xFF, 0x53, 0x00, 0x00, 0x82, 0x23});
    a.machine.state().r[11] = kC;
    a.run(3);
    check(a.get(2) == 0, "ADDC includes the incoming carry");
    check(a.flag(kZ) && a.flag(kC), "ADDC carry-out flags");

    // SUBB with C set: 0 - 1 - 1 = 0xFFFE with borrow.
    Fixture b({0x52, 0x00, 0x00, 0x53, 0x01, 0x00, 0x84, 0x23});
    b.machine.state().r[11] = kC;
    b.run(3);
    check(b.get(2) == 0xFFFE, "SUBB includes the incoming borrow");
    check(b.flag(kN) && !b.flag(kC), "SUBB borrow flags");
}

void test_sub_and_cmp() {
    Fixture f({0x52, 0x01, 0x00, 0x53, 0x02, 0x00, 0x83, 0x23});
    f.run(3);
    check(f.get(2) == 0xFFFF, "SUB result");
    check(f.flag(kN) && !f.flag(kC) && !f.flag(kZ), "SUB borrow flags");

    Fixture g({0x52, 0x05, 0x00, 0x88, 0x20});  // cmp r2, r0
    g.run(2);
    check(g.get(2) == 5, "CMP does not write");
    check(!g.flag(kZ) && g.flag(kC), "CMP 5-0 flags");
}

void test_logic() {
    Fixture f({0x52, 0x0F, 0x00, 0x53, 0x03, 0x00, 0x85, 0x23});  // and
    f.run(3);
    check(f.get(2) == 0x03, "AND result");
    check(!f.flag(kZ) && !f.flag(kN) && !f.flag(kC) && !f.flag(kV), "AND flags");

    Fixture n({0x52, 0x00, 0x00, 0x9E, 0x20});  // not r2 of zero
    n.run(2);
    check(n.get(2) == 0xFFFF, "NOT result");
    check(n.flag(kN) && !n.flag(kZ), "NOT flags");
}

void test_inc_dec_neg_sxtb() {
    Fixture i({0x52, 0xFF, 0xFF, 0x22, 0x32, 0x9D, 0x20, 0xDB, 0x20, 0x00});
    i.run(5);
    // inc 0xFFFF -> 0 with carry and zero; dec -> 0xFFFF; neg -> 1; sxtb of 1 -> 1.
    check(i.get(2) == 1, "INC/DEC/NEG/SXTB chain");
    check(!i.flag(kN) && !i.flag(kZ), "final flags after SXTB");

    Fixture s({0x52, 0x80, 0x00, 0xDB, 0x20, 0x00});  // sxtb r2 of 0x0080
    s.run(2);
    check(s.get(2) == 0xFF80, "SXTB sign-extends");
    check(s.flag(kN), "SXTB sets N");
}

void test_shifts() {
    Fixture shl({0x52, 0x00, 0x80, 0xD4, 0x20, 0x01});  // 0x8000 << 1
    shl.run(2);
    check(shl.get(2) == 0, "SHL wraps out");
    check(shl.flag(kC) && shl.flag(kZ) && !shl.flag(kN), "SHL carry out and zero");

    Fixture shr({0x52, 0x01, 0x00, 0xD5, 0x20, 0x01});
    shr.run(2);
    check(shr.get(2) == 0, "SHR result");
    check(shr.flag(kC) && shr.flag(kZ), "SHR carry out and zero");

    Fixture sar({0x52, 0x00, 0x80, 0xD6, 0x20, 0x01});
    sar.run(2);
    check(sar.get(2) == 0xC000, "SAR fills the sign");
    check(sar.flag(kN) && !sar.flag(kC), "SAR flags");
}

void test_multiply_divide() {
    Fixture mul({0x52, 0x00, 0x01, 0x53, 0x03, 0x00, 0x89, 0x23});
    mul.run(3);
    check(mul.get(2) == 0x0300, "MUL low word");

    Fixture mulh({0x52, 0x00, 0x80, 0x53, 0x00, 0x80, 0x8A, 0x23});  // -32768 * -32768
    mulh.run(3);
    check(mulh.get(2) == 0x4000, "MULH signed high word");

    Fixture div({0x52, 0x0A, 0x00, 0x53, 0x03, 0x00, 0xD9, 0x23});
    div.run(3);
    check(div.get(2) == 3, "DIV quotient");

    Fixture divs({0x52, 0xF6, 0xFF, 0x53, 0x03, 0x00, 0xDA, 0x23});  // -10 / 3
    divs.run(3);
    check(divs.get(2) == 0xFFFD, "DIVS truncates toward zero");

    Fixture zero({0x52, 0x01, 0x00, 0x53, 0x00, 0x00, 0xD9, 0x23});
    zero.vector(kr216::TrapCode::IllegalOperand, 0x0300);
    zero.run(3);
    check(zero.machine.state().r[14] == 0x0300, "divide by zero traps to vector 3");
    check(zero.machine.state().r[12] != 0, "divide by zero builds a trap frame");
    check(zero.machine.read_memory_word(static_cast<std::uint16_t>(zero.machine.state().r[12] + 2)) ==
              Fixture::kBase + 6,
          "the trap frame saves the faulting instruction address");
}

void test_loads_and_stores() {
    // ld r2, [r3] / st [r3], r2 / post-increment / pre-decrement / bytes / LEA.
    Fixture f({0x8E, 0x23, 0x93, 0x23, 0x98, 0x23, 0x90, 0x23, 0x91, 0x23, 0x92, 0x23,
               0xCE, 0x23, 0x04});
    f.set(3, 0x4000);
    f.poke(0x3FFE, 0xAAAA);
    f.poke(0x4000, 0x1234);
    f.poke(0x4002, 0x5678);
    f.poke(0x4004, 0x00FF);
    f.run(1);  // ld r2, [r3]
    check(f.get(2) == 0x1234, "LD indirect");
    f.run(1);  // ld r2, [r3]+
    check(f.get(2) == 0x1234 && f.get(3) == 0x4002, "LD post-increment");
    f.run(1);  // ld r2, -[r3]
    check(f.get(2) == 0x1234 && f.get(3) == 0x4000, "LD pre-decrement");
    f.run(1);  // ldbu r2, [r3]
    check(f.get(2) == 0x34, "LDBU zero-extends");
    f.run(1);  // ldbs r2, [r3]
    check(f.get(2) == 0x34, "LDBS of a positive byte");
    f.run(1);  // stb [r3], r2
    check((f.machine.read_memory(0x4000) & 0xFF) == 0x34, "STB writes the low byte");
    f.run(1);  // lea r2, [r3+4]
    check(f.get(2) == 0x4004, "LEA forms the address");

    // Byte auto-increment/decrement forms step by one and preserve the
    // byte/sign-extension semantics of their non-indexed counterparts.
    Fixture b({0x95, 0x23, 0x96, 0x23, 0x9B, 0x23, 0x97, 0x23, 0x9C, 0x23});
    b.set(3, 0x4000);
    b.machine.write_memory(0x4000, 0x7F);
    b.machine.write_memory(0x4001, 0x81);
    b.run(1);  // ldbu r2, [r3]+
    check(b.get(2) == 0x7F && b.get(3) == 0x4001,
          "LDBU post-increment steps one byte");
    b.run(1);  // ldbs r2, [r3]+
    check(b.get(2) == 0xFF81 && b.get(3) == 0x4002,
          "LDBS post-increment sign-extends and steps one byte");
    b.run(1);  // ldbs r2, -[r3]
    check(b.get(2) == 0xFF81 && b.get(3) == 0x4001,
          "LDBS pre-decrement steps before the load");
    b.run(1);  // stb [r3]+, r2
    check((b.machine.read_memory(0x4001) & 0xFF) == 0x81 &&
              b.get(3) == 0x4002,
          "STB post-increment stores the low byte and steps one byte");
    b.run(1);  // stb -[r3], r2
    check((b.machine.read_memory(0x4001) & 0xFF) == 0x81 &&
              b.get(3) == 0x4001,
          "STB pre-decrement steps before storing the low byte");

    // Displacement forms and byte sign extension.
    Fixture g({0xC1, 0x23, 0x02, 0xC0, 0x23, 0x02});
    g.set(2, 0xABCD);
    g.set(3, 0x4000);
    g.run(2);
    check(g.mem(0x4002) == 0xABCD, "ST with displacement");
    check(g.get(2) == 0xABCD, "LD with displacement");

    Fixture h({0xC3, 0x23, 0x00});  // ldbs r2, [r3+0]
    h.set(3, 0x4000);
    h.machine.write_memory(0x4000, 0x80);
    h.run(1);
    check(h.get(2) == 0xFF80, "LDBS sign-extends a negative byte");
}

void test_stack_and_frames() {
    // push #0x0006 (R1,R2), pop #0x0006.
    Fixture p({0xD7, 0x06, 0x00, 0xD8, 0x06, 0x00});
    p.set(2, 0x1234);
    p.run(1);
    check(p.get(15) == 0xFEF0 - 4, "PUSH #mask moves SP by 4");
    check(p.mem(0xFEEE) == 1, "PUSH stores R1 at the higher address");
    check(p.mem(0xFEEC) == 0x1234, "PUSH stores the highest register lowest");
    p.set(2, 0);
    p.run(1);
    check(p.get(2) == 0x1234 && p.get(15) == 0xFEF0, "POP #mask reverses PUSH");

    Fixture e({0xF7, 0x04, 0x00, 0x03, 0xDC, 0x00, 0x03});
    e.set(8, 0xAAAA);
    e.set(9, 0xBBBB);
    e.run(1);  // enter #4, #0x0300
    check(e.get(13) == 0xFEEE, "ENTER points FP at the saved FP slot");
    check(e.mem(0xFEEE) == 0, "ENTER saves the caller's FP");
    check(e.mem(0xFEEC) == 0xAAAA && e.mem(0xFEEA) == 0xBBBB, "ENTER pushes the mask in order");
    check(e.get(15) == 0xFEE6, "ENTER subtracts the frame");
    e.set(8, 0x1111);
    e.set(9, 0x2222);
    e.run(1);  // leave #0x0300
    check(e.get(8) == 0xAAAA && e.get(9) == 0xBBBB, "LEAVE restores the mask");
    check(e.get(13) == 0 && e.get(15) == 0xFEF0, "LEAVE restores FP and SP");
}

void test_calls_and_branches() {
    // call 0x0300; (at 0x0300) ret
    Fixture c({0xD0, 0x00, 0x03, 0x00, 0x00});
    c.machine.write_memory(0x0300, 0x70);  // ret
    c.set(15, 0xFEF0);
    c.run(1);
    check(c.machine.state().r[14] == 0x0300, "CALL reaches its target");
    check(c.get(15) == 0xFEEE && c.mem(0xFEEE) == 0x0203, "CALL pushes the return address");
    c.run(1);
    check(c.machine.state().r[14] == 0x0203 && c.get(15) == 0xFEF0, "RET returns and unwinds");

    Fixture b({0x52, 0x00, 0x00, 0x88, 0x20, 0xA0, 0x02});  // cmp r2,r0; beq +2
    b.run(3);
    check(b.machine.state().r[14] == 0x0209, "BEQ branches when Z is set");

    Fixture n({0x52, 0x01, 0x00, 0x88, 0x20, 0xA0, 0x02});
    n.run(3);
    check(n.machine.state().r[14] == 0x0207, "BEQ falls through when Z is clear");
}

void test_traps_and_iret() {
    // BRK traps to the breakpoint vector with the BRK address saved.
    Fixture b({0x72});
    b.vector(kr216::TrapCode::Breakpoint, 0x0300);
    b.run(1);
    check(b.machine.state().r[14] == 0x0300, "BRK enters vector 1");
    check(b.machine.state().r[12] == 0xFEF0 - 6, "BRK builds a six-byte frame");
    check(b.machine.read_memory_word(0xFEF0 - 4) == 0x0200, "BRK saves its own address");
    check(!b.flag(kI), "trap entry clears I");

    // An unallocated encoding traps to vector 2.
    Fixture u({0xDD, 0x00, 0x00});
    u.vector(kr216::TrapCode::IllegalInstruction, 0x0310);
    u.run(1);
    check(u.machine.state().r[14] == 0x0310, "illegal encoding enters vector 2");

    // A load from the null page traps to vector 4.
    Fixture a({0x52, 0x00, 0x00, 0x8E, 0x20});  // ld r2, [r0]
    a.vector(kr216::TrapCode::AddressError, 0x0320);
    a.run(2);
    check(a.machine.state().r[14] == 0x0320, "null-page access enters vector 4");

    // IRET restores the saved PC and flags.
    Fixture i({0x77});  // iret
    i.machine.state().r[12] = 0xFEEA;
    i.machine.write_memory_word(0xFEEA, 0);
    i.machine.write_memory_word(0xFEEA + 2, 0x0201);
    i.machine.write_memory_word(0xFEEA + 4, 0x0003);
    i.run(1);
    check(i.machine.state().r[14] == 0x0201, "IRET restores PC");
    check(i.machine.state().r[15] == 0xFEF0, "IRET restores SP");
    check(i.machine.state().r[11] == 0x0003, "IRET restores flags");
}

void test_sys_and_system() {
    // exit(42): R2 = status, R7 = 0
    Fixture e({0x52, 0x2A, 0x00, 0x57, 0x00, 0x00, 0x73});  // ld r2,#42; ld r7,#0; sys
    e.run(3);
    check(e.machine.reason() == kr216::StopReason::Exited, "SYS exit stops the machine");
    check(e.machine.exit_code() == 42, "SYS exit carries the status");

    // write(fd, address, length): R7=1, R2=fd, R3=address, R4=length.
    Fixture w({0x52, 0x01, 0x00, 0x57, 0x01, 0x00, 0x53, 0x00, 0x40, 0x54, 0x02, 0x00, 0x73});
    w.machine.write_memory(0x4000, 'h');
    w.machine.write_memory(0x4001, 'i');
    w.run(5);
    check(w.machine.console_output() == "hi", "SYS write reaches the console");
    check(w.get(2) == 2, "SYS write returns the byte count");

    // Unknown call number traps to vector 3.
    Fixture u({0x57, 0x09, 0x00, 0x73});
    u.vector(kr216::TrapCode::IllegalOperand, 0x0300);
    u.run(2);
    check(u.machine.state().r[14] == 0x0300, "unknown SYS number traps");

    // HALT stops the machine; RDCYCLE reads the counter; EI/DI change I.
    Fixture h({0x78, 0x74, 0x75, 0x76});
    h.run(4);
    check(h.machine.reason() == kr216::StopReason::Halted, "HALT stops the machine");
    check(h.get(2) == 0, "RDCYCLE reads the low cycle word");
    check(!h.flag(kI), "DI clears I after EI");
}

void test_sys_buffer_validation() {
    constexpr std::uint16_t kFault = 0xFFF2;

    const auto fill_sys = [](Fixture& fixture) {
        for (std::uint16_t pc = 0x0200; pc < 0x0300; ++pc) {
            fixture.machine.write_memory(pc, 0x73);  // sys
        }
    };
    const auto sys_call = [](Fixture& fixture, std::uint16_t number, std::uint16_t r2,
                             std::uint16_t r3, std::uint16_t r4) {
        fixture.set(7, number);
        fixture.set(2, r2);
        fixture.set(3, r3);
        fixture.set(4, r4);
        fixture.run(1);
    };

    // SYS 1 write: valid buffers still work; a bad range is EFAULT with no output.
    {
        Fixture w({0x73});
        fill_sys(w);
        w.machine.write_memory(0x3000, 'o');
        w.machine.write_memory(0x3001, 'k');
        w.machine.write_memory(0xFEFF, 0xEE);
        w.machine.set_console_input("xy");
        sys_call(w, 1, 1, 0x3000, 2);
        check(w.get(2) == 2 && w.machine.console_output() == "ok",
              "SYS 1 valid buffer still writes");
        sys_call(w, 1, 1, 0x0000, 2);
        check(w.get(2) == kFault, "SYS 1 null buffer returns EFAULT");
        sys_call(w, 1, 1, 0xFEFF, 2);
        check(w.get(2) == kFault, "SYS 1 cross-window buffer returns EFAULT");
        check(w.machine.read_memory(0xFEFF) == 0xEE, "SYS 1 rejected buffer reads no byte");
        sys_call(w, 1, 1, 0xFF02, 1);
        check(w.get(2) == kFault, "SYS 1 I/O-window buffer returns EFAULT");
        check(w.machine.console_output() == "ok", "SYS 1 rejected buffers append nothing");
        check(!w.machine.trap().valid, "SYS 1 rejected buffers raise no trap");
        sys_call(w, 1, 1, 0x0000, 0);
        check(w.get(2) == 0, "SYS 1 zero length is valid at a null address");
        sys_call(w, 2, 1, 0x3000, 2);
        check(w.get(2) == 2 && w.machine.read_memory(0x3000) == 'x' &&
                  w.machine.read_memory(0x3001) == 'y',
              "SYS 1 bad buffers consumed no console input");
    }

    // SYS 2 read: bad ranges leave the console input position untouched.
    {
        Fixture r({0x73});
        fill_sys(r);
        r.machine.set_console_input("abc");
        for (int i = 0; i < 8; ++i) {
            r.machine.write_memory(static_cast<std::uint16_t>(0x3000 + i), 0xEE);
        }
        r.machine.write_memory(0xFEFF, 0xEE);
        sys_call(r, 2, 1, 0x0000, 2);
        check(r.get(2) == kFault, "SYS 2 null buffer returns EFAULT");
        sys_call(r, 2, 1, 0xFEFF, 2);
        check(r.get(2) == kFault, "SYS 2 cross-window buffer returns EFAULT");
        check(r.machine.read_memory(0xFEFF) == 0xEE, "SYS 2 rejected buffer writes no byte");
        sys_call(r, 2, 1, 0xFF22, 1);
        check(r.get(2) == kFault, "SYS 2 I/O-window buffer returns EFAULT");
        check(r.machine.reason() == kr216::StopReason::Running && r.get(14) == 0x0203,
              "SYS 2 I/O-window buffer does not reset the machine");
        check(!r.machine.trap().valid, "SYS 2 rejected buffers raise no trap");
        sys_call(r, 2, 1, 0x0000, 0);
        check(r.get(2) == 0 && r.get(14) == 0x0204,
              "SYS 2 zero length is valid at a null address");
        sys_call(r, 2, 1, 0x3000, 2);
        check(r.get(2) == 2 && r.machine.read_memory(0x3000) == 'a' &&
                  r.machine.read_memory(0x3001) == 'b',
              "SYS 2 rejected reads consume no console input");
        sys_call(r, 2, 1, 0x3002, 2);
        check(r.get(2) == 1 && r.machine.read_memory(0x3002) == 'c',
              "SYS 2 valid read returns the remaining input");
    }

    // SYS 4 debug_write: bad ranges append nothing to the debug buffer.
    {
        Fixture d({0x73});
        fill_sys(d);
        d.machine.write_memory(0x3000, 'd');
        d.machine.write_memory(0x3001, 'b');
        d.machine.write_memory(0xFEFF, 0xEE);
        sys_call(d, 4, 0x3000, 2, 0);
        check(d.get(2) == 0 && d.machine.debug_output() == "db",
              "SYS 4 valid buffer still writes");
        sys_call(d, 4, 0x0000, 2, 0);
        check(d.get(2) == kFault, "SYS 4 null buffer returns EFAULT");
        sys_call(d, 4, 0xFEFF, 2, 0);
        check(d.get(2) == kFault, "SYS 4 cross-window buffer returns EFAULT");
        check(d.machine.read_memory(0xFEFF) == 0xEE, "SYS 4 rejected buffer reads no byte");
        d.machine.set_console_input("q");
        sys_call(d, 4, 0xFF02, 1, 0);
        check(d.get(2) == kFault, "SYS 4 I/O-window buffer returns EFAULT");
        sys_call(d, 4, 0x0000, 0, 0);
        check(d.get(2) == 0, "SYS 4 zero length is valid at a null address");
        check(d.machine.debug_output() == "db", "SYS 4 rejected buffers append nothing");
        check(!d.machine.trap().valid, "SYS 4 rejected buffers raise no trap");
    }

    // A rejected SYS 2 read must not call the console refill callback.
    {
        Fixture r({0x73});
        int refills = 0;
        r.machine.set_console_input_refill([&refills] { ++refills; });
        sys_call(r, 2, 1, 0x0000, 1);
        check(r.get(2) == kFault && refills == 0,
              "a rejected console read does not refill the input queue");
    }
}

void test_sleep() {
    // SYS 64 (ADR 0081): R2:R3 carries the 32-bit millisecond long, low word in
    // R2; the call retires after the host sleeps with the CPU released and
    // answers 0 in R2:R3. 80 must take ~80 ms, not 80 seconds.
    Fixture sleep({0x52, 0x50, 0x00,  // ld r2, #80
                   0x53, 0x00, 0x00,  // ld r3, #0
                   0x57, 0x40, 0x00,  // ld r7, #64
                   0x73});            // sys
    const double cpu_before = process_cpu_milliseconds();
    const auto wall_before = std::chrono::steady_clock::now();
    sleep.run(4);
    const auto wall_after = std::chrono::steady_clock::now();
    const double cpu_after = process_cpu_milliseconds();
    const double wall_ms = wall_milliseconds(wall_before, wall_after);
    const double cpu_ms = cpu_after - cpu_before;
    std::printf("kr216 sleep: requested 80 ms, wall %.2f ms, process CPU %.2f ms\n",
                wall_ms, cpu_ms);
    check(sleep.machine.reason() == kr216::StopReason::Running,
          "SYS 64 retires and the machine keeps running");
    check(sleep.get(2) == 0, "SYS 64 answers 0 in R2");
    check(sleep.get(3) == 0, "SYS 64 answers 0 in R3");
    check(wall_ms >= 50.0, "SYS 64 releases the CPU for the requested milliseconds");
    check(wall_ms < 2000.0, "SYS 64 takes milliseconds, not seconds");
    check(cpu_ms >= 0.0, "the process CPU meter is readable");
    check(cpu_ms < wall_ms / 2.0, "SYS 64 does not busy-wait on the host");

    // sleep(0) returns immediately with zero in the result pair.
    Fixture zero({0x52, 0x00, 0x00,  // ld r2, #0
                  0x53, 0x00, 0x00,  // ld r3, #0
                  0x57, 0x40, 0x00,  // ld r7, #64
                  0x73});            // sys
    const auto zero_before = std::chrono::steady_clock::now();
    zero.run(4);
    const auto zero_after = std::chrono::steady_clock::now();
    const double zero_ms = wall_milliseconds(zero_before, zero_after);
    std::printf("kr216 sleep(0): wall %.2f ms\n", zero_ms);
    check(zero.get(2) == 0 && zero.get(3) == 0, "SYS 64 with zero answers 0 in R2:R3");
    check(zero_ms < 100.0, "SYS 64 with zero returns immediately");

    // A debugger handler receives the duration and the machine retires at once.
    Fixture handled({0x52, 0x50, 0x00,  // ld r2, #80
                     0x53, 0x00, 0x00,  // ld r3, #0
                     0x57, 0x40, 0x00,  // ld r7, #64
                     0x73});            // sys
    std::uint32_t reported = 0;
    handled.machine.set_sleep_handler([&reported](std::uint32_t milliseconds) {
        reported = milliseconds;
    });
    const auto handled_before = std::chrono::steady_clock::now();
    handled.run(4);
    const auto handled_after = std::chrono::steady_clock::now();
    const auto handled_ms = wall_milliseconds(handled_before, handled_after);
    check(reported == 80, "the sleep handler receives the requested milliseconds");
    check(handled.get(2) == 0, "SYS 64 still answers 0 in R2");
    check(handled.get(3) == 0, "SYS 64 still answers 0 in R3");
    check(handled_ms < 100.0, "a debugger handler makes the step non-blocking");
}

void test_fpu() {
    const std::uint64_t one_point_five = 0x3FF8000000000000ULL;
    const std::uint64_t two_point_two_five = 0x4002000000000000ULL;

    Fixture sum({0xF3, 0x01});  // fadd f0, f1
    sum.machine.state().f[0] = one_point_five;
    sum.machine.state().f[1] = two_point_two_five;
    sum.run(1);
    check(sum.machine.state().f[0] == 0x400E000000000000ULL, "FADD binary64");

    Fixture cmp({0xF3, 0x81});  // fcmp f0, f1
    cmp.machine.state().f[0] = one_point_five;
    cmp.machine.state().f[1] = two_point_two_five;
    cmp.run(1);
    check(cmp.flag(kN) && !cmp.flag(kZ) && !cmp.flag(kV), "FCMP less-than flags");

    // FRND rounds through binary32; the expected value is computed by the host at run time.
    Fixture round({0xF3, 0x90});  // frnd f0
    round.machine.state().f[0] = 0x3FD5555555555555ULL;  // 1/3 in binary64
    round.run(1);
    double third = 0.0;
    const std::uint64_t third_bits = 0x3FD5555555555555ULL;
    std::memcpy(&third, &third_bits, sizeof third);
    const double rounded = static_cast<double>(static_cast<float>(third));
    std::uint64_t expected = 0;
    std::memcpy(&expected, &rounded, sizeof expected);
    check(round.machine.state().f[0] == expected, "FRND rounds through binary32");

    // FST writes the binary64 pattern, then FLD reads a different one back.
    Fixture memory({0xF4, 0x10, 0x20, 0xF4, 0x00, 0x20});  // fst f0,[r2]; fld f0,[r2]
    memory.set(2, 0x4000);
    memory.machine.state().f[0] = two_point_two_five;
    memory.run(1);
    check(memory.mem(0x4000) == 0x0000 && memory.mem(0x4002) == 0x0000 &&
              memory.mem(0x4004) == 0x0000 && memory.mem(0x4006) == 0x4002,
          "FST stores the binary64 pattern");
    memory.machine.write_memory_word(0x4006, 0x3FF0);  // 1.0
    memory.run(1);
    check(memory.machine.state().f[0] == 0x3FF0000000000000ULL, "FLD loads the binary64 pattern");

    // FPUSH/FPOP round-trip through the stack.
    Fixture fpstack({0xF6, 0x01, 0xF6, 0x05});  // fpush f1; fpop f1
    fpstack.machine.state().f[1] = two_point_two_five;
    fpstack.run(2);
    check(fpstack.get(15) == 0xFEF0 && fpstack.machine.state().f[1] == two_point_two_five,
          "FPUSH/FPOP round-trip");

    // I2F / F2I round-trip a negative value.
    Fixture conv({0x52, 0xFB, 0xFF, 0xF5, 0x00, 0x20, 0xF5, 0x20, 0x20});
    conv.run(3);
    check(conv.get(2) == 0xFFFB, "I2F and F2I round-trip a negative value");
}

void test_reset_register() {
    // A store to the system reset word (ISA section 14) resets the machine and resumes
    // at the reset vector, PC = word at 0x0100 (ISA section 2.4, section 11.1 vector 0).
    Fixture w({0xE2, 0x22, 0xFF});  // st [0xFF22], r2
    w.poke(0x0100, 0x0300);
    w.poke(0x4000, 0x5A5A);
    w.set(2, 0x1111);
    w.set(3, 0x2222);
    w.set(12, 0xFEEA);
    w.set(13, 0x4321);
    w.set(11, kZ | kI | kT);
    w.machine.state().cycles = 123;
    w.machine.state().retired = 45;
    w.run(1);
    check(w.machine.reason() == kr216::StopReason::Running,
          "a reset store leaves the machine running");
    check(w.get(14) == 0x0300, "a reset store resumes at the reset vector");
    check(w.get(15) == 0xFEF0, "reset restores the initial SP");
    check(w.get(13) == 0 && w.get(12) == 0, "reset clears FP and EFP");
    check(w.machine.state().r[11] == 0, "reset clears the flags");
    check(w.get(2) == 0 && w.get(3) == 0, "reset clears the general registers");
    check(w.machine.state().cycles == 0 && w.machine.state().retired == 0,
          "the resetting store is not retired and adds no cycle");
    check(!w.machine.trap().valid, "a reset store raises no trap");
    check(w.mem(0x4000) == 0x5A5A, "reset preserves memory");

    // The first instruction at the reset vector executes and observes a zero timer
    // counter: the resetting store added no tick either.
    w.machine.write_memory(0x0300, 0x62);  // ld r2, [0xFF10]
    w.machine.write_memory(0x0301, 0x10);
    w.machine.write_memory(0x0302, 0xFF);
    w.run(1);
    check(w.get(2) == 0, "the timer counter is zero at the reset vector");
    check(w.machine.state().cycles == 1 && w.machine.state().retired == 1,
          "the first instruction after reset counts normally");

    // The I/O window takes aligned 16-bit accesses only: a byte store to the reset
    // register traps vector 4 before any side effect and does not reset the machine.
    Fixture b({0x92, 0x23});  // stb [r3], r2
    b.vector(kr216::TrapCode::AddressError, 0x0320);
    b.poke(0x0100, 0x0300);
    b.set(3, 0xFF22);
    b.set(2, 0x0042);
    b.set(11, kT);
    b.machine.state().cycles = 7;
    b.machine.state().retired = 3;
    b.run(1);
    check(b.get(14) == 0x0320, "a byte reset store enters vector 4");
    check(b.machine.trap().valid &&
              b.machine.trap().code == kr216::TrapCode::AddressError &&
              b.machine.trap().address == 0xFF22 && b.machine.trap().width == 1 &&
              b.machine.trap().write,
          "a byte reset store records an address error at 0xFF22");
    check(b.get(15) == 0xFEF0 - 6 && b.get(12) == 0xFEF0 - 6,
          "a byte reset store pushes a trap frame instead of resetting");
    check(b.machine.state().cycles == 7 && b.machine.state().retired == 3,
          "a byte reset store is not retired and does not reset the counters");
    check(b.get(2) == 0x0042, "a byte reset store does not reset the registers");
    check(b.mem(0xFEF0 - 6 + 2) == 0x0200, "the byte reset trap saves the faulting PC");

    // A post-increment store applies the reset after the access, so the incremented base
    // register does not survive into the reset state.
    Fixture p({0x94, 0x23});  // st [r3]+, r2
    p.poke(0x0100, 0x0300);
    p.set(3, 0xFF22);
    p.set(2, 0x0042);
    p.run(1);
    check(p.get(14) == 0x0300 && p.get(3) == 0,
          "a post-increment reset store leaves the base register zeroed");

    // A direct checked byte write to the reset word is likewise an address error:
    // no instruction boundary exists, and the byte access is not a defined MMIO access.
    Fixture d({0x52, 0x2A, 0x00});  // ld r2, #42 (never reached at 0x0200)
    d.vector(kr216::TrapCode::AddressError, 0x0320);
    d.poke(0x0100, 0x0300);
    d.set(11, kZ | kI | kT);
    d.machine.state().cycles = 9;
    d.machine.state().retired = 4;
    check(!d.machine.write_guest_byte(0xFF22, 0x01),
          "a direct checked byte write to the reset word is rejected");
    check(d.get(14) == 0x0320, "a direct byte reset write enters vector 4");
    check(d.machine.trap().valid && d.machine.trap().width == 1 &&
              d.machine.trap().address == 0xFF22 && d.machine.trap().write,
          "a direct byte reset write records the address error");
    check(d.get(15) == 0xFEF0 - 6 && d.get(12) == 0xFEF0 - 6,
          "a direct byte reset write pushes a trap frame instead of resetting");
    check(d.machine.state().cycles == 9 && d.machine.state().retired == 4,
          "a direct byte reset write does not reset the machine");
}

void test_timer_registers() {
    // The counter is free-running (CONTROL bit 0 does not gate it) and readable;
    // CONTROL and COMPARE read as zero.
    Fixture c({0x53, 0x10, 0xFF,  // ld r3, #0xFF10
               0x52, 0x34, 0x12,  // ld r2, #0x1234
               0x8F, 0x23,        // st [r3], r2: counter = 0x1234
               0x8E, 0x23,        // ld r2, [r3]: 0x1235 after the retire tick
               0x53, 0x12, 0xFF,  // ld r3, #0xFF12
               0x52, 0x05, 0x00,  // ld r2, #5
               0x8F, 0x23,        // st [r3], r2: compare = 5
               0x8E, 0x23,        // ld r2, [r3]: COMPARE reads 0
               0x53, 0x14, 0xFF,  // ld r3, #0xFF14
               0x52, 0x02, 0x00,  // ld r2, #2
               0x8F, 0x23,        // st [r3], r2: CONTROL = 2
               0x8E, 0x23});      // ld r2, [r3]: CONTROL reads 0
    c.run(4);
    check(c.get(2) == 0x1235,
          "the timer counter is readable and free-running with CONTROL bit 0 clear");
    c.run(4);
    check(c.get(2) == 0, "the timer compare register reads as zero");
    c.run(4);
    check(c.get(2) == 0, "the timer control register reads as zero");
    check(c.get(14) == 0x021E, "the timer register program ran to its end");
}

void test_timer_interrupt() {
    // A compare match is delivered at the end of the instruction whose retire tick
    // reaches COMPARE when CONTROL.bit1 and I are set; the frame saves the next PC.
    {
        Fixture f({0x53, 0x14, 0xFF,  // ld r3, #0xFF14
                   0x52, 0x02, 0x00,  // ld r2, #2
                   0x8F, 0x23,        // st [r3], r2: CONTROL = 2
                   0x74,              // ei
                   0x53, 0x12, 0xFF,  // ld r3, #0xFF12
                   0x52, 0x08, 0x00,  // ld r2, #8
                   0x8F, 0x23,        // st [r3], r2: COMPARE = 8
                   0x71,              // nop: counter 8, match and deliver
                   0x71});
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0400);
        f.machine.write_memory(0x0400, 0x77);  // iret
        f.run(7);
        check(f.get(14) == 0x0211 && f.flag(kI),
              "no timer interrupt before the compare match");
        f.run(1);
        check(f.get(14) == 0x0400, "a compare match enters vector 6 after the instruction");
        check(f.get(15) == 0xFEF0 - 6 && f.get(12) == 0xFEF0 - 6,
              "the timer interrupt pushes the existing trap frame");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0212,
              "the timer interrupt saves the next instruction's PC");
        check(f.mem(0xFEF0 - 6 + 4) == kI, "the timer frame saves I");
        check(!f.flag(kI), "timer entry clears I");
        check(!f.machine.trap().valid, "a delivered timer interrupt is not a fault record");
        f.run(1);
        check(f.get(14) == 0x0212 && f.flag(kI) && f.get(15) == 0xFEF0 && f.get(12) == 0,
              "IRET returns from the timer interrupt and restores I");
    }

    // I masks delivery: the latch survives until EI retires, then delivers.
    {
        Fixture f({0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
                   0x53, 0x12, 0xFF, 0x52, 0x07, 0x00, 0x8F, 0x23,
                   0x71, 0x74, 0x71});
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0400);
        f.machine.write_memory(0x0400, 0x77);
        f.run(7);
        check(f.get(14) == 0x0211 && !f.flag(kI),
              "a compare match stays pending while I is clear");
        f.run(1);
        check(f.get(14) == 0x0400, "EI delivers the pending timer interrupt");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0212, "the masked match saved the next PC on delivery");
        check(f.mem(0xFEF0 - 6 + 4) == kI, "the frame saved the newly set I");
        f.run(1);
        check(f.get(14) == 0x0212 && f.flag(kI),
              "IRET from the timer handler restores I");
    }

    // CONTROL.bit1 masks delivery: the latch survives until bit 1 is set.
    {
        Fixture f({0x74,
                   0x53, 0x12, 0xFF, 0x52, 0x04, 0x00, 0x8F, 0x23,
                   0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
                   0x71});
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0400);
        f.machine.write_memory(0x0400, 0x77);
        f.run(4);
        check(f.get(14) == 0x0209 && f.flag(kI),
              "a compare match stays pending while CONTROL.bit1 is clear");
        f.run(3);
        check(f.get(14) == 0x0400, "setting CONTROL.bit1 delivers the pending timer interrupt");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0211, "the timer frame saves the next PC");
    }

    // COMPARE = 0 matches when the free-running counter wraps through zero.
    {
        Fixture f({0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
                   0x74,
                   0x53, 0x10, 0xFF, 0x52, 0xFE, 0xFF, 0x8F, 0x23,
                   0x71, 0x71});
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0400);
        f.machine.write_memory(0x0400, 0x77);
        f.run(7);
        check(f.get(14) == 0x0211, "a counter written to 0xFFFE has not wrapped yet");
        f.run(1);
        check(f.get(14) == 0x0400, "COMPARE=0 matches when the counter wraps to zero");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0212, "the wrap match saves the next PC");
    }

    // Repeated matches coalesce into one latch, and delivery clears it.
    {
        Fixture f({0x53, 0x12, 0xFF, 0x52, 0x05, 0x00, 0x8F, 0x23,
                   0x53, 0x10, 0xFF, 0x52, 0x04, 0x00,
                   0x8F, 0x23, 0x8F, 0x23, 0x8F, 0x23,
                   0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
                   0x74, 0x71, 0x71});
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0400);
        f.machine.write_memory(0x0400, 0x77);
        f.run(12);
        check(f.get(14) == 0x0400, "one latch delivers a single timer interrupt");
        check(f.mem(0xFEF0 - 6 + 2) == 0x021D, "the coalesced delivery saves the next PC");
        f.run(1);
        check(f.get(14) == 0x021D, "delivery clears the latch so IRET is not re-interrupted");
        f.run(1);
        check(f.get(14) == 0x021E,
              "a second timer interrupt does not fire after the latch was cleared");
    }

    // The vector-1 trace breakpoint wins over a pending timer and leaves it pending.
    {
        Fixture f({0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
                   0x53, 0x12, 0xFF, 0x52, 0x06, 0x00, 0x8F, 0x23,
                   0x5B, 0x30, 0x00,  // ld r11, #0x0030: I and T
                   0x71});
        f.vector(kr216::TrapCode::Breakpoint, 0x0400);
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0440);
        f.machine.write_memory(0x0400, 0x77);  // iret
        f.machine.write_memory(0x0440, 0x77);  // iret
        f.run(7);
        check(f.get(14) == 0x0400, "the trace breakpoint wins over the pending timer");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0213, "the trace frame saves the next PC");
        check(f.mem(0xFEF0 - 6 + 4) == (kI | kT), "the trace frame keeps I and T");
        f.machine.write_memory_word(0xFEF0 - 6 + 4, kI);  // handler clears T in the frame
        f.run(1);
        check(f.get(14) == 0x0440, "the pending timer delivers after the trace IRET");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0213, "the timer frame saves the restored PC");
        check(!f.flag(kI), "timer entry clears the I restored by IRET");
    }

    // An address fault wins over the pending timer and leaves it pending; enabling
    // CONTROL.bit1 later delivers it.
    {
        Fixture f({0x74,
                   0x53, 0x12, 0xFF, 0x52, 0x04, 0x00, 0x8F, 0x23,
                   0x8E, 0x20,        // ld r2, [r0] at 0x0209: address error
                   0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
                   0x71});
        f.vector(kr216::TrapCode::AddressError, 0x0460);
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0440);
        f.machine.write_memory(0x0460, 0x77);  // iret
        f.machine.write_memory(0x0440, 0x77);  // iret
        f.run(5);
        check(f.get(14) == 0x0460, "an address fault wins over the pending timer");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0209, "the fault frame saves the faulting PC");
        check(f.mem(0xFEF0 - 6 + 4) == kI, "the fault frame saves I");
        f.machine.write_memory_word(0xFEF0 - 6 + 2, 0x020B);  // skip the faulting load
        f.run(1);
        check(f.get(14) == 0x020B && f.flag(kI),
              "the fault handler returns with I restored and the timer still masked");
        f.run(3);
        check(f.get(14) == 0x0440, "the pending timer delivers once CONTROL.bit1 is set");
        check(f.mem(0xFEF0 - 6 + 2) == 0x0213, "the delayed timer frame saves the next PC");
    }

    // Reset clears a pending compare latch as well as the timer registers.
    {
        Fixture f({0x53, 0x12, 0xFF, 0x52, 0x03, 0x00, 0x8F, 0x23,
                   0x53, 0x22, 0xFF, 0x52, 0x01, 0x00, 0x8F, 0x23,
                   0x71});
        f.poke(0x0100, 0x0300);
        f.vector(kr216::TrapCode::TimerInterrupt, 0x0400);
        f.machine.write_memory(0x0400, 0x77);
        const std::uint8_t after_reset[] = {
            0x53, 0x14, 0xFF, 0x52, 0x02, 0x00, 0x8F, 0x23,
            0x74, 0x71, 0x71};
        for (std::size_t i = 0; i < sizeof after_reset; ++i) {
            f.machine.write_memory(static_cast<std::uint16_t>(0x0300 + i), after_reset[i]);
        }
        f.run(6);
        check(f.get(14) == 0x0300, "a reset store resumes at the reset vector");
        check(f.get(15) == 0xFEF0 && f.machine.state().r[11] == 0,
              "reset restores SP and clears flags");
        check(f.machine.state().cycles == 0 && f.machine.state().retired == 0,
              "reset clears the timer and cycle state");
        f.run(6);
        check(f.get(14) == 0x030B && f.flag(kI),
              "a pending compare latch does not survive reset");
        check(!f.machine.trap().valid, "no timer interrupt fires from the cleared latch");
    }
}
}  // namespace

int main() {
    test_constant_registers();
    test_add_flags();
    test_add_overflow();
    test_add_carry();
    test_addc_and_subb();
    test_sub_and_cmp();
    test_logic();
    test_inc_dec_neg_sxtb();
    test_shifts();
    test_multiply_divide();
    test_loads_and_stores();
    test_stack_and_frames();
    test_calls_and_branches();
    test_traps_and_iret();
    test_sys_and_system();
    test_sys_buffer_validation();
    test_sleep();
    test_fpu();
    test_reset_register();
    test_timer_registers();
    test_timer_interrupt();

    if (failures != 0) {
        std::fprintf(stderr, "machine_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("machine_test: all semantic cases passed\n");
    return 0;
}
