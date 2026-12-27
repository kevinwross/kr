#include "krc/image/k232.h"

#include <cstddef>
#include <cstdint>

namespace krc::image {
namespace {

constexpr std::uint32_t kHeaderSize = 64;
constexpr std::uint32_t kSectionRecordSize = 32;
constexpr std::uint16_t kContainerVersion = 1;
constexpr std::uint16_t kKindExecutable = 2;
constexpr std::size_t kCrcField = 48;

std::uint16_t read_u16(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

std::uint32_t read_u32(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) |
           (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

// CRC32 of the container with its own checksum field read as zero, matching the
// linker writer and the VM loader (ADR 0058).
std::uint32_t crc32_with_zeroed_crc(std::span<const std::uint8_t> bytes) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        const std::uint8_t byte =
            index >= kCrcField && index < kCrcField + 4 ? 0 : bytes[index];
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

}  // namespace

bool read_k232_section(std::span<const std::uint8_t> container, std::string_view name,
                       std::span<const std::uint8_t>& payload, std::string& error) {
    if (container.size() < kHeaderSize || container[0] != 'K' || container[1] != '2' ||
        container[2] != '3' || container[3] != '2') {
        error = "the file is not a K232 container";
        return false;
    }
    if (read_u16(container, 4) != kContainerVersion) {
        error = "the K232 container version is not 1";
        return false;
    }
    if (read_u16(container, 6) != kKindExecutable) {
        error = "the K232 container kind is not an executable";
        return false;
    }
    if (read_u32(container, 12) != kHeaderSize) {
        error = "the K232 header size is not 64";
        return false;
    }
    if (read_u32(container, 44) != container.size()) {
        error = "the K232 file size does not match the buffer";
        return false;
    }
    // Verify the checksum before trusting any table or name: a hostile container
    // is as likely to carry a corrupt string table as a corrupt payload. A zero
    // checksum field means absent, as the container defines.
    const auto stored_crc = read_u32(container, kCrcField);
    if (stored_crc != 0 && crc32_with_zeroed_crc(container) != stored_crc) {
        error = "the K232 checksum does not match";
        return false;
    }
    const auto count = read_u16(container, 22);
    const std::uint32_t table = read_u32(container, 32);
    const std::uint32_t strings = read_u32(container, 36);
    const std::uint32_t strings_size = read_u32(container, 40);
    if (table > container.size() ||
        static_cast<std::size_t>(count) >
            (container.size() - table) / kSectionRecordSize) {
        error = "the section table runs past the container";
        return false;
    }
    if (strings > container.size() || strings_size > container.size() - strings) {
        error = "the string table runs past the container";
        return false;
    }
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::size_t at = table + static_cast<std::size_t>(i) * kSectionRecordSize;
        const std::uint32_t name_offset = read_u32(container, at);
        if (name_offset >= strings_size) {
            error = "a section name offset is outside the string table";
            return false;
        }
        const std::size_t name_at = strings + name_offset;
        std::size_t name_end = name_at;
        while (name_end < static_cast<std::size_t>(strings) + strings_size &&
               container[name_end] != 0) {
            ++name_end;
        }
        if (name_end >= static_cast<std::size_t>(strings) + strings_size) {
            error = "a section name is not terminated inside the string table";
            return false;
        }
        const std::string_view section_name(
            reinterpret_cast<const char*>(container.data() + name_at),
            name_end - name_at);
        if (section_name != name) {
            continue;
        }
        const std::uint32_t offset = read_u32(container, at + 12);
        const std::uint32_t size = read_u32(container, at + 16);
        if (static_cast<std::uint64_t>(offset) + size > container.size()) {
            error = "the section payload runs past the container";
            return false;
        }
        payload = container.subspan(offset, size);
        return true;
    }
    error = "the container has no section named " + std::string(name);
    return false;
}

}  // namespace krc::image
