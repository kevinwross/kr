#include "kr32/vm/memory_bridge.h"

#include <cstdint>

#include <krcm/memory/bulk.h>

namespace kr32::vm {
namespace {

// The request block shape: six target-sized words (krcm/docs/memory-abi.md).
constexpr std::uint32_t kBlockWords = 6;
constexpr std::uint32_t kBlockBytes = kBlockWords * 4U;

// The shared status values: the guest libc ignores a rejected result, a raw
// caller can tell a malformed request from an unreachable range.
constexpr std::int32_t kErrorFault = -14;  // -EFAULT
constexpr std::int32_t kErrorValue = -22;  // -EINVAL

bool range_overflows(std::uint32_t address, std::uint32_t count) {
    return static_cast<std::uint64_t>(address) + count >
           static_cast<std::uint64_t>(0xFFFF'FFFFU) + 1U;
}

bool read_request(core::Machine& machine, std::uint32_t block,
                  krcm::memory::Request& request) {
    return machine.read32(block + 0U, request.operation) &&
           machine.read32(block + 4U, request.destination) &&
           machine.read32(block + 8U, request.source) &&
           machine.read32(block + 12U, request.count) &&
           machine.read32(block + 16U, request.value) &&
           machine.read32(block + 20U, request.element_size);
}

}  // namespace

std::int32_t dispatch_memory(core::Machine& machine) {
    using krcm::memory::Operation;

    const std::uint32_t block = machine.reg(0);
    const std::uint32_t length = machine.reg(1);
    if (length != kBlockBytes) {
        return kErrorValue;
    }
    if (!machine.valid_virtual_range(block, kBlockBytes, false)) {
        return kErrorFault;
    }

    krcm::memory::Request request;
    if (!read_request(machine, block, request)) {
        return kErrorFault;
    }
    if (!krcm::memory::valid_operation(static_cast<Operation>(request.operation))) {
        return kErrorValue;
    }
    if (!krcm::memory::valid_element_size(request.element_size)) {
        return kErrorValue;
    }

    const Operation operation = static_cast<Operation>(request.operation);
    const std::uint32_t count = request.count;
    if (range_overflows(request.destination, count)) {
        return kErrorValue;
    }
    if (!machine.valid_virtual_range(request.destination, count, true)) {
        return kErrorFault;
    }
    if (operation != Operation::Fill) {
        if (range_overflows(request.source, count)) {
            return kErrorValue;
        }
        if (!machine.valid_virtual_range(request.source, count, false)) {
            return kErrorFault;
        }
    }
    if (count == 0) {
        return 0;
    }

    if (operation == Operation::Fill) {
        std::uint8_t* destination =
            machine.identity_ram_bytes(request.destination, count);
        if (destination != nullptr) {
            krcm::memory::fill_bytes(destination, request.value, count,
                                     request.element_size);
            machine.note_host_write();
        } else if (!machine.fill_memory(request.destination, request.value,
                                        request.element_size, count)) {
            return kErrorFault;
        }
        return static_cast<std::int32_t>(count);
    }

    std::uint8_t* destination =
        machine.identity_ram_bytes(request.destination, count);
    std::uint8_t* source = machine.identity_ram_bytes(request.source, count);
    if (destination != nullptr && source != nullptr) {
        // copy_bytes is memmove-based, so one path serves copy and move.
        krcm::memory::copy_bytes(destination, source, count);
        machine.note_host_write();
    } else if (!machine.copy_memory(request.destination, request.source, count)) {
        return kErrorFault;
    }
    return static_cast<std::int32_t>(count);
}

}  // namespace kr32::vm
