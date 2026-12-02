#pragma once

// The typed view a VM's `configure` receives (`cli-contract.md` §6): values have
// already been parsed and converted by the surface-2 parser, so a subsystem never
// sees a string key or re-parses a value. The reader records which options were
// taken, which is how the coverage test proves nothing declared was skipped and
// nothing undeclared was read.

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "krcm/surface2/model.h"
#include "krcm/surface2/parse.h"

namespace krcm::app {

// Presence is explicit: `set` says whether the caller named the option at all.
template <typename T>
struct Opt {
    T value{};
    bool set = false;
    [[nodiscard]] explicit operator bool() const noexcept { return set; }
};

class Reader {
public:
    explicit Reader(const surface2::Parsed& parsed) noexcept;

    [[nodiscard]] surface2::VmId vm() const noexcept { return vm_; }
    void set_vm(surface2::VmId vm) noexcept { vm_ = vm; }

    // The command and image the driver resolved, so a VM's configure knows which
    // command it is filling options for.
    [[nodiscard]] std::string_view command() const noexcept;
    [[nodiscard]] std::string_view image() const noexcept;
    [[nodiscard]] std::span<const std::string_view> guest_args() const noexcept;

    [[nodiscard]] bool flag(std::string_view name) noexcept;
    [[nodiscard]] Opt<std::uint64_t> number(std::string_view name) noexcept;
    [[nodiscard]] Opt<std::string_view> text(std::string_view name) noexcept;
    [[nodiscard]] bool has(std::string_view name) noexcept;

    // Repeatable options: every occurrence recorded in order.
    [[nodiscard]] std::vector<std::string_view> texts(std::string_view name) noexcept;

    // The options the VM consumed, for the coverage test and the driver's debug
    // output. Declared-but-unconsumed names are reported, never fatal.
    [[nodiscard]] std::span<const std::uint8_t> consumed() const noexcept { return consumed_; }
    [[nodiscard]] std::vector<std::string_view> unconsumed() const;

private:
    [[nodiscard]] std::optional<std::size_t> index_of(std::string_view name) noexcept;
    void mark(std::size_t index) noexcept;

    surface2::VmId vm_ = surface2::VmId::Kr32;
    const surface2::Parsed* parsed_ = nullptr;
    std::vector<std::uint8_t> consumed_;
};

}  // namespace krcm::app
