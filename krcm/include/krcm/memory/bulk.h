#pragma once

// Host-side implementation of the family memory hypercall (SYS 6).
//
// Every VM validates the guest request block and the guest ranges in its own
// address model, then calls these two helpers on the validated host bytes. The
// move path is one host `memmove`, so copy and move are both overlap-safe; the
// fill path uses the host `memset` for byte fills and a host loop for the wider
// patterns. This is the seed of the optimized host libc implementation.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace krcm::memory {

enum class Operation : std::uint32_t {
    Copy = 0,
    Move = 1,
    Fill = 2,
};

struct Request {
    std::uint32_t operation = 0;
    std::uint32_t destination = 0;
    std::uint32_t source = 0;
    std::uint32_t count = 0;
    std::uint32_t value = 0;
    std::uint32_t element_size = 1;
};

[[nodiscard]] inline bool valid_operation(Operation operation) noexcept {
    return operation == Operation::Copy || operation == Operation::Move ||
           operation == Operation::Fill;
}

[[nodiscard]] inline bool valid_element_size(std::uint32_t element_size) noexcept {
    return element_size == 1 || element_size == 2 || element_size == 4;
}

inline void copy_bytes(void* destination, const void* source,
                       std::size_t count) noexcept {
    if (count != 0) {
        std::memmove(destination, source, count);
    }
}

inline void fill_bytes(void* destination, std::uint32_t pattern,
                       std::size_t count, std::uint32_t element_size) noexcept {
    if (count == 0) {
        return;
    }
    if (element_size == 1) {
        std::memset(destination, static_cast<int>(pattern & 0xFFu), count);
        return;
    }
    auto* bytes = static_cast<std::uint8_t*>(destination);
    for (std::size_t index = 0; index < count; ++index) {
        bytes[index] = static_cast<std::uint8_t>(
            (pattern >> (8u * (index % element_size))) & 0xFFu);
    }
}

} // namespace krcm::memory
