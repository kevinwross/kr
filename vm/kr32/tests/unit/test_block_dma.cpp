#include "doctest.h"

#include "kr32/core/devices.h"
#include "kr32/core/machine.h"

#include <cstdint>

using namespace kr32::core;

namespace {

constexpr std::uint32_t kRamBytes = 0x1'0000U;

std::uint32_t start_transfer(DeviceBus& bus, std::uint32_t address,
                             std::uint32_t count, std::uint32_t command) {
    REQUIRE(bus.write32(kBlockBase + BlockDevice::Address, address));
    REQUIRE(bus.write32(kBlockBase + BlockDevice::Count, count));
    REQUIRE(bus.write32(kBlockBase + BlockDevice::Command, command));
    return bus.block().status();
}

} // namespace

TEST_CASE("block dma rejects an end address that wraps past 2^32") {
    Machine machine(Machine::Options{kRamBytes, 0, false});
    DeviceBus bus;
    bus.attach_machine(machine);
    machine.attach_devices(&bus, false);

    // Seed the block storage through a valid guest-to-block transfer.
    const std::uint32_t source = kRamBase + 0x100U;
    for (std::uint32_t index = 0; index < 8U; ++index) {
        REQUIRE(machine.write8(source + index,
                               static_cast<std::uint8_t>(0xA0U + index)));
    }
    REQUIRE(start_transfer(bus, source, 8U, 3U) == 1U); // start | guest->block
    for (std::uint32_t index = 0; index < 8U; ++index) {
        REQUIRE(bus.block().storage()[index] == static_cast<std::uint8_t>(0xA0U + index));
    }

    // A valid block-to-guest transfer round-trips the pattern.
    const std::uint32_t destination = kRamBase + 0x200U;
    REQUIRE(start_transfer(bus, destination, 8U, 1U) == 1U); // start | block->guest
    for (std::uint32_t index = 0; index < 8U; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(destination + index, value));
        CHECK(value == static_cast<std::uint8_t>(0xA0U + index));
    }

    // Starting at the last two ROM bytes with a count of 8 wraps at index 2.
    // Before the end-address check the two ROM bytes overwrote storage[0..1]
    // before the wrapped access failed.
    const std::uint32_t status = start_transfer(bus, 0xFFFF'FFFEU, 8U, 3U);
    CHECK((status & (1U << 2)) != 0); // error bit
    for (std::uint32_t index = 0; index < 8U; ++index) {
        CHECK(bus.block().storage()[index] ==
              static_cast<std::uint8_t>(0xA0U + index));
    }
}
