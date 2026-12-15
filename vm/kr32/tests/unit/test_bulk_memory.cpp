#include "doctest.h"

#include "kr32/core/machine.h"
#include "kr32/isa/encoding.h"
#include "kr32/vm/host.h"

#include "kr32_adapter.h"

#include "krdbg/target.h"

#include <cstdint>
#include <string>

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

// The SYS 61 request block lives beside the data the cases move; the SYSCALL
// instruction itself is written at kSourcePage by run_syscall().
constexpr std::uint32_t kBlockAddress = kSourcePage + 0x40;
constexpr std::uint32_t kBlockBytes = 24;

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

// Writes the six-word SYS 61 request block.
void write_memory_block(Machine& machine, std::uint32_t operation,
                        std::uint32_t destination, std::uint32_t source,
                        std::uint32_t count, std::uint32_t value,
                        std::uint32_t element_size) {
    const std::uint32_t words[6] = {operation, destination, source, count,
                                    value, element_size};
    for (std::uint32_t index = 0; index < 6; ++index) {
        REQUIRE(machine.write32(kBlockAddress + index * 4U, words[index]));
    }
}

// Writes the request block and executes one SYS 61 call.
void run_memory_syscall(Machine& machine, std::uint32_t operation,
                        std::uint32_t destination, std::uint32_t source,
                        std::uint32_t count, std::uint32_t value,
                        std::uint32_t element_size) {
    write_memory_block(machine, operation, destination, source, count, value,
                       element_size);
    run_syscall(machine, 61, kBlockAddress, kBlockBytes, 0, 0);
}

std::string image_path(const char* name) {
    return std::string(KR32_TEST_IMAGE_DIR) + "/" + name + ".kr32";
}

std::string display_text(krdbg::IDebugTarget& target) {
    krdbg::ITextDisplay* display = target.text_display();
    if (display == nullptr) {
        return {};
    }
    krdbg::TextDisplayView view;
    if (!display->frame(view)) {
        return {};
    }
    std::string text;
    for (int row = 0; row < view.rows; ++row) {
        for (int col = 0; col < view.cols; ++col) {
            const std::uint16_t code =
                view.cells[static_cast<std::size_t>(row) *
                               static_cast<std::size_t>(view.cols) +
                           static_cast<std::size_t>(col)]
                    .code;
            text.push_back(code >= 32 && code < 127
                               ? static_cast<char>(code)
                               : ' ');
        }
        text.push_back('\n');
    }
    return text;
}

std::string console_text(krdbg::IDebugTarget& target) {
    std::string text;
    krdbg::IComPort* port = target.com_port();
    if (port == nullptr) {
        return text;
    }
    std::uint8_t byte = 0;
    while (port->read_output(byte)) {
        text.push_back(static_cast<char>(byte));
    }
    return text;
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
        map_to(virtual_address, virtual_address, flags);
    }

    // Maps a virtual page onto a different physical frame, so the range is
    // valid but not identity-mapped and cannot be reached through the RAM image.
    void map_to(std::uint32_t virtual_address, std::uint32_t physical_address,
                std::uint32_t flags) {
        const std::uint32_t vpn = virtual_address >> 12;
        REQUIRE(vpn < 1024);
        REQUIRE(machine_.write_physical32(
            kDirectory, kLeaf | kr32::core::kPteValid | kr32::core::kPteUser));
        REQUIRE(machine_.write_physical32(
            kLeaf + (vpn & 0x3FFU) * 4U,
            (physical_address & kr32::core::kPageFrameMask) | flags));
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

TEST_CASE("host memory hypercall copies, moves and fills and returns the count") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    const std::uint32_t source = kSourcePage + 0x100U;
    const std::uint32_t destination = kSourcePage + 0x300U;
    fill_bytes(machine, source, 200, 21);

    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);

    run_memory_syscall(machine, 0, destination, source, 200, 0, 1);
    CHECK(machine.reg(0) == 200U);
    check_bytes(machine, destination, 200, 21);

    // Move with the destination above the source: one host memmove keeps the
    // original source bytes.
    fill_bytes(machine, source, 64, 0);
    run_memory_syscall(machine, 1, source + 16U, source, 32, 0, 1);
    CHECK(machine.reg(0) == 32U);
    check_bytes(machine, source, 16, 0);
    check_bytes(machine, source + 16U, 32, 0);

    // Fill repeats the low element_size bytes, including a trailing partial
    // element.
    run_memory_syscall(machine, 2, destination, 0, 10, 0x12345678U, 4);
    CHECK(machine.reg(0) == 10U);
    for (std::uint32_t index = 0; index < 10U; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(destination + index, value));
        REQUIRE(value == static_cast<std::uint8_t>(
                              (0x12345678U >> (8U * (index % 4U))) & 0xFFU));
    }
}

TEST_CASE("host memory hypercall validates the block length, operation and element size") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    const std::uint32_t source = kSourcePage + 0x100U;
    const std::uint32_t destination = kSourcePage + 0x300U;
    fill_bytes(machine, source, 32, 5);

    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);

    // Only the exact six-word request block is accepted.
    write_memory_block(machine, 0, destination, source, 32, 0, 1);
    run_syscall(machine, 61, kBlockAddress, 20, 0, 0);
    CHECK(machine.reg(0) == kErrorValue);
    write_memory_block(machine, 0, destination, source, 32, 0, 1);
    run_syscall(machine, 61, kBlockAddress, 28, 0, 0);
    CHECK(machine.reg(0) == kErrorValue);

    // An unknown operation is a bad argument, not a copy.
    write_memory_block(machine, 3, destination, source, 32, 0, 1);
    run_syscall(machine, 61, kBlockAddress, kBlockBytes, 0, 0);
    CHECK(machine.reg(0) == kErrorValue);

    // Fill accepts only a 1, 2 or 4 byte element.
    write_memory_block(machine, 2, destination, 0, 32, 0xAB, 3);
    run_syscall(machine, 61, kBlockAddress, kBlockBytes, 0, 0);
    CHECK(machine.reg(0) == kErrorValue);

    // A block outside mapped memory, and one crossing the end of RAM.
    run_syscall(machine, 61, 0x0000'1000U, kBlockBytes, 0, 0);
    CHECK(machine.reg(0) == kErrorFault);
    run_syscall(machine, 61, kRamEnd - 8U, kBlockBytes, 0, 0);
    CHECK(machine.reg(0) == kErrorFault);

    check_bytes(machine, source, 32, 5);
    check_constant(machine, destination, 16, 0);
}

TEST_CASE("host memory hypercall rejects a bad range without moving a byte") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    const std::uint32_t source = kSourcePage + 0x100U;
    const std::uint32_t destination = kSourcePage + 0x300U;
    fill_bytes(machine, source, 64, 7);
    fill_bytes(machine, destination, 64, 40);

    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);

    // The destination crosses the end of RAM.
    run_memory_syscall(machine, 0, kRamEnd - 8U, source, 32, 0, 1);
    CHECK(machine.reg(0) == kErrorFault);
    check_bytes(machine, source, 64, 7);

    // The source crosses the end of RAM.
    run_memory_syscall(machine, 0, destination, kRamEnd - 8U, 32, 0, 1);
    CHECK(machine.reg(0) == kErrorFault);
    check_bytes(machine, destination, 64, 40);

    // A range that overflows the 32-bit address space is a bad argument.
    run_memory_syscall(machine, 0, 0xFFFF'FFF0U, source, 0x100U, 0, 1);
    CHECK(machine.reg(0) == kErrorValue);

    // Fill validates the destination only.
    run_memory_syscall(machine, 2, kRamEnd - 8U, 0, 32, 0xAB, 1);
    CHECK(machine.reg(0) == kErrorFault);
    check_constant(machine, kRamEnd - 8U, 8, 0);
}

TEST_CASE("host memory hypercall with a zero count succeeds and touches nothing") {
    Machine machine = make_machine();
    machine.reset(kSourcePage);
    fill_bytes(machine, kSourcePage + 0x100U, 16, 9);

    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);

    // A zero count succeeds even for an address that could not be travelled;
    // the host validates the shape, not a range it will not touch.
    run_memory_syscall(machine, 0, 0x0000'1000U, 0x0000'1000U, 0, 0, 1);
    CHECK(machine.reg(0) == 0U);
    run_memory_syscall(machine, 2, 0x0000'1000U, 0, 0, 0xAB, 1);
    CHECK(machine.reg(0) == 0U);
    check_bytes(machine, kSourcePage + 0x100U, 16, 9);
}

TEST_CASE("host memory hypercall falls back to paged access and honors user permissions") {
    PagedMachine paged;
    Machine& machine = paged.machine();
    paged.map(kSourcePage, kr32::core::kPteValid | kr32::core::kPteWritable |
                               kr32::core::kPteExecutable | kr32::core::kPteUser);
    paged.map(kReadOnlyPage, kr32::core::kPteValid | kr32::core::kPteWritable |
                                 kr32::core::kPteExecutable | kr32::core::kPteUser);
    // The destination page maps onto a different physical frame, so it is valid
    // but not identity RAM: the request must use the per-byte paged fallback.
    paged.map_to(kDestinationPage, 0x0003'0000U,
                 kr32::core::kPteValid | kr32::core::kPteWritable |
                     kr32::core::kPteExecutable | kr32::core::kPteUser);
    paged.enable();
    const std::uint32_t source = kSourcePage + 0x100U;
    fill_bytes(machine, source, 16, 11);
    fill_bytes(machine, kReadOnlyPage, 16, 40);
    // Drop write permission after the setup fill so a user store is rejected.
    paged.map(kReadOnlyPage, kr32::core::kPteValid | kr32::core::kPteExecutable |
                                 kr32::core::kPteUser);
    kr32::vm::Host host(kr32::vm::HostOptions{});
    host.install(machine);
    machine.set_flags(0); // user mode

    run_memory_syscall(machine, 0, kDestinationPage, source, 16, 0, 1);
    CHECK(machine.reg(0) == 16U);
    check_bytes(machine, kDestinationPage, 16, 11);

    run_memory_syscall(machine, 2, kDestinationPage, 0, 8, 0xABCDU, 2);
    CHECK(machine.reg(0) == 8U);
    for (std::uint32_t index = 0; index < 8U; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(kDestinationPage + index, value));
        REQUIRE(value == ((index % 2U) == 0U ? 0xCDU : 0xABU));
    }

    run_memory_syscall(machine, 0, kReadOnlyPage, source, 16, 0, 1);
    CHECK(machine.reg(0) == kErrorFault);
    check_bytes(machine, kReadOnlyPage, 16, 40);
    run_memory_syscall(machine, 2, kReadOnlyPage, 0, 16, 0xABU, 1);
    CHECK(machine.reg(0) == kErrorFault);
    check_bytes(machine, kReadOnlyPage, 16, 40);
}

TEST_CASE("kr32 dbg: the adapter serves the family memory hypercall for a loaded guest") {
    krdbg::kr32adapter::LoadedProgram program;
    krdbg::kr32adapter::Options options;
    std::string error;
    REQUIRE_MESSAGE(krdbg::kr32adapter::load_standalone(
                        image_path("memory_shape"), options, program, error),
                    "the memory_shape image must load in the debugger: " << error);
    REQUIRE(program.target != nullptr);

    const krdbg::StopResult stop = program.target->run(5'000'000);
    CHECK(program.target->halted());
    CHECK(stop.kind != krdbg::StopKind::Fault);
    const std::string screen = display_text(*program.target);
    CHECK_MESSAGE(screen.find("memory: ok") != std::string::npos,
                  "adapter display:\n" << screen);
    CHECK_EQ(console_text(*program.target), std::string());
}
