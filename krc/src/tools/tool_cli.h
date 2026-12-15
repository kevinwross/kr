// Command-line helpers shared by `krc image` and `krld`.
//
// The two front ends are deliberately different commands over one linker, so the
// options that describe a link -- section placement and the section-size report --
// must not be implemented twice: a layout file or a size report that differs by
// spelling between them is a second linker contract. Keeping the parser and the
// renderer header-only avoids adding a shared library target for two callers.
#pragma once

#include <cstdint>
#include <fstream>
#include <limits>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "krc/listing.h"
#include "krc/toolchain.h"

namespace krc::toolcli {

// Decimal or `0x`/`0X` hexadecimal, with overflow refused. This is the `--base`
// and layout-address grammar both tools document.
inline bool parse_address(std::string_view text, std::uint64_t& value) {
    value = 0;
    std::uint64_t base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text.remove_prefix(2);
    }
    if (text.empty()) {
        return false;
    }
    for (const char character : text) {
        unsigned digit = 0;
        if (character >= '0' && character <= '9') {
            digit = static_cast<unsigned>(character - '0');
        } else if (base == 16 && character >= 'a' && character <= 'f') {
            digit = static_cast<unsigned>(character - 'a' + 10);
        } else if (base == 16 && character >= 'A' && character <= 'F') {
            digit = static_cast<unsigned>(character - 'A' + 10);
        } else {
            return false;
        }
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / base) {
            return false;
        }
        value = value * base + digit;
    }
    return true;
}

// Reads a `--layout` file: one `NAME ADDRESS` placement per line, blank lines and
// lines whose first character is `#` ignored. An existing `section_addresses`
// vector is appended to, so a caller can combine files and direct placements.
inline bool read_layout_file(
    std::string_view path,
    std::vector<krc::toolchain::SectionPlacement>& placements, std::string& error) {
    std::ifstream layout{std::string(path)};
    if (!layout) {
        error = "cannot open layout '" + std::string(path) + "'";
        return false;
    }
    std::string line;
    while (std::getline(layout, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        std::istringstream stream(line);
        std::string name;
        std::string address_text;
        if (!(stream >> name >> address_text)) {
            error = "invalid layout line '" + line + "'";
            return false;
        }
        std::uint64_t address = 0;
        if (!parse_address(address_text, address)) {
            error = "invalid layout address '" + address_text + "'";
            return false;
        }
        placements.push_back({std::move(name), address});
    }
    return true;
}

// The `--print-size` report. `krld` and `krc image` both emit this exact line per
// section, so a script can consume either tool's output without a mode switch.
inline void print_section_sizes(std::ostream& out,
                                const std::vector<krc::toolchain::SectionInfo>& sections) {
    for (const krc::toolchain::SectionInfo& section : sections) {
        out << section.name << " 0x" << std::hex << section.address << std::dec
            << " size=" << section.size << " align=" << section.alignment << '\n';
    }
}

}  // namespace krc::toolcli
