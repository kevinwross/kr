#include "kr32/vm/display_bridge.h"

#include <cstdint>

#include <krcm/display/display_service.h>

namespace kr32::vm {
namespace {

// Guest memory as the common display service sees it (docs/display-abi.md
// §5.1). The range checks go through the machine's translation in the current
// mode, so a buffer in the null page, the device window or an unmapped hole is a
// status (-1), never a fault; the byte accessors then use the same translation in
// the current mode.
class GuestDisplayMemory final : public krcm::display::DisplayMemory {
public:
    explicit GuestDisplayMemory(core::Machine& machine) noexcept : machine_(machine) {}

    [[nodiscard]] std::uint32_t size() const override {
        return machine_.ram_base() + machine_.ram_size();
    }

    [[nodiscard]] bool valid_range(std::uint32_t address,
                                   std::uint32_t length) const override {
        if (length == 0) {
            return true;
        }
        return machine_.valid_virtual_range(address, length, false) &&
               machine_.valid_virtual_range(address, length, true);
    }

    bool read(std::uint32_t address, std::uint8_t* destination,
              std::uint32_t length) override {
        if (length == 0) {
            return true;
        }
        if (destination == nullptr) {
            return false;
        }
        for (std::uint32_t index = 0; index < length; ++index) {
            if (!machine_.read8(address + index, destination[index])) {
                return false;
            }
        }
        return true;
    }

    bool write(std::uint32_t address, const std::uint8_t* source,
               std::uint32_t length) override {
        if (length == 0) {
            return true;
        }
        if (source == nullptr) {
            return false;
        }
        for (std::uint32_t index = 0; index < length; ++index) {
            if (!machine_.write8(address + index, source[index])) {
                return false;
            }
        }
        return true;
    }

private:
    core::Machine& machine_;
};

bool range_overflows(std::uint32_t address, std::uint32_t count) {
    return static_cast<std::uint64_t>(address) + count >
           static_cast<std::uint64_t>(0xFFFF'FFFFU) + 1U;
}

}  // namespace

std::int32_t dispatch_display(core::Machine& machine,
                              krcm::display::TextDisplay& display) {
    using krcm::display::Command;
    using krcm::display::DisplayService;
    using krcm::display::kStatusBadArgument;

    const auto command = static_cast<Command>(machine.reg(0));
    const std::uint32_t address = machine.reg(1);
    const std::uint32_t length = machine.reg(2);
    const std::uint32_t words = DisplayService::required_words(command);

    // The canonical block is little-endian 32-bit words (docs/display-abi.md
    // §3). A known command with a block validates its exact byte length and the
    // whole range before the service touches guest memory; a command with no
    // block ignores the block registers, and an unknown command is answered -3
    // by the service.
    std::uint32_t block[krcm::display::kCanonicalWords] = {};
    if (words > 0) {
        if (length != words * 4u || range_overflows(address, length) ||
            !machine.valid_virtual_range(address, length, true)) {
            machine.set_reg(0, static_cast<std::uint32_t>(kStatusBadArgument));
            return kStatusBadArgument;
        }
        for (std::uint32_t index = 0; index < words; ++index) {
            if (!machine.read32(address + index * 4u, block[index])) {
                machine.set_reg(0, static_cast<std::uint32_t>(kStatusBadArgument));
                return kStatusBadArgument;
            }
        }
    }

    GuestDisplayMemory guest_memory(machine);
    std::int32_t status = DisplayService::execute(display, guest_memory, command, block, words);

    if (words > 0) {
        for (std::uint32_t index = 0; index < words; ++index) {
            if (!machine.write32(address + index * 4u, block[index])) {
                status = kStatusBadArgument;
                break;
            }
        }
    }
    machine.set_reg(0, static_cast<std::uint32_t>(status));
    return status;
}

}  // namespace kr32::vm
