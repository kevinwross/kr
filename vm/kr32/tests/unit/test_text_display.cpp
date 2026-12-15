// The common display device on kr32 (docs/display-abi.md, SYS 60). Every case
// drives the machine the way a guest would: a SYSCALL #60 instruction is encoded
// at a scratch page with R0 = command, R1 = the canonical 32-bit argument block
// and R2 = its byte length, and the result is read back from R0. The screen is
// host state, so the grid/cursor/queue assertions read it through
// Host::display(), which is the same device the front end renders.

#include "doctest.h"

#include "display_parity_matrix.h"

#include "krcm/display/display_abi.h"
#include "kr32/core/machine.h"
#include "kr32/isa/encoding.h"
#include "kr32/vm/host.h"

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

using kr32::core::Machine;
using kr32::isa::Encoded;
using kr32::isa::Instruction;
using kr32::isa::encode;

namespace {

constexpr std::uint32_t kRamBytes = 1U * 1024U * 1024U;
constexpr std::uint32_t kProgram = 0x0002'0000;
constexpr std::uint32_t kBlock = 0x0004'0000;
constexpr std::uint32_t kBuffer = 0x0004'1000;
constexpr std::uint32_t kString = 0x0004'2000;

constexpr std::uint32_t kUnknownCommand = 0xFFFF'FFFDU;  // -3

struct Harness {
    Machine machine;
    kr32::vm::Host host;

    explicit Harness(std::string display_input = {}, bool display_input_given = false)
        : machine(Machine::Options{kRamBytes, 0, false}) {
        kr32::vm::HostOptions options;
        options.display_input = std::move(display_input);
        options.display_input_given = display_input_given;
        options.echo_console = false;
        host = kr32::vm::Host(options);
        host.install(machine);
        Encoded encoded{};
        Instruction syscall{};
        syscall.opcode = 0x41;  // SYSCALL
        syscall.immediate = 60;
        REQUIRE(encode(syscall, encoded));
        for (std::uint8_t index = 0; index < encoded.count; ++index) {
            REQUIRE(machine.write32(kProgram + 4U * index, encoded.words[index]));
        }
    }

    std::uint32_t call(std::uint32_t command, std::uint32_t block = 0,
                       std::uint32_t length = 0) {
        machine.set_pc(kProgram);
        machine.set_reg(0, command);
        machine.set_reg(1, block);
        machine.set_reg(2, length);
        machine.set_reg(3, 0);
        (void)machine.step();
        return machine.reg(0);
    }

    std::int32_t signed_result(std::uint32_t command, std::uint32_t block = 0,
                               std::uint32_t length = 0) {
        return static_cast<std::int32_t>(call(command, block, length));
    }

    void words(std::uint32_t address, std::initializer_list<std::uint32_t> values) {
        std::uint32_t offset = 0;
        for (const std::uint32_t value : values) {
            REQUIRE(machine.write32(address + offset, value));
            offset += 4;
        }
    }

    [[nodiscard]] std::uint32_t word(std::uint32_t address) const {
        std::uint32_t value = 0;
        REQUIRE(machine.read32(address, value));
        return value;
    }

    void bytes(std::uint32_t address, const std::string& text) {
        for (std::size_t index = 0; index < text.size(); ++index) {
            REQUIRE(machine.write8(address + static_cast<std::uint32_t>(index),
                                   static_cast<std::uint8_t>(text[index])));
        }
    }

    [[nodiscard]] std::string guest_bytes(std::uint32_t address,
                                          std::size_t count) const {
        std::string text;
        for (std::size_t index = 0; index < count; ++index) {
            std::uint8_t byte = 0;
            REQUIRE(machine.read8(address + static_cast<std::uint32_t>(index), byte));
            text.push_back(static_cast<char>(byte));
        }
        return text;
    }

    [[nodiscard]] std::uint16_t code(std::uint16_t row, std::uint16_t col) const {
        return host.display().cell(row, col).code;
    }
};

using krcm::display::Command;

std::uint32_t command(Command value) {
    return static_cast<std::uint32_t>(value);
}

}  // namespace

TEST_CASE("kr32 display: INFO reports the common ABI version and geometry") {
    Harness harness;
    harness.words(kBlock, {0, 0, 0, 0});
    CHECK(harness.signed_result(command(Command::Info), kBlock, 16) == 0);
    CHECK(harness.word(kBlock) == krcm::display::kAbiVersion);
    CHECK(harness.word(kBlock + 4) == 30);
    CHECK(harness.word(kBlock + 8) == 80);
    CHECK(harness.word(kBlock + 12) == 0);
    CHECK(harness.signed_result(command(Command::Info), kBlock, 12) == -1);
    CHECK(harness.signed_result(command(Command::Info), 0, 16) == -1);
}

TEST_CASE("kr32 display: PUT_CHAR and PUT_STRING are the guest's text output") {
    Harness harness;
    harness.words(kBlock, {'H'});
    CHECK(harness.signed_result(command(Command::PutChar), kBlock, 4) == 0);
    CHECK(harness.code(0, 0) == 'H');
    CHECK(harness.host.display().cursor_col() == 1);

    harness.bytes(kString, "ello");
    harness.words(kBlock, {kString, 4});
    CHECK(harness.signed_result(command(Command::PutString), kBlock, 8) == 0);
    CHECK(harness.code(0, 1) == 'e');
    CHECK(harness.code(0, 4) == 'o');
    CHECK(harness.host.display().cursor_col() == 5);

    // An empty string succeeds and writes nothing.
    harness.words(kBlock, {kString, 0});
    CHECK(harness.signed_result(command(Command::PutString), kBlock, 8) == 0);
    CHECK(harness.host.display().cursor_col() == 5);

    // A guest range that is not mapped is a status, never a fault.
    harness.words(kBlock, {0, 4});
    CHECK(harness.signed_result(command(Command::PutString), kBlock, 8) == -1);
    CHECK(harness.code(0, 5) == 0);
}

TEST_CASE("kr32 display: colours round-trip and CLEAR repaints with them") {
    Harness harness;
    harness.words(kBlock, {0x0011'2233U, 0x0044'5566U});
    CHECK(harness.signed_result(command(Command::SetColor), kBlock, 8) == 0);
    CHECK(harness.host.display().foreground() == 0x0011'2233U);
    CHECK(harness.host.display().background() == 0x0044'5566U);

    harness.words(kBlock, {0, 0});
    CHECK(harness.signed_result(command(Command::GetColor), kBlock, 8) == 0);
    CHECK(harness.word(kBlock) == 0x0011'2233U);
    CHECK(harness.word(kBlock + 4) == 0x0044'5566U);

    harness.host.display().set_cursor(3, 4);
    CHECK(harness.signed_result(command(Command::Clear)) == 0);
    CHECK(harness.code(0, 0) == 0);
    CHECK(harness.code(29, 79) == 0);
    CHECK(harness.host.display().cell(12, 34).foreground == 0x0011'2233U);
    CHECK(harness.host.display().cell(12, 34).background == 0x0044'5566U);
    CHECK(harness.host.display().cursor_row() == 3);
    CHECK(harness.host.display().cursor_col() == 4);

    // A no-block command ignores the block registers.
    CHECK(harness.signed_result(command(Command::Clear), 0xDEAD, 0xBEEF) == 0);
}

TEST_CASE("kr32 display: the cursor command validates and GET_CURSOR reads it back") {
    Harness harness;
    harness.words(kBlock, {5, 7, 0});
    CHECK(harness.signed_result(command(Command::Cursor), kBlock, 12) == 0);
    CHECK(harness.host.display().cursor_row() == 5);
    CHECK(harness.host.display().cursor_col() == 7);
    CHECK(!harness.host.display().cursor_visible());

    harness.words(kBlock, {0, 0, 0});
    CHECK(harness.signed_result(command(Command::GetCursor), kBlock, 12) == 0);
    CHECK(harness.word(kBlock) == 5);
    CHECK(harness.word(kBlock + 4) == 7);
    CHECK(harness.word(kBlock + 8) == 0);

    harness.words(kBlock, {30, 0, 1});
    CHECK(harness.signed_result(command(Command::Cursor), kBlock, 12) == -1);
    CHECK(harness.host.display().cursor_row() == 5);
    harness.words(kBlock, {0, 0, 2});
    CHECK(harness.signed_result(command(Command::Cursor), kBlock, 12) == -1);
}

TEST_CASE("kr32 display: SET_GRID resizes and CLEAR_CELLS/CLEAR_TO_EOL erase") {
    Harness harness;
    harness.words(kBlock, {10, 20, 1});
    CHECK(harness.signed_result(command(Command::SetGrid), kBlock, 12) == 0);
    CHECK(harness.host.display().rows() == 10);
    CHECK(harness.host.display().cols() == 20);
    CHECK(harness.host.display().grid_locked());

    harness.host.display().set_color(0x0022'3344U, 0x0055'6677U);
    harness.host.display().put_string("abc");
    harness.words(kBlock, {1, 2, 1});
    CHECK(harness.signed_result(command(Command::Cursor), kBlock, 12) == 0);

    harness.words(kBlock, {2});
    CHECK(harness.signed_result(command(Command::ClearCells), kBlock, 4) == 0);
    CHECK(harness.code(1, 2) == 0);
    CHECK(harness.code(1, 3) == 0);
    CHECK(harness.host.display().cell(1, 2).background == 0x0055'6677U);
    CHECK(harness.host.display().cursor_col() == 2);

    harness.words(kBlock, {1, 18, 1});
    CHECK(harness.signed_result(command(Command::Cursor), kBlock, 12) == 0);
    CHECK(harness.signed_result(command(Command::ClearToEol)) == 0);
    CHECK(harness.code(1, 18) == 0);
    CHECK(harness.code(1, 19) == 0);

    harness.words(kBlock, {0, 0, 0});
    CHECK(harness.signed_result(command(Command::GetCursor), kBlock, 12) == 0);
    CHECK(harness.word(kBlock) == 1);
    CHECK(harness.word(kBlock + 4) == 18);

    harness.words(kBlock, {0, 0, 0});
    CHECK(harness.signed_result(command(Command::SetGrid), kBlock, 12) == -1);
}

TEST_CASE("kr32 display: a fixed host grid answers GRID_FIXED") {
    Harness harness;
    harness.host.display().set_grid_fixed(true);

    // The host policy refuses a different geometry with -5 and leaves the display alone.
    harness.words(kBlock, {10, 20, 0});
    CHECK(harness.signed_result(command(Command::SetGrid), kBlock, 12) ==
          krcm::display::kStatusGridFixed);
    CHECK(harness.host.display().rows() == 30);
    CHECK(harness.host.display().cols() == 80);

    // A lock-only request at the fixed geometry is still applied.
    harness.words(kBlock, {30, 80, 1});
    CHECK(harness.signed_result(command(Command::SetGrid), kBlock, 12) == 0);
    CHECK(harness.host.display().grid_locked());

    // A geometry the host could never satisfy is -1, not a policy refusal.
    harness.words(kBlock, {0, 80, 0});
    CHECK(harness.signed_result(command(Command::SetGrid), kBlock, 12) == -1);
}

TEST_CASE("kr32 display: READ_LINE arms, echoes and delivers a completed line") {
    Harness harness;
    harness.words(kBlock, {kBuffer, 16});
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -2);
    CHECK(harness.host.display().editor_active());

    harness.host.display().push_text("hi\n");
    CHECK(harness.code(0, 0) == 'h');
    CHECK(harness.code(0, 1) == 'i');
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == 2);
    CHECK(harness.guest_bytes(kBuffer, 2) == "hi");

    // The line is delivered once; the next poll arms a new editor.
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -2);

    // A completed line the caller's buffer cannot hold stays pending.
    harness.host.display().push_text("hello\n");
    harness.words(kBlock, {kBuffer, 3});
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -1);
    harness.words(kBlock, {kBuffer, 16});
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == 5);
    CHECK(harness.guest_bytes(kBuffer, 5) == "hello");

    // A zero capacity is a bad argument and does not arm.
    harness.words(kBlock, {kBuffer, 0});
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -1);
}

TEST_CASE("kr32 display: READ_LINE_PREFILL seeds the editor from a guest string") {
    Harness harness;
    harness.bytes(kString, "abc");
    harness.words(kBlock, {kBuffer, 16, kString});
    CHECK(harness.signed_result(command(Command::ReadLinePrefill), kBlock, 12) == -2);
    harness.host.display().push_text("d\n");
    CHECK(harness.signed_result(command(Command::ReadLinePrefill), kBlock, 12) == 4);
    CHECK(harness.guest_bytes(kBuffer, 4) == "abcd");

    // A prefill without a terminator inside the capacity is a bad argument.
    harness.words(kBlock, {kBuffer, 2, kString});
    CHECK(harness.signed_result(command(Command::ReadLinePrefill), kBlock, 12) == -1);
    CHECK(!harness.host.display().editor_active());
}

TEST_CASE("kr32 display: GET_KEY and GET_CLICK poll their queues") {
    Harness harness;
    CHECK(harness.signed_result(command(Command::GetKey)) == -2);
    harness.host.display().push_key('A');
    harness.host.display().push_key(krcm::display::kKeyLeft);
    CHECK(harness.call(command(Command::GetKey)) == 'A');
    CHECK(harness.call(command(Command::GetKey)) == krcm::display::kKeyLeft);
    CHECK(harness.signed_result(command(Command::GetKey)) == -2);

    harness.words(kBlock, {0, 0, 0});
    CHECK(harness.signed_result(command(Command::GetClick), kBlock, 12) == -2);
    harness.host.display().push_click(3, 4, krcm::display::kButtonLeft);
    CHECK(harness.signed_result(command(Command::GetClick), kBlock, 12) == 0);
    CHECK(harness.word(kBlock) == 3);
    CHECK(harness.word(kBlock + 4) == 4);
    CHECK(harness.word(kBlock + 8) == krcm::display::kButtonLeft);
    CHECK(harness.signed_result(command(Command::GetClick), kBlock, 12) == -2);
}

TEST_CASE("kr32 display: an unknown command answers -3 instead of trapping") {
    Harness harness;
    CHECK(harness.signed_result(99) == -3);
    CHECK(harness.signed_result(0xFFFF) == -3);
    CHECK(harness.machine.reg(0) == kUnknownCommand);
}

TEST_CASE("kr32 display: block length and range are validated before the command runs") {
    Harness harness;
    harness.words(kBlock, {0, 0, 0, 0});
    CHECK(harness.signed_result(command(Command::Info), kBlock, 8) == -1);
    CHECK(harness.signed_result(command(Command::Info), kBlock, 20) == -1);
    // A block that starts in RAM but runs off its end cannot be stored.
    CHECK(harness.signed_result(command(Command::Info), kBlock, 16) == 0);
    const std::uint32_t last = kr32::core::kRamBase + kRamBytes - 8U;
    CHECK(harness.signed_result(command(Command::Info), last, 16) == -1);
    // PUT_CHAR with too many words is a bad block, not a stored cell.
    harness.words(kBlock, {'X', 0});
    CHECK(harness.signed_result(command(Command::PutChar), kBlock, 8) == -1);
    CHECK(harness.code(0, 0) == 0);
}

TEST_CASE("kr32 display: a scripted source drives the line editor and then ends") {
    Harness harness("ab\n", true);
    harness.words(kBlock, {kBuffer, 16});
    // The first poll arms the editor; the refill queues the line only after it is
    // armed, so the bytes are edited rather than queued as raw keys.
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -2);
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == 2);
    CHECK(harness.guest_bytes(kBuffer, 2) == "ab");
    // The script is exhausted and no window is open: the source is closed and a
    // read that finds nothing reports end of input, not not-ready.
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -4);
    CHECK(harness.signed_result(command(Command::GetKey)) == -4);
}

TEST_CASE("kr32 display: closing the input source reports end of input") {
    Harness harness;
    CHECK(harness.signed_result(command(Command::GetKey)) == -2);
    harness.host.display().close_input();
    CHECK(harness.signed_result(command(Command::GetKey)) == -4);
    harness.words(kBlock, {kBuffer, 16});
    CHECK(harness.signed_result(command(Command::ReadLine), kBlock, 8) == -4);

    // Every other command is unaffected by the closed source.
    harness.words(kBlock, {'Z'});
    CHECK(harness.signed_result(command(Command::PutChar), kBlock, 4) == 0);
    CHECK(harness.code(0, 0) == 'Z');
}

TEST_CASE("kr32 display: reset returns the device to its boot state") {
    Harness harness;
    harness.host.display().set_color(0x0011'2233U, 0x0044'5566U);
    harness.host.display().put_string("abc");
    harness.host.display().push_key('A');
    harness.host.display().push_click(1, 2, krcm::display::kButtonLeft);
    harness.words(kBlock, {10, 20, 1});
    CHECK(harness.signed_result(command(Command::SetGrid), kBlock, 12) == 0);

    // reset() keeps the construction geometry (the host decides the grid) and
    // restores the device defaults: default colours, a blank screen, a homed
    // cursor, no edits and empty queues.
    harness.host.reset();
    CHECK(harness.host.display().rows() == 10);
    CHECK(harness.host.display().cols() == 20);
    CHECK(harness.host.display().foreground() == krcm::display::kDefaultForeground);
    CHECK(harness.host.display().background() == krcm::display::kDefaultBackground);
    CHECK(harness.code(0, 0) == 0);
    CHECK(harness.host.display().cursor_row() == 0);
    CHECK(harness.host.display().cursor_col() == 0);
    CHECK(harness.host.display().cursor_visible());
    CHECK(!harness.host.display().grid_locked());
    CHECK(!harness.host.display().editor_active());
    CHECK(harness.signed_result(command(Command::GetKey)) == -2);
    CHECK(harness.signed_result(command(Command::GetClick), kBlock, 12) == -2);
}

// The cross-VM display parity matrix (krcm/tests/unit/display_parity_matrix.h) over the
// kr32 guest binding: the same case table the other VMs' suites run, driven through SYS 60
// with the canonical 32-bit block. A case that fails here names the kr32 front end.
namespace {

class ParityBinding final : public display_parity::Binding {
public:
    ParityBinding() { reset(); }

    void reset() override { harness_ = std::make_unique<Harness>(); }

    [[nodiscard]] krcm::display::TextDisplay& display() override {
        return harness_->host.display();
    }

    bool write_guest(std::uint32_t address, const void* data, std::size_t size) override {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t index = 0; index < size; ++index) {
            if (!harness_->machine.write8(address + static_cast<std::uint32_t>(index),
                                          bytes[index])) {
                return false;
            }
        }
        return true;
    }
    bool read_guest(std::uint32_t address, void* data, std::size_t size) override {
        auto* bytes = static_cast<std::uint8_t*>(data);
        for (std::size_t index = 0; index < size; ++index) {
            if (!harness_->machine.read8(address + static_cast<std::uint32_t>(index),
                                         bytes[index])) {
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
            (void)harness_->machine.write32(
                kBlock + static_cast<std::uint32_t>(index) * 4u, fields[index]);
        }
        const std::int32_t status =
            harness_->signed_result(static_cast<std::uint32_t>(command), kBlock, words * 4u);
        if (out != nullptr) {
            out->assign(words, 0);
            for (std::size_t index = 0; index < out->size(); ++index) {
                std::uint32_t word = 0;
                (void)harness_->machine.read32(
                    kBlock + static_cast<std::uint32_t>(index) * 4u, word);
                (*out)[index] = word;
            }
        }
        return status;
    }

    std::int32_t execute_raw(Command command, std::uint32_t block_address,
                             std::uint32_t block_length) override {
        return harness_->signed_result(static_cast<std::uint32_t>(command), block_address,
                                       block_length);
    }

    [[nodiscard]] std::uint32_t block_address() const override { return kBlock; }
    [[nodiscard]] std::uint32_t buffer_address() const override { return kBuffer; }
    [[nodiscard]] std::uint32_t string_address() const override { return kString; }
    [[nodiscard]] std::uint32_t block_bytes(Command command) const override {
        return krcm::display::DisplayService::required_words(command) * 4u;
    }
    [[nodiscard]] bool wide_block() const override { return true; }

private:
    std::unique_ptr<Harness> harness_;
};

}  // namespace

TEST_CASE("display parity: the kr32 binding") {
    for (const auto& test : display_parity::all_cases()) {
        ParityBinding binding;
        const display_parity::Outcome outcome = display_parity::run_case(binding, test);
        std::string failures;
        for (const std::string& message : outcome.messages) {
            failures += "\n  - ";
            failures += message;
        }
        CHECK_MESSAGE(outcome.failures() == 0,
                      "display parity case '" << std::string(test.name) << "' failed:"
                                              << failures);
    }
}

TEST_CASE("putchar writes the common display as well as the host console") {
    Harness harness;
    harness.machine.set_reg(0, 'A');
    CHECK(harness.host.handle(harness.machine, kr32::vm::syscall::PutChar));
    harness.machine.set_reg(0, '\n');
    CHECK(harness.host.handle(harness.machine, kr32::vm::syscall::PutChar));
    CHECK_EQ(harness.host.console(), std::string("A\n"));
    CHECK_EQ(harness.host.display().cell(0, 0).code, static_cast<std::uint16_t>('A'));
    CHECK_EQ(harness.host.display().cursor_row(), 1U);
    CHECK_EQ(harness.host.display().cursor_col(), 0U);
}
