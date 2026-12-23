#include "doctest.h"

#include "kr32/core/devices.h"
#include "kr32/core/machine.h"
#include "kr32/isa/encoding.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>

using kr32::core::BlockDevice;
using kr32::core::DeviceBus;
using kr32::core::FaultKind;
using kr32::core::FramebufferDevice;
using kr32::core::GraphicsDevice;
using kr32::core::KeyboardDevice;
using kr32::core::Machine;
using kr32::core::SerialDevice;
using kr32::core::StepResult;
using kr32::core::TerminalDevice;
using kr32::core::TimerDevice;
using kr32::isa::Encoded;
using kr32::isa::Instruction;

namespace {

constexpr std::uint32_t kCode = 0x0001'0000U;
constexpr std::uint32_t kStack = 0x0001'8000U;
constexpr std::uint32_t kDirectory = 0x0002'0000U;
constexpr std::uint32_t kFirstLeaf = 0x0002'1000U;
constexpr std::uint32_t kDmaBuffer = 0x0003'0000U;

constexpr std::uint8_t kLoad = 0x01;
constexpr std::uint8_t kStore = 0x02;
constexpr std::uint8_t kLoad8U = 0x03;
constexpr std::uint8_t kLoad16U = 0x05;
constexpr std::uint8_t kStore8 = 0x07;
constexpr std::uint8_t kStore16 = 0x08;

// A machine with paging on, every MMIO register page mapped, one VRAM page,
// and the device bus attached. The identity code/stack pages keep the normal
// load/store instructions usable; faults are not delivered (exceptions off), so
// a trap comes back as StepResult::Raised and no handler runs.
class PagedDevices {
public:
    PagedDevices() : machine_(Machine::Options{4U * 1024U * 1024U, 0, false}) {
        machine_.attach_devices(&bus_);
        machine_.reset(kCode);
    }

    void enable() {
        const std::uint32_t rw = kr32::core::kPteValid |
                                 kr32::core::kPteWritable |
                                 kr32::core::kPteUser;
        map(kCode, kCode, rw | kr32::core::kPteExecutable);
        map(kStack, kStack, rw);
        for (std::uint32_t offset = 0; offset < kr32::core::kDeviceWindow;
             offset += kr32::core::kPageSize) {
            map(kr32::core::kDeviceBase + offset,
                kr32::core::kDeviceBase + offset, rw);
        }
        map(kr32::core::kFramebufferBase, kr32::core::kFramebufferBase,
            rw | kr32::core::kPteExecutable);
        REQUIRE(machine_.write_control_register(8, kDirectory));
        REQUIRE(machine_.write_control_register(10, kr32::core::kMctlPaging));
    }

    [[nodiscard]] Machine& machine() { return machine_; }
    [[nodiscard]] DeviceBus& bus() { return bus_; }

    StepResult load(std::uint8_t opcode, std::uint32_t address) {
        put(opcode, 3, 2);
        machine_.set_pc(kCode);
        machine_.set_reg(2, address);
        machine_.set_reg(3, 0);
        return machine_.step();
    }

    StepResult store(std::uint8_t opcode, std::uint32_t address,
                     std::uint32_t value) {
        put(opcode, 1, 2);
        machine_.set_pc(kCode);
        machine_.set_reg(1, value);
        machine_.set_reg(2, address);
        return machine_.step();
    }

private:
    void put(std::uint8_t opcode, std::uint8_t rd, std::uint8_t rs1) {
        Instruction instruction{};
        instruction.opcode = opcode;
        instruction.rd = rd;
        instruction.rs1 = rs1;
        instruction.field = 2; // register base, literal offset 0
        instruction.literal = true;
        instruction.immediate = 0;
        Encoded encoded{};
        REQUIRE(kr32::isa::encode(instruction, encoded));
        REQUIRE(encoded.count == 1);
        REQUIRE(machine_.write_physical32(kCode, encoded.words[0]));
    }

    void map(std::uint32_t virtual_address, std::uint32_t physical_address,
             std::uint32_t flags) {
        const std::uint32_t vpn = virtual_address >> 12;
        const std::uint32_t directory_index = vpn >> 10;
        const std::uint32_t table_index = vpn & 0x3FFU;
        auto found = leaves_.find(directory_index);
        std::uint32_t leaf = 0;
        if (found == leaves_.end()) {
            leaf = next_leaf_;
            next_leaf_ += kr32::core::kPageSize;
            REQUIRE(machine_.write_physical32(
                kDirectory + directory_index * 4U,
                leaf | kr32::core::kPteValid | kr32::core::kPteWritable |
                    kr32::core::kPteUser));
            leaves_.emplace(directory_index, leaf);
        } else {
            leaf = found->second;
        }
        REQUIRE(machine_.write_physical32(
            leaf + table_index * 4U,
            (physical_address & kr32::core::kPageFrameMask) | flags));
    }

    DeviceBus bus_;
    Machine machine_;
    std::map<std::uint32_t, std::uint32_t> leaves_;
    std::uint32_t next_leaf_ = kFirstLeaf;
};

std::uint32_t word(DeviceBus& bus, std::uint32_t address) {
    std::uint32_t value = 0;
    CHECK(bus.read32(address, value));
    return value;
}

void expect_gp(const StepResult& result, std::uint32_t address,
               std::uint32_t width, bool write) {
    CHECK(result.kind == StepResult::Kind::Raised);
    CHECK(result.fault.kind == FaultKind::GeneralProtection);
    CHECK(result.fault.vector == kr32::core::kVectorGeneralProtection);
    CHECK(result.fault.address == address);
    CHECK(result.fault.width == width);
    CHECK(result.fault.write == write);
    CHECK(result.fault.fetch == false);
    CHECK(result.fault.code == 0U);
}

} // namespace

TEST_CASE("serial word accesses split RX from TX and keep PEEK non-consuming") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();
    Machine& machine = harness.machine();
    SerialDevice& serial = bus.serial();

    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Peek) == 0xFFFF'FFFFU);
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Status) ==
          SerialDevice::TxReady);
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Rx) == 0U);
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Tx) == 0U);

    // A word write at TX transmits; RX is untouched.
    CHECK(harness.store(kStore, kr32::core::kSerialBase + SerialDevice::Tx, 'H').kind ==
          StepResult::Kind::Retired);
    CHECK(serial.output() == "H");
    CHECK(serial.available() == 0);

    serial.push_input("AB");
    // A word write at the old offset 0 is ignored: no transmit, no consume.
    CHECK(harness.store(kStore, kr32::core::kSerialBase + SerialDevice::Rx, 'Z').kind ==
          StepResult::Kind::Retired);
    CHECK(serial.available() == 2);
    CHECK(serial.output() == "H");

    // PEEK ignores a write and never consumes.
    CHECK(harness.store(kStore, kr32::core::kSerialBase + SerialDevice::Peek, 'Z').kind ==
          StepResult::Kind::Retired);
    CHECK(serial.available() == 2);
    CHECK(serial.output() == "H");

    StepResult result = harness.load(kLoad, kr32::core::kSerialBase + SerialDevice::Peek);
    CHECK(result.kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 'A');
    CHECK(serial.available() == 2);

    result = harness.load(kLoad, kr32::core::kSerialBase + SerialDevice::Rx);
    CHECK(result.kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 'A');
    CHECK(serial.available() == 1);

    // Reading TX returns zero and touches neither RX nor the output stream.
    result = harness.load(kLoad, kr32::core::kSerialBase + SerialDevice::Tx);
    CHECK(result.kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 0U);
    CHECK(serial.available() == 1);
    CHECK(serial.output() == "H");

    result = harness.load(kLoad, kr32::core::kSerialBase + SerialDevice::Rx);
    CHECK(result.kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 'B');
    CHECK(serial.available() == 0);

    result = harness.load(kLoad, kr32::core::kSerialBase + SerialDevice::Rx);
    CHECK(result.kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 0U);
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Peek) == 0xFFFF'FFFFU);

    CHECK(bus.write32(kr32::core::kSerialBase + SerialDevice::Tx, '!'));
    CHECK(serial.output() == "H!");
    const std::string drained = serial.take_output();
    CHECK(drained == "H!");
    CHECK(serial.output().empty());

    // TX transmits only the low eight bits.
    CHECK(bus.write32(kr32::core::kSerialBase + SerialDevice::Tx, 0x1234U));
    REQUIRE(serial.output().size() == 1);
    CHECK(static_cast<unsigned char>(serial.output()[0]) == 0x34U);
}

TEST_CASE("serial status, overrun and refill follow the split ABI") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();
    SerialDevice& serial = bus.serial();

    // PEEK reports an empty RX queue without calling the refill hook; RX calls it.
    bool refilled = false;
    serial.set_input_refill([&]() {
        if (!refilled) {
            refilled = true;
            (void)serial.push_input("R");
        }
    });
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Peek) == 0xFFFF'FFFFU);
    CHECK_FALSE(refilled);
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Rx) ==
          static_cast<std::uint32_t>('R'));
    CHECK(refilled);
    CHECK(serial.available() == 0);
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Peek) == 0xFFFF'FFFFU);
    serial.set_input_refill({});

    serial.push_input("Q");
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Status) ==
          (SerialDevice::RxReady | SerialDevice::TxReady));

    const std::string filler(SerialDevice::Capacity - serial.available(), 'a');
    serial.push_input(filler);
    CHECK(serial.available() == SerialDevice::Capacity);
    CHECK_FALSE(serial.push_input('x'));
    CHECK(serial.overrun());
    const std::uint32_t full_status =
        SerialDevice::RxReady | SerialDevice::TxReady | SerialDevice::Overrun;
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Status) == full_status);

    // A rejected byte write to STATUS cannot clear overrun.
    expect_gp(harness.store(kStore8,
                            kr32::core::kSerialBase + SerialDevice::Status,
                            SerialDevice::Overrun),
              kr32::core::kSerialBase + SerialDevice::Status, 1, true);
    CHECK(serial.overrun());
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Status) == full_status);

    // Other bits are ignored by an aligned STATUS write; only bit 2 is W1C.
    CHECK(bus.write32(kr32::core::kSerialBase + SerialDevice::Status,
                      SerialDevice::TxReady));
    CHECK(serial.overrun());
    CHECK(bus.write32(kr32::core::kSerialBase + SerialDevice::Status, 0xFFFF'FFFFU));
    CHECK_FALSE(serial.overrun());
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Status) ==
          (SerialDevice::RxReady | SerialDevice::TxReady));
}

TEST_CASE("the old DATA offset cannot consume RX or transmit through narrow writes") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();
    SerialDevice& serial = bus.serial();
    serial.push_input("AB");

    for (std::uint32_t offset = 0; offset < 4U; ++offset) {
        const std::uint32_t address = kr32::core::kSerialBase + offset;
        expect_gp(harness.store(kStore8, address, 'Z'), address, 1, true);
        CHECK(serial.available() == 2);
        CHECK(serial.output().empty());
        std::uint8_t front = 0;
        CHECK(serial.peek(front));
        CHECK(front == 'A');
    }
    for (std::uint32_t offset : {0U, 2U}) {
        const std::uint32_t address = kr32::core::kSerialBase + offset;
        expect_gp(harness.store(kStore16, address, 0x5A5AU), address, 2, true);
        CHECK(serial.available() == 2);
        CHECK(serial.output().empty());
        std::uint8_t front = 0;
        CHECK(serial.peek(front));
        CHECK(front == 'A');
    }

    // The old TX-at-0x00 path is gone: an aligned word write is ignored.
    CHECK(harness.store(kStore, kr32::core::kSerialBase + 0U, 'X').kind ==
          StepResult::Kind::Retired);
    CHECK(serial.available() == 2);
    CHECK(serial.output().empty());

    // Byte and halfword writes at the new TX offset trap without transmitting.
    expect_gp(harness.store(kStore8,
                            kr32::core::kSerialBase + SerialDevice::Tx, 'Z'),
              kr32::core::kSerialBase + SerialDevice::Tx, 1, true);
    expect_gp(harness.store(kStore16,
                            kr32::core::kSerialBase + SerialDevice::Tx, 0x5A5AU),
              kr32::core::kSerialBase + SerialDevice::Tx, 2, true);
    CHECK(serial.available() == 2);
    CHECK(serial.output().empty());

    // The aligned word write at TX transmits and leaves RX alone.
    CHECK(harness.store(kStore, kr32::core::kSerialBase + SerialDevice::Tx, 'T').kind ==
          StepResult::Kind::Retired);
    CHECK(serial.output() == "T");
    CHECK(serial.available() == 2);
    std::uint8_t front = 0;
    CHECK(serial.peek(front));
    CHECK(front == 'A');
}

TEST_CASE("byte, halfword, unaligned and boundary-crossing register accesses trap #GP") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();
    SerialDevice& serial = bus.serial();
    serial.push_input("AB");

    for (std::uint32_t offset : {SerialDevice::Rx, SerialDevice::Status,
                                 SerialDevice::Peek, SerialDevice::Tx}) {
        const std::uint32_t address = kr32::core::kSerialBase + offset;
        expect_gp(harness.load(kLoad8U, address), address, 1, false);
        expect_gp(harness.store(kStore8, address, 0xFFU), address, 1, true);
        expect_gp(harness.load(kLoad16U, address), address, 2, false);
        expect_gp(harness.store(kStore16, address, 0xFFFFU), address, 2, true);
    }

    for (std::uint32_t delta : {1U, 2U, 3U}) {
        const std::uint32_t address = kr32::core::kSerialBase + delta;
        expect_gp(harness.load(kLoad, address), address, 4, false);
        expect_gp(harness.store(kStore, address, 0x1122'3344U), address, 4, true);
    }
    // Same unaligned rule on a non-serial register page.
    {
        const std::uint32_t address = kr32::core::kKeyboardBase + 2U;
        expect_gp(harness.load(kLoad, address), address, 4, false);
        expect_gp(harness.store(kStore, address, 0), address, 4, true);
    }

    // A 32-bit access that crosses a page boundary inside the register window.
    {
        const std::uint32_t address = kr32::core::kSerialBase + 0xFFEU;
        expect_gp(harness.load(kLoad, address), address, 4, false);
        expect_gp(harness.store(kStore, address, 1), address, 4, true);
    }

    // Crossing the end of the register window into ROM.
    {
        const std::uint32_t near_end =
            kr32::core::kDeviceBase + kr32::core::kDeviceWindow - 2U;
        expect_gp(harness.load(kLoad, near_end), near_end, 4, false);
        expect_gp(harness.store(kStore, near_end, 1), near_end, 4, true);
        const std::uint32_t last_byte =
            kr32::core::kDeviceBase + kr32::core::kDeviceWindow - 1U;
        expect_gp(harness.load(kLoad16U, last_byte), last_byte, 2, false);
        expect_gp(harness.store(kStore16, last_byte, 1), last_byte, 2, true);
    }

    // An aligned word at the last address inside the window is still word-shaped;
    // its page has no device, so it faults rather than narrowing.
    {
        const std::uint32_t last_word =
            kr32::core::kDeviceBase + kr32::core::kDeviceWindow - 4U;
        expect_gp(harness.load(kLoad, last_word), last_word, 4, false);
        expect_gp(harness.store(kStore, last_word, 1), last_word, 4, true);
    }

    CHECK(serial.available() == 2);
    CHECK(serial.output().empty());
    std::uint8_t front = 0;
    CHECK(serial.peek(front));
    CHECK(front == 'A');
}

TEST_CASE("rejected narrow writes leave command, W1C and device state untouched") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();
    Machine& machine = harness.machine();
    SerialDevice& serial = bus.serial();

    serial.push_input("AB");

    for (std::size_t index = 0; index < KeyboardDevice::Capacity; ++index) {
        REQUIRE(bus.keyboard().push_event(
            KeyboardDevice::pack_event('k', 0, static_cast<std::uint8_t>(index), 0)));
    }
    CHECK_FALSE(bus.keyboard().push_event(0));
    CHECK(bus.keyboard().size() == KeyboardDevice::Capacity);
    CHECK(bus.keyboard().overrun());

    // Timer: one tick with reload 1 leaves a pending status bit (no IRQ enabled).
    REQUIRE(bus.write32(kr32::core::kTimerBase + TimerDevice::Reload, 1));
    REQUIRE(bus.write32(kr32::core::kTimerBase + TimerDevice::Control, 1));
    bus.tick();
    REQUIRE(bus.timer().pending());

    REQUIRE(bus.write32(kr32::core::kTerminalBase + TerminalDevice::Data, 'A'));
    REQUIRE(bus.terminal().cell(0, 0) == 'A');

    constexpr std::uint32_t kSentinel = 0xCAFE'BABEU;
    REQUIRE(machine.write_physical32(kDmaBuffer, kSentinel));
    REQUIRE(bus.write32(kr32::core::kBlockBase + BlockDevice::Address, kDmaBuffer));
    REQUIRE(bus.write32(kr32::core::kBlockBase + BlockDevice::Count, 4));
    CHECK(bus.block().status() == 0);

    // Stage a graphics command; only its DOORBELL executes it.
    REQUIRE(bus.write32(kr32::core::kGraphicsBase + GraphicsDevice::CommandRegister,
                        static_cast<std::uint32_t>(GraphicsDevice::Op::SetClip)));
    REQUIRE(bus.write32(kr32::core::kGraphicsBase + GraphicsDevice::ArgumentBase, 0));
    REQUIRE(bus.graphics().command_count() == 0);

    const std::uint32_t timer_control = word(bus, kr32::core::kTimerBase + TimerDevice::Control);
    const std::uint32_t timer_reload = word(bus, kr32::core::kTimerBase + TimerDevice::Reload);
    const std::uint32_t timer_count = word(bus, kr32::core::kTimerBase + TimerDevice::Count);
    const std::uint32_t timer_status = word(bus, kr32::core::kTimerBase + TimerDevice::Status);
    const std::uint32_t timer_irq = word(bus, kr32::core::kTimerBase + TimerDevice::Irq);
    const std::uint32_t timer_ticks = word(bus, kr32::core::kTimerBase + TimerDevice::Ticks);
    const std::uint32_t keyboard_status =
        word(bus, kr32::core::kKeyboardBase + KeyboardDevice::Status);

    const std::pair<std::uint32_t, std::uint32_t> rejected[] = {
        {kr32::core::kSerialBase + SerialDevice::Rx, 0xFFU},
        {kr32::core::kSerialBase + SerialDevice::Status, 0xFFU},
        {kr32::core::kSerialBase + SerialDevice::Peek, 0xFFU},
        {kr32::core::kSerialBase + SerialDevice::Tx, 0xFFU},
        {kr32::core::kTimerBase + TimerDevice::Control, 1U},
        {kr32::core::kTimerBase + TimerDevice::Reload, 100U},
        {kr32::core::kTimerBase + TimerDevice::Status, 1U},
        {kr32::core::kKeyboardBase + KeyboardDevice::Data, 0xFFU},
        {kr32::core::kKeyboardBase + KeyboardDevice::Status,
         KeyboardDevice::StatusOverrun},
        {kr32::core::kFramebufferControlBase + FramebufferDevice::Flip, 1U},
        {kr32::core::kGraphicsBase + GraphicsDevice::Doorbell, 1U},
        {kr32::core::kBlockBase + BlockDevice::Command, 1U},
        {kr32::core::kTerminalBase + TerminalDevice::Command,
         TerminalDevice::CommandClear},
    };
    for (const auto& [address, value] : rejected) {
        expect_gp(harness.store(kStore8, address, value), address, 1, true);
    }

    CHECK(serial.available() == 2);
    CHECK(serial.output().empty());
    CHECK(word(bus, kr32::core::kSerialBase + SerialDevice::Status) ==
          (SerialDevice::RxReady | SerialDevice::TxReady));

    CHECK(bus.keyboard().size() == KeyboardDevice::Capacity);
    CHECK(bus.keyboard().overrun());
    CHECK(word(bus, kr32::core::kKeyboardBase + KeyboardDevice::Status) ==
          keyboard_status);

    CHECK(word(bus, kr32::core::kTimerBase + TimerDevice::Control) == timer_control);
    CHECK(word(bus, kr32::core::kTimerBase + TimerDevice::Reload) == timer_reload);
    CHECK(word(bus, kr32::core::kTimerBase + TimerDevice::Count) == timer_count);
    CHECK(word(bus, kr32::core::kTimerBase + TimerDevice::Status) == timer_status);
    CHECK(word(bus, kr32::core::kTimerBase + TimerDevice::Irq) == timer_irq);
    CHECK(word(bus, kr32::core::kTimerBase + TimerDevice::Ticks) == timer_ticks);
    CHECK(bus.timer().pending());

    CHECK(bus.terminal().cell(0, 0) == 'A');
    CHECK(bus.block().status() == 0);
    std::uint32_t ram = 0;
    REQUIRE(machine.read_physical32(kDmaBuffer, ram));
    CHECK(ram == kSentinel);
    CHECK(bus.graphics().command_count() == 0);
    CHECK_FALSE(bus.graphics().error());
    CHECK(bus.framebuffer().frame_number() == 0);
    CHECK_FALSE(bus.framebuffer().flip_error());
}

TEST_CASE("the VRAM aperture stays byte-addressable and physical guards reject narrow MMIO") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();
    Machine& machine = harness.machine();
    SerialDevice& serial = bus.serial();
    serial.push_input("AB");

    const std::uint32_t pixel = kr32::core::kFramebufferBase;
    CHECK(harness.store(kStore8, pixel + 1U, 0xABU).kind ==
          StepResult::Kind::Retired);
    CHECK(harness.store(kStore16, pixel + 2U, 0x1234U).kind ==
          StepResult::Kind::Retired);
    CHECK(word(bus, pixel) == 0x1234'AB00U);
    CHECK(harness.load(kLoad8U, pixel + 1U).kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 0xABU);
    CHECK(harness.load(kLoad16U, pixel + 2U).kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 0x1234U);

    // Unaligned word access is also still ordinary memory in the aperture.
    CHECK(harness.store(kStore, pixel + 1U, 0x1122'3344U).kind ==
          StepResult::Kind::Retired);
    CHECK(word(bus, pixel) == 0x2233'4400U);
    CHECK(harness.load(kLoad, pixel + 1U).kind == StepResult::Kind::Retired);
    CHECK(machine.reg(3) == 0x1122'3344U);

    std::uint8_t byte = 0;
    CHECK(machine.read_physical8(pixel, byte));
    CHECK(byte == 0x00U);
    CHECK(machine.read_physical8(pixel + 1U, byte));
    CHECK(byte == 0x44U);
    CHECK(machine.write_physical8(pixel + 4U, 0x77U));

    // The physical and bus entry points enforce the register-window shape too.
    std::uint8_t nothing = 0;
    std::uint16_t half = 0;
    std::uint32_t full = 0;
    CHECK_FALSE(machine.read_physical8(kr32::core::kSerialBase, nothing));
    CHECK_FALSE(machine.write_physical8(kr32::core::kSerialBase, 'Z'));
    CHECK_FALSE(machine.read_physical16(kr32::core::kSerialBase, half));
    CHECK_FALSE(machine.write_physical16(kr32::core::kSerialBase, 0x5A5AU));
    CHECK_FALSE(machine.read_physical32(kr32::core::kSerialBase + 1U, full));
    CHECK_FALSE(machine.write_physical32(kr32::core::kSerialBase + 2U, 1U));
    CHECK_FALSE(bus.read32(kr32::core::kSerialBase + 1U, full));
    CHECK_FALSE(bus.write32(kr32::core::kSerialBase + 2U, 1U));

    CHECK(serial.available() == 2);
    CHECK(serial.output().empty());
    std::uint8_t front = 0;
    CHECK(serial.peek(front));
    CHECK(front == 'A');
}

TEST_CASE("aligned word accesses to the default-zero pages keep the unknown-offset exception") {
    PagedDevices harness;
    harness.enable();
    DeviceBus& bus = harness.bus();

    for (std::uint32_t base : {kr32::core::kFramebufferControlBase,
                               kr32::core::kTerminalBase,
                               kr32::core::kGraphicsBase}) {
        const std::uint32_t unknown = base + 0x100U;
        CHECK(word(bus, unknown) == 0U);
        CHECK(harness.store(kStore, unknown, 0xDEAD'BEEFU).kind ==
              StepResult::Kind::Retired);
        CHECK(word(bus, unknown) == 0U);
    }
}
