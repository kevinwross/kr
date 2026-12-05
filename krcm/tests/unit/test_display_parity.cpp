// The cross-VM display parity matrix on the reference binding.
//
// The other three suites run the same case table (display_parity_matrix.h) over their own
// VM's guest hypercall front end. This file runs it over `krcm::display` itself: the
// canonical 32-bit block and the shared service with a flat guest memory, so the reference
// reading of every case is pinned beside the per-VM bindings. A case that passes here but
// fails on a VM names the binding as the thing that drifted.

#include "doctest.h"

#include "display_parity_matrix.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

using display_parity::Binding;
using krcm::display::Command;
using krcm::display::DisplayMemory;
using krcm::display::DisplayService;
using krcm::display::TextDisplay;

// The guest map's reserved null page: every VM rejects address 0 as a guest buffer.
constexpr std::uint32_t kNullPageEnd = 0x1000;

// A flat guest memory with the reserved null page, the way every VM's guest map rejects
// address 0 (docs/display-abi.md §5.1: the address map's reserved windows stay outside the
// DisplayMemory view).
class FlatGuestMemory final : public DisplayMemory {
public:
    explicit FlatGuestMemory(std::uint32_t size) : bytes_(size, 0) {}

    [[nodiscard]] std::uint32_t size() const override {
        return static_cast<std::uint32_t>(bytes_.size());
    }
    [[nodiscard]] bool valid_range(std::uint32_t address,
                                   std::uint32_t length) const override {
        if (length == 0) {
            return true;
        }
        if (address < kNullPageEnd || address > size()) {
            return false;
        }
        return length <= size() - address;
    }
    bool read(std::uint32_t address, std::uint8_t* destination,
              std::uint32_t length) override {
        if (!valid_range(address, length)) {
            return false;
        }
        std::memcpy(destination, bytes_.data() + address, length);
        return true;
    }
    bool write(std::uint32_t address, const std::uint8_t* source,
               std::uint32_t length) override {
        if (!valid_range(address, length)) {
            return false;
        }
        std::memcpy(bytes_.data() + address, source, length);
        return true;
    }

private:
    std::vector<std::uint8_t> bytes_;
};

// The canonical block is little-endian 32-bit words (docs/display-abi.md §3), so the
// reference binding translates explicitly instead of relying on the host's byte order.
bool read_word_le(DisplayMemory& memory, std::uint32_t address, std::uint32_t& value) {
    std::uint8_t bytes[4] = {};
    if (!memory.read(address, bytes, sizeof bytes)) {
        return false;
    }
    value = static_cast<std::uint32_t>(bytes[0]) |
            (static_cast<std::uint32_t>(bytes[1]) << 8) |
            (static_cast<std::uint32_t>(bytes[2]) << 16) |
            (static_cast<std::uint32_t>(bytes[3]) << 24);
    return true;
}

bool write_word_le(DisplayMemory& memory, std::uint32_t address, std::uint32_t value) {
    const std::uint8_t bytes[4] = {
        static_cast<std::uint8_t>(value & 0xFFu),
        static_cast<std::uint8_t>((value >> 8) & 0xFFu),
        static_cast<std::uint8_t>((value >> 16) & 0xFFu),
        static_cast<std::uint8_t>((value >> 24) & 0xFFu),
    };
    return memory.write(address, bytes, sizeof bytes);
}

class ReferenceBinding final : public Binding {
public:
    ReferenceBinding() { reset(); }

    void reset() override {
        display_ = TextDisplay();
        memory_ = FlatGuestMemory(0x10000);
    }

    [[nodiscard]] TextDisplay& display() override { return display_; }

    bool write_guest(std::uint32_t address, const void* data, std::size_t size) override {
        return memory_.write(address, static_cast<const std::uint8_t*>(data),
                             static_cast<std::uint32_t>(size));
    }
    bool read_guest(std::uint32_t address, void* data, std::size_t size) override {
        return memory_.read(address, static_cast<std::uint8_t*>(data),
                            static_cast<std::uint32_t>(size));
    }

    std::int32_t execute(Command command, const std::vector<std::uint32_t>& fields,
                         std::vector<std::uint32_t>* out) override {
        const std::uint32_t words = DisplayService::required_words(command);
        if (fields.size() > words) {
            return krcm::display::kStatusBadArgument;
        }
        std::uint32_t block[krcm::display::kCanonicalWords] = {};
        for (std::size_t index = 0; index < fields.size(); ++index) {
            block[index] = fields[index];
        }
        const std::int32_t status =
            DisplayService::execute(display_, memory_, command, block, words);
        if (out != nullptr) {
            out->assign(DisplayService::required_words(command), 0);
            for (std::size_t index = 0; index < out->size(); ++index) {
                (*out)[index] = block[index];
            }
        }
        return status;
    }

    std::int32_t execute_raw(Command command, std::uint32_t block_address,
                             std::uint32_t block_length) override {
        const std::uint32_t words = DisplayService::required_words(command);
        std::uint32_t block[krcm::display::kCanonicalWords] = {};
        if (words > 0) {
            if (block_length != words * 4u ||
                !memory_.valid_range(block_address, block_length)) {
                return krcm::display::kStatusBadArgument;
            }
            for (std::uint32_t index = 0; index < words; ++index) {
                if (!read_word_le(memory_, block_address + index * 4u, block[index])) {
                    return krcm::display::kStatusBadArgument;
                }
            }
        }
        const std::int32_t status =
            DisplayService::execute(display_, memory_, command, block, words);
        if (words > 0) {
            for (std::uint32_t index = 0; index < words; ++index) {
                (void)write_word_le(memory_, block_address + index * 4u, block[index]);
            }
        }
        return status;
    }

    [[nodiscard]] std::uint32_t block_address() const override { return 0x2000; }
    [[nodiscard]] std::uint32_t buffer_address() const override { return 0x3000; }
    [[nodiscard]] std::uint32_t string_address() const override { return 0x4000; }
    [[nodiscard]] std::uint32_t block_bytes(Command command) const override {
        return DisplayService::required_words(command) * 4u;
    }
    [[nodiscard]] bool wide_block() const override { return true; }

private:
    TextDisplay display_;
    FlatGuestMemory memory_{0x10000};
};

}  // namespace

TEST_CASE("display parity: the reference service binding") {
    for (const auto& test : display_parity::all_cases()) {
        ReferenceBinding binding;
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
