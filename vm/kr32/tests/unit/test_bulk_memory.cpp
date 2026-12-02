#include "doctest.h"

#include "kr32/core/machine.h"
#include "kr32/isa/encoding.h"
#include "kr32/vm/host.h"

#include <cstdint>

using kr32::core::Machine;
using kr32::isa::Encoded;
using kr32::isa::Instruction;
using kr32::isa::encode;

namespace {

constexpr std::uint32_t kRamBytes = 1U * 1024U * 1024U;
constexpr std::uint32_t kRamEnd = kr32::core::kRamBase + kRamBytes;

constexpr std::uint32_t kSourcePage = 0x0002'0000;
constexpr std::uint32_t kDestinationPage = 0x0002'1000;
constexpr std::uint32_t kReadOnlyPage = 0x0002'2000;
constexpr std::uint32_t kDirectory = 0x0004'0000;
constexpr std::uint32_t kLeaf = 0x0004'1000;

// The syscall handler's error results, from host.h's guest ABI.
constexpr std::uint32_t kErrorFault = 0xFFFF'FFF2U; // -14 EFAULT
constexpr std::uint32_t kErrorValue = 0xFFFF'FFEAU; // -22 EINVAL

Machine make_machine() {
    return Machine(Machine::Options{kRamBytes, 0, false});
}

Instruction make(std::uint8_t opcode, std::int16_t immediate = 0) {
    Instruction instruction{};
    instruction.opcode = opcode;
    instruction.immediate = immediate;
    return instruction;
}

void put(Machine& machine, std::uint32_t address, const Instruction& instruction) {
    Encoded encoded{};
    REQUIRE(encode(instruction, encoded));
    for (std::uint8_t index = 0; index < encoded.count; ++index) {
        REQUIRE(machine.write32(address + 4U * index, encoded.words[index]));
    }
}

// Places one SYSCALL instruction and executes it with the given registers.
void run_syscall(Machine& machine, std::uint32_t vector, std::uint32_t a0,
                 std::uint32_t a1, std::uint32_t a2, std::uint32_t a3) {
    put(machine, kSourcePage,
        make(0x41, static_cast<std::int16_t>(vector)));
    machine.set_pc(kSourcePage);
    machine.set_reg(0, a0);
    machine.set_reg(1, a1);
    machine.set_reg(2, a2);
    machine.set_reg(3, a3);
    (void)machine.step();
}

// Writes bytes first, first + 1, ... so a test can tell a moved block from a
// left-in-place one.
void fill_bytes(Machine& machine, std::uint32_t address, std::uint32_t count,
                std::uint8_t first) {
    for (std::uint32_t index = 0; index < count; ++index) {
        REQUIRE(machine.write8(address + index,
                               static_cast<std::uint8_t>(first + index)));
    }
}

void check_bytes(Machine& machine, std::uint32_t address, std::uint32_t count,
                 std::uint8_t first) {
    for (std::uint32_t index = 0; index < count; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(address + index, value));
        REQUIRE(value == static_cast<std::uint8_t>(first + index));
    }
}

void check_constant(Machine& machine, std::uint32_t address, std::uint32_t count,
                    std::uint8_t expected) {
    for (std::uint32_t index = 0; index < count; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(address + index, value));
        REQUIRE(value == expected);
    }
}

// Same shape as test_privilege.cpp: one 4 KiB page directory with one leaf
// table, each mapped page identity-mapped with the requested PTE flags.
class PagedMachine {
public:
    PagedMachine() : machine_(Machine::Options{kRamBytes, 0, false}) {
        machine_.reset(kSourcePage);
    }

    Machine& machine() { return machine_; }

    void map(std::uint32_t virtual_address, std::uint32_t flags) {
        const std::uint32_t vpn = virtual_address >> 12;
        REQUIRE(vpn < 1024);
        REQUIRE(machine_.write_physical32(
            kDirectory, kLeaf | kr32::core::kPteValid | kr32::core::kPteUser));
        REQUIRE(machine_.write_physical32(
            kLeaf + (vpn & 0x3FFU) * 4U,
            (virtual_address & kr32::core::kPageFrameMask) | flags));
    }

    void enable() {
        REQUIRE(machine_.write_control_register(8, kDirectory));
        REQUIRE(machine_.write_control_register(10, kr32::core::kMctlPaging));
    }

private:
    Machine machine_;
};

} // namespace

TEST_CASE("bulk copy has memmove semantics for overlapping ranges") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    fill_bytes(machine, kSourcePage, 64, 0);

    // Destination above source: a forward byte loop would corrupt the tail.
    REQUIRE(machine.copy_memory(kSourcePage + 16, kSourcePage, 32));
    check_bytes(machine, kSourcePage, 16, 0);
    check_bytes(machine, kSourcePage + 16, 32, 0);

    fill_bytes(machine, kSourcePage, 64, 0);
    // Destination below source.
    REQUIRE(machine.copy_memory(kSourcePage, kSourcePage + 16, 32));
    check_bytes(machine, kSourcePage, 32, 16);
    check_bytes(machine, kSourcePage + 32, 32, 32);
}

TEST_CASE("bulk copy rejects a bad destination without moving any byte") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    fill_bytes(machine, kSourcePage, 64, 1);
    // The destination range crosses the end of RAM, so the host validates and
    // rejects it before the first store.
    const std::uint32_t destination = kRamEnd - 16U;
    fill_bytes(machine, destination, 16, 100);

    CHECK_FALSE(machine.copy_memory(destination, kSourcePage, 32));
    check_bytes(machine, kSourcePage, 64, 1);
    check_bytes(machine, destination, 16, 100);
}

TEST_CASE("bulk copy rejects a bad source without moving any byte") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    fill_bytes(machine, kSourcePage, 64, 7);
    const std::uint32_t destination = kSourcePage + 0x1000U;

    CHECK_FALSE(machine.copy_memory(destination, kRamEnd - 16U, 32));
    check_bytes(machine, kSourcePage, 64, 7);
    check_constant(machine, destination, 16, 0);
}

TEST_CASE("bulk copy cannot write ROM") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    fill_bytes(machine, kSourcePage, 16, 3);

    CHECK_FALSE(machine.copy_memory(kr32::core::kRomBase, kSourcePage, 16));
    // A ROM source is readable.
    CHECK(machine.copy_memory(kSourcePage + 0x100U, kr32::core::kRomBase, 16));
    check_constant(machine, kSourcePage + 0x100U, 16, 0);
}

TEST_CASE("bulk fill repeats a 1, 2, or 4 byte pattern") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);

    REQUIRE(machine.fill_memory(kSourcePage, 0xABU, 1, 8));
    check_constant(machine, kSourcePage, 8, 0xAB);

    REQUIRE(machine.fill_memory(kSourcePage, 0xABCDU, 2, 5));
    for (std::uint32_t index = 0; index < 5; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(kSourcePage + index, value));
        REQUIRE(value == ((index % 2U) == 0U ? 0xCDU : 0xABU));
    }

    REQUIRE(machine.fill_memory(kSourcePage, 0x12345678U, 4, 10));
    for (std::uint32_t index = 0; index < 10; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(kSourcePage + index, value));
        REQUIRE(value == ((0x12345678U >> (8U * (index % 4U))) & 0xFFU));
    }
}

TEST_CASE("bulk fill rejects a bad element size and a bad range") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    fill_bytes(machine, kSourcePage, 16, 9);

    CHECK_FALSE(machine.fill_memory(kSourcePage, 0xFFU, 3, 16));
    CHECK_FALSE(machine.fill_memory(kSourcePage, 0xFFU, 0, 16));
    check_bytes(machine, kSourcePage, 16, 9);

    fill_bytes(machine, kRamEnd - 8U, 8, 50);
    CHECK_FALSE(machine.fill_memory(kRamEnd - 8U, 0xFFU, 1, 16));
    check_bytes(machine, kRamEnd - 8U, 8, 50);
}

TEST_CASE("bulk copy and fill use user-mode page permissions") {
    PagedMachine paged;
    Machine& machine = paged.machine();
    // The source and destination pages are writable for the setup fill; the
    // read-only page is mapped only for the rejected destination cases.
    paged.map(kSourcePage, kr32::core::kPteValid | kr32::core::kPteWritable |
                               kr32::core::kPteExecutable | kr32::core::kPteUser);
    paged.map(kDestinationPage, kr32::core::kPteValid |
                                    kr32::core::kPteWritable |
                                    kr32::core::kPteExecutable |
                                    kr32::core::kPteUser);
    paged.map(kReadOnlyPage, kr32::core::kPteValid |
                                 kr32::core::kPteWritable |
                                 kr32::core::kPteExecutable |
                                 kr32::core::kPteUser);
    paged.enable();
    fill_bytes(machine, kReadOnlyPage, 32, 40);
    fill_bytes(machine, kSourcePage, 32, 11);
    // Drop write permission after the setup fill so a store must be rejected.
    paged.map(kReadOnlyPage, kr32::core::kPteValid | kr32::core::kPteExecutable |
                                 kr32::core::kPteUser);

    machine.set_flags(0); // user mode
    REQUIRE(machine.copy_memory(kDestinationPage, kSourcePage, 32));
    check_bytes(machine, kDestinationPage, 32, 11);

    // The read-only page is readable but not writable in user mode.
    CHECK_FALSE(machine.copy_memory(kReadOnlyPage, kSourcePage, 32));
    check_bytes(machine, kReadOnlyPage, 32, 40);
    CHECK_FALSE(machine.fill_memory(kReadOnlyPage, 0U, 4, 32));
    check_bytes(machine, kReadOnlyPage, 32, 40);
}

TEST_CASE("host mem_copy syscall moves a buffer and returns the count") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    const std::uint32_t source = kSourcePage + 0x100U;
    const std::uint32_t destination = kSourcePage + 0x300U;
    fill_bytes(machine, source, 200, 21);

    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);
    run_syscall(machine, 77, destination, source, 200, 0);

    CHECK(machine.reg(0) == 200U);
    check_bytes(machine, destination, 200, 21);
}

TEST_CASE("host mem_fill syscall reports its errors and changes nothing") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);

    const std::uint32_t destination = kSourcePage + 0x100U;
    fill_bytes(machine, destination, 64, 33);
    run_syscall(machine, 78, destination, 0xABU, 1000, 1);
    CHECK(machine.reg(0) == 1000U);
    check_constant(machine, destination, 64, 0xAB);

    fill_bytes(machine, destination, 64, 33);
    run_syscall(machine, 78, destination, 0xABU, 64, 3); // bad element size
    CHECK(machine.reg(0) == kErrorValue);
    check_bytes(machine, destination, 64, 33);

    run_syscall(machine, 78, kRamEnd - 8U, 0xABU, 64, 1);
    CHECK(machine.reg(0) == kErrorFault);
    check_constant(machine, kRamEnd - 8U, 8, 0);
}

TEST_CASE("host mem_copy rejects an overflowing range with -EINVAL") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);
    run_syscall(machine, 77, 0xFFFF'FFF0U, kSourcePage, 0x100U, 0);
    CHECK(machine.reg(0) == kErrorValue);
}

TEST_CASE("a frame-sized buffer moves through one bulk syscall") {
    Machine machine; // the default 128 MiB RAM holds an 800x600x4 frame
    machine.reset(kSourcePage);
    constexpr std::uint32_t kFrameBytes = 800U * 600U * 4U; // 1,920,000
    const std::uint32_t source = 0x0010'0000U;
    const std::uint32_t destination = 0x0080'0000U;

    REQUIRE(machine.fill_memory(source, 0x5AU, 1, kFrameBytes));
    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);
    run_syscall(machine, 77, destination, source, kFrameBytes, 0);

    CHECK(machine.reg(0) == kFrameBytes);
    for (std::uint32_t offset = 0; offset < kFrameBytes; offset += 0x4000U) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(destination + offset, value));
        REQUIRE(value == 0x5AU);
    }
}
