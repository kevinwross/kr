#include "commands.h"

#include <kr232/decoder.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <span>
#include <iterator>
#include <string>
#include <vector>

namespace kr232 {
namespace {

bool read_file(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return true;
}

bool is_container(const std::vector<std::uint8_t>& bytes) {
    return bytes.size() >= 4 && bytes[0] == 'K' && bytes[1] == '2' && bytes[2] == '3' &&
           bytes[3] == '2';
}

std::uint16_t read16(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

std::uint32_t read32(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) |
           (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

// Prints `address: bytes  text` for one instruction, or one byte as data when the
// decoder refuses it -- a disassembler has to keep going through a byte stream it
// does not own.
void disassemble(const std::vector<std::uint8_t>& bytes, std::uint32_t base,
                 std::uint32_t address, std::uint32_t size) {
    std::uint32_t offset = 0;
    while (offset < size) {
        const std::uint32_t remaining = size - offset;
        const std::uint8_t* at = bytes.data() + base + offset;
        const auto span = std::span<const std::uint8_t>(at, remaining < 8 ? remaining : 8);
        const Decoded decoded = decode(span, address + offset);
        if (!decoded.ok || decoded.length == 0 || decoded.length > remaining) {
            std::printf("0x%08x: %02x          .byte 0x%02x\n", address + offset, at[0], at[0]);
            ++offset;
            continue;
        }
        std::string hex;
        char pair[4] = {};
        for (unsigned i = 0; i < decoded.length; ++i) {
            std::snprintf(pair, sizeof pair, "%02x", at[i]);
            hex += pair;
            if (i + 1 < decoded.length) {
                hex.push_back(' ');
            }
        }
        std::printf("0x%08x: %-24s %s\n", address + offset, hex.c_str(), decoded.text.c_str());
        offset += decoded.length;
    }
}

// The container header is 64 bytes (ADR 0058): entry at 16, section count at 22,
// image base at 28, section-table offset at 32, string-table offset at 36.
struct ContainerView {
    std::uint16_t count = 0;
    std::uint32_t table = 0;
    std::uint32_t strings = 0;
    std::uint32_t base = 0;
    std::uint32_t entry = 0;
};

bool container_view(const std::vector<std::uint8_t>& bytes, ContainerView& view) {
    if (bytes.size() < 64) {
        return false;
    }
    view.entry = read32(bytes, 16);
    view.count = read16(bytes, 22);
    view.base = read32(bytes, 28);
    view.table = read32(bytes, 32);
    view.strings = read32(bytes, 36);
    constexpr std::uint32_t kRecordSize = 32;
    const std::uint64_t table_end =
        static_cast<std::uint64_t>(view.table) + static_cast<std::uint64_t>(view.count) * kRecordSize;
    return table_end <= bytes.size() && view.strings <= bytes.size() &&
           view.table <= bytes.size();
}

std::string section_name(const std::vector<std::uint8_t>& bytes, const ContainerView& view,
                         std::uint32_t name_offset) {
    const std::size_t at = static_cast<std::size_t>(view.strings) + name_offset;
    if (at >= bytes.size()) {
        return "<name out of range>";
    }
    std::string name;
    while (at + name.size() < bytes.size() && bytes[at + name.size()] != 0) {
        name.push_back(static_cast<char>(bytes[at + name.size()]));
    }
    return name;
}

}  // namespace

void print_disassembly(const std::vector<std::uint8_t>& bytes, std::uint32_t base) {
    std::uint32_t offset = 0;
    while (offset < bytes.size()) {
        const std::uint32_t remaining = static_cast<std::uint32_t>(bytes.size()) - offset;
        const std::uint8_t* at = bytes.data() + offset;
        const auto span = std::span<const std::uint8_t>(at, remaining < 8 ? remaining : 8);
        const Decoded decoded = decode(span, base + offset);
        if (!decoded.ok || decoded.length == 0 || decoded.length > remaining) {
            char two[3] = {};
            std::snprintf(two, sizeof two, "%02x", at[0]);
            std::printf("%08x: %-17s  .byte 0x%02x\n", base + offset, two, at[0]);
            ++offset;
            continue;
        }
        std::string encoded;
        char pair[3] = {};
        for (unsigned byte = 0; byte < decoded.length; ++byte) {
            std::snprintf(pair, sizeof pair, "%02x", at[byte]);
            encoded += pair;
        }
        // The same fields as kr32's listing: address, one encoded field (left
        // justified to the family's 17 columns), two spaces, rendered text.
        std::printf("%08x: %-17s  %s\n", base + offset, encoded.c_str(),
                    decoded.text.c_str());
        offset += decoded.length;
    }
}

krcm::app::Stop run_dis(const std::string& image_path) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(image_path, bytes)) {
        std::fprintf(stderr, "kr232: cannot read '%s'\n", image_path.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    if (is_container(bytes)) {
        ContainerView view;
        if (!container_view(bytes, view)) {
            std::fputs("kr232: the .kr232 container is malformed\n", stderr);
            return {krcm::app::StopKind::HostError, 0};
        }
        constexpr std::uint32_t kRecordSize = 32;
        for (std::uint16_t i = 0; i < view.count; ++i) {
            const std::size_t at = view.table + static_cast<std::size_t>(i) * kRecordSize;
            const std::uint16_t flags = read16(bytes, at + 6);
            const std::uint32_t address = read32(bytes, at + 8);
            const std::uint32_t offset = read32(bytes, at + 12);
            const std::uint32_t size = read32(bytes, at + 16);
            if ((flags & 4u) == 0) {
                continue;  // not executable
            }
            if (static_cast<std::uint64_t>(offset) + size > bytes.size()) {
                std::fputs("kr232: a section runs past the container\n", stderr);
                return {krcm::app::StopKind::HostError, 0};
            }
            std::printf("; section 0x%08x, %u bytes\n", address, size);
            disassemble(bytes, offset, address, size);
        }
        return {krcm::app::StopKind::Clean, 0};
    }
    // A flat image is a kernel image: its reset word at 0x0100 names the entry.
    std::uint32_t entry = 0;
    if (bytes.size() >= 0x104) {
        entry = read32(bytes, 0x100);
        if (entry >= bytes.size()) {
            entry = 0;
        }
    }
    disassemble(bytes, entry, entry, static_cast<std::uint32_t>(bytes.size()) - entry);
    return {krcm::app::StopKind::Clean, 0};
}

krcm::app::Stop run_size(const std::string& image_path) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(image_path, bytes)) {
        std::fprintf(stderr, "kr232: cannot read '%s'\n", image_path.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    if (!is_container(bytes)) {
        std::printf("flat image: %zu bytes (no section table)\n", bytes.size());
        return {krcm::app::StopKind::Clean, 0};
    }
    ContainerView view;
    if (!container_view(bytes, view)) {
        std::fputs("kr232: the .kr232 container is malformed\n", stderr);
        return {krcm::app::StopKind::HostError, 0};
    }
    std::printf("container: entry=0x%08x base=0x%08x sections=%u\n", view.entry, view.base,
                view.count);
    constexpr std::uint32_t kRecordSize = 32;
    for (std::uint16_t i = 0; i < view.count; ++i) {
        const std::size_t at = view.table + static_cast<std::size_t>(i) * kRecordSize;
        const std::uint32_t name_offset = read32(bytes, at + 0);
        const std::uint16_t type = read16(bytes, at + 4);
        const std::uint16_t flags = read16(bytes, at + 6);
        const std::uint32_t address = read32(bytes, at + 8);
        const std::uint32_t size = read32(bytes, at + 16);
        const std::uint32_t alignment = read32(bytes, at + 20);
        std::printf("  %-16s addr=0x%08x size=%6u align=%2u type=%u flags=0x%04x\n",
                    section_name(bytes, view, name_offset).c_str(), address, size, alignment,
                    type, flags);
    }
    return {krcm::app::StopKind::Clean, 0};
}

}  // namespace kr232
