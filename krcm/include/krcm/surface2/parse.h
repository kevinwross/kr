#pragma once

// Surface 2 parsing (`cli-contract.md` §2, §4): one strict pass over a command
// line, with typed conversion and the contract's diagnostic wording. No I/O.
//
// The caller supplies the VM because the executable names it (P2); the parser
// has no aliases (P3), validates every value once (P4), and turns each option ×
// VM cell that is not implemented into a named line rather than an "unknown
// option" (P9).

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "krcm/surface2/model.h"

namespace krcm::surface2 {

struct Value {
    bool set = false;
    bool flag = false;
    std::string_view text;    // the declared text/path/enum spelling
    std::uint64_t number = 0; // converted address/count/size
};

struct Parsed {
    const CommandSpec* command = nullptr;
    std::string_view image;
    bool help_requested = false;
    bool version_requested = false;
    bool schema_requested = false;
    std::vector<std::string_view> guest_args;

    // Option values in declaration order (Value not set when absent).
    std::vector<Value> values;

    // Repeatable options keep every occurrence, in order.
    std::vector<std::vector<std::string_view>> repeat_values;

    [[nodiscard]] const Value& find(std::string_view name) const noexcept;
    [[nodiscard]] bool has(std::string_view name) const noexcept;
};

struct ParseResult {
    bool ok = false;
    Parsed parsed;
    std::string error;  // one line, starts with "<vm>: "
};

// Parses a command line that starts at the first word after the executable name:
// command, image, options, then anything after `--`.
[[nodiscard]] ParseResult parse(VmId vm, std::vector<std::string_view> args);

[[nodiscard]] std::string_view type_name(ValueType type) noexcept;

}  // namespace krcm::surface2
