#include <doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "input_encoding.h"
#include "kr32/core/devices.h"

// The family keyboard convention (vm/kr232/src/input_encoding.*, adopted for kr32
// by gaps.md G-020): one key-down word per character, ASCII in the low byte, SHIFT
// in modifier bit 0, no scancode.
namespace {

std::uint32_t event(std::string_view text) {
    const std::vector<std::uint32_t> events = kr32::encode_keyboard_text(text);
    REQUIRE(events.size() == 1);
    return events.front();
}

}  // namespace

TEST_CASE("kr32: keyboard text matches the family event convention") {
    const auto pack = core::KeyboardDevice::pack_event;

    CHECK(event("a") == pack('a', 0, 0, 0));
    CHECK(event("A") == pack('a', 1, 0, 0));      // unshifted key plus SHIFT
    CHECK(event("1") == pack('1', 0, 0, 0));
    CHECK(event("!") == pack('!', 1, 0, 0));      // US layout reaches it with Shift
    CHECK(event("\n") == pack('\n', 0, 0, 0));    // control codes stay verbatim
    CHECK(event("\t") == pack('\t', 0, 0, 0));
}

TEST_CASE("kr32: keyboard text skips bytes the convention has no key for") {
    CHECK(kr32::encode_keyboard_text("").empty());
    CHECK(kr32::encode_keyboard_text("\x01").empty());
    // A multi-byte UTF-8 character is four bytes above 0x7F and produces nothing.
    CHECK(kr32::encode_keyboard_text("\xC3\xA9").empty());
}

TEST_CASE("kr32: keyboard text preserves order") {
    const auto pack = core::KeyboardDevice::pack_event;
    const std::vector<std::uint32_t> events = kr32::encode_keyboard_text("Hi!");
    REQUIRE(events.size() == 3);
    CHECK(events[0] == pack('h', 1, 0, 0));
    CHECK(events[1] == pack('i', 0, 0, 0));
    CHECK(events[2] == pack('!', 1, 0, 0));
}
TEST_CASE("kr32: encoded words reach the keyboard device") {
    core::DeviceBus bus;
    for (const std::uint32_t event : kr32::encode_keyboard_text("Hi")) {
        CHECK(bus.keyboard().push_event(event));
    }
    std::uint32_t status = 0;
    REQUIRE(bus.keyboard().read(core::KeyboardDevice::Status, status));
    CHECK((status & core::KeyboardDevice::StatusAvailable) != 0);
    CHECK(((status >> 8) & 0xFFu) == 2u);

    std::uint32_t data = 0;
    REQUIRE(bus.keyboard().read(core::KeyboardDevice::Data, data));
    CHECK(data == core::KeyboardDevice::pack_event('h', 1, 0, 0));
    REQUIRE(bus.keyboard().read(core::KeyboardDevice::Data, data));
    CHECK(data == core::KeyboardDevice::pack_event('i', 0, 0, 0));
}
