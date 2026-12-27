#include "kr232_image.h"

#include <algorithm>
#include <map>

#include "linker/kro_object.h"
#include "linker/linker.h"

namespace krc::linker {
namespace {

constexpr std::uint32_t kHeaderSize = 64;
constexpr std::uint32_t kSectionRecordSize = 32;
constexpr std::uint32_t kKernelLimit = 0x08000000u;
constexpr std::uint32_t kUserLimit = 0x10000000u;
constexpr std::uint16_t kKindExecutable = 2;
constexpr std::uint16_t kTargetId = 5;
constexpr std::uint16_t kAbiVersion = 3;
constexpr std::uint32_t kFlagDebug = 1;
constexpr std::uint16_t kTypeProgbits = 1;
constexpr std::uint16_t kTypeNobits = 8;

void put32(std::vector<std::uint8_t>& out, std::size_t at, std::uint32_t value) {
    out[at] = static_cast<std::uint8_t>(value & 0xFF);
    out[at + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[at + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    out[at + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

void put16(std::vector<std::uint8_t>& out, std::size_t at, std::uint16_t value) {
    out[at] = static_cast<std::uint8_t>(value & 0xFF);
    out[at + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

bool is_power_of_two(std::uint16_t value) { return value != 0 && (value & (value - 1)) == 0; }

bool is_nobits(const Kr232Section& section) { return section.type == kTypeNobits; }

std::uint64_t section_extent(const Kr232Section& section) {
    return is_nobits(section) ? section.size : section.data.size();
}

}  // namespace

bool write_kr232_image(const Kr232Image& image, std::vector<std::uint8_t>& out,
                       std::string& error) {
    out.clear();
    // A kernel image carries a 4-byte `.reset` at 0x0100 holding the entry
    // address; a user image does not (ADR 0058, audit A7). A caller-supplied one
    // is kept rather than duplicated.
    std::vector<Kr232Section> sections = image.sections;
    if (image.image_base == 0) {
        const auto has_reset = std::any_of(
            sections.begin(), sections.end(),
            [](const Kr232Section& section) { return section.name == ".reset"; });
        if (!has_reset) {
            Kr232Section reset;
            reset.name = ".reset";
            reset.type = 1;
            reset.flags = 1;  // allocated, not executable
            reset.address = 0x0100;
            reset.alignment = 4;
            reset.data = {static_cast<std::uint8_t>(image.entry & 0xFF),
                          static_cast<std::uint8_t>((image.entry >> 8) & 0xFF),
                          static_cast<std::uint8_t>((image.entry >> 16) & 0xFF),
                          static_cast<std::uint8_t>((image.entry >> 24) & 0xFF)};
            sections.push_back(std::move(reset));
        }
    }
    if (sections.empty()) {
        error = "an image needs at least one section";
        return false;
    }
    if (sections.size() > 0xFFFF) {
        error = "kr232 image has too many sections for the 16-bit count";
        return false;
    }
    if (image.image_base != 0 && image.image_base != 0x08000000u) {
        error = "the image base is 0 for a kernel image or 0x08000000 for a user image";
        return false;
    }
    const std::uint32_t low = image.image_base;
    const std::uint32_t high = image.image_base == 0 ? kKernelLimit : kUserLimit;

    // Allocated sections must not overlap, and the entry must be executable.
    // The names travel with the ranges: an overlap the caller cannot identify is
    // a puzzle rather than a diagnostic.
    struct Placed {
        std::uint64_t start;
        std::uint64_t end;
        std::string name;
        std::uint16_t flags;
        int type;
    };
    std::vector<Placed> allocated;
    bool entry_is_executable = false;
    for (const Kr232Section& section : sections) {
        if (!is_power_of_two(section.alignment)) {
            error = "a section alignment is not a power of two";
            return false;
        }
        if (section.type != kTypeProgbits && section.type != kTypeNobits) {
            error = "section '" + section.name + "' has type " +
                    std::to_string(section.type) +
                    "; the container records 1 (progbits) or 8 (nobits)";
            return false;
        }
        if (is_nobits(section) && !section.data.empty()) {
            error = "nobits section '" + section.name + "' carries payload bytes";
            return false;
        }
        if (!is_nobits(section) && section.size != 0 &&
            section.size != section.data.size()) {
            error = "progbits section '" + section.name +
                    "' has a size that does not match its payload";
            return false;
        }
        const std::uint64_t extent = section_extent(section);
        if (extent > 0xFFFFFFFFu) {
            error = "section '" + section.name +
                    "' is too large for the 32-bit size field";
            return false;
        }
        if ((section.flags & 0x0001u) == 0) {
            continue;  // unallocated, such as a debug section
        }
        const std::uint64_t start = section.address;
        // A nobits section's extent is its `size`, not the (empty) payload. Bounding
        // the extent against the remaining window also catches a start+extent wrap
        // that a single sum check would miss.
        if (start < low || start > high || extent > high - start) {
            error = "a section leaves the image's half of the memory map";
            return false;
        }
        const std::uint64_t end = start + extent;
        allocated.push_back(
            Placed{start, end, section.name, section.flags, static_cast<int>(section.type)});
        if ((section.flags & 4u) != 0 && image.entry >= start && image.entry < end) {
            entry_is_executable = true;
        }
    }
    if (!entry_is_executable) {
        error = "the entry is outside every executable section";
        return false;
    }
    std::sort(allocated.begin(), allocated.end(),
              [](const Placed& left, const Placed& right) { return left.start < right.start; });
    for (std::size_t i = 1; i < allocated.size(); ++i) {
        if (allocated[i].start < allocated[i - 1].end) {
            error = "two allocated sections overlap: '" + allocated[i - 1].name + "' (flags " +
                    std::to_string(allocated[i - 1].flags) + ", type " +
                    std::to_string(allocated[i - 1].type) + ") ends at " +
                    std::to_string(allocated[i - 1].end) + ", '" + allocated[i].name +
                    "' (flags " + std::to_string(allocated[i].flags) + ", type " +
                    std::to_string(allocated[i].type) + ") starts at " +
                    std::to_string(allocated[i].start);
            return false;
        }
    }

    // String table: one NUL-terminated name per section, offsets from its start.
    std::vector<std::uint8_t> strings;
    std::vector<std::uint32_t> name_offsets;
    for (const Kr232Section& section : sections) {
        const std::uint64_t name_bytes =
            static_cast<std::uint64_t>(section.name.size()) + 1;
        if (static_cast<std::uint64_t>(strings.size()) + name_bytes > 0xFFFFFFFFu) {
            error = "kr232 string table exceeds 32 bits";
            return false;
        }
        name_offsets.push_back(static_cast<std::uint32_t>(strings.size()));
        strings.insert(strings.end(), section.name.begin(), section.name.end());
        strings.push_back(0);
    }

    // Payloads follow the header; the table and string table follow the payloads.
    // Compute the layout in 64 bits: adding lengths in a u32 wrapped the cursor and
    // the file size, allocated a small buffer and then copied the full payloads
    // past its end (M-32).
    std::vector<std::uint32_t> file_offsets;
    std::uint64_t cursor = kHeaderSize;
    for (const Kr232Section& section : sections) {
        if (is_nobits(section)) {
            file_offsets.push_back(0);  // nobits has no payload to place
            continue;
        }
        if (cursor > 0xFFFFFFFFu ||
            section.data.size() > 0xFFFFFFFFu - cursor) {
            error = "kr232 section payloads exceed 32-bit file offsets";
            return false;
        }
        file_offsets.push_back(static_cast<std::uint32_t>(cursor));
        cursor += section.data.size();
    }
    const std::uint64_t record_bytes =
        static_cast<std::uint64_t>(kSectionRecordSize) * sections.size();
    const std::uint64_t strings_offset64 = cursor + record_bytes;
    const std::uint64_t file_size64 = strings_offset64 + strings.size();
    if (cursor > 0xFFFFFFFFu || strings_offset64 > 0xFFFFFFFFu ||
        file_size64 > 0xFFFFFFFFu) {
        error = "kr232 image exceeds 32-bit file offsets or size";
        return false;
    }
    const std::uint32_t table_offset = static_cast<std::uint32_t>(cursor);
    const std::uint32_t strings_offset = static_cast<std::uint32_t>(strings_offset64);
    const std::uint32_t file_size = static_cast<std::uint32_t>(file_size64);

    out.assign(file_size, 0);
    out[0] = 'K';
    out[1] = '2';
    out[2] = '3';
    out[3] = '2';
    put16(out, 4, 1);  // container version
    put16(out, 6, kKindExecutable);
    put32(out, 8, image.debug_present ? kFlagDebug : 0);
    put32(out, 12, kHeaderSize);
    put32(out, 16, image.entry);
    put16(out, 20, kAbiVersion);
    put16(out, 22, static_cast<std::uint16_t>(sections.size()));
    put16(out, 24, kTargetId);
    put16(out, 26, 0);
    put32(out, 28, image.image_base);
    put32(out, 32, table_offset);
    put32(out, 36, strings_offset);
    put32(out, 40, static_cast<std::uint32_t>(strings.size()));
    put32(out, 44, file_size);

    for (std::size_t i = 0; i < sections.size(); ++i) {
        const Kr232Section& section = sections[i];
        std::copy(section.data.begin(), section.data.end(), out.begin() + file_offsets[i]);
        const std::uint32_t at = table_offset + static_cast<std::uint32_t>(i) * kSectionRecordSize;
        put32(out, at, name_offsets[i]);
        put16(out, at + 4, section.type);
        put16(out, at + 6, section.flags);
        put32(out, at + 8, section.address);
        put32(out, at + 12, file_offsets[i]);
        put32(out, at + 16, static_cast<std::uint32_t>(section_extent(section)));
        put16(out, at + 20, section.alignment);
    }
    std::copy(strings.begin(), strings.end(), out.begin() + strings_offset);

    put32(out, 48, 0);  // the CRC field is zero while the CRC is computed
    put32(out, 48, crc32(out));
    return true;
}

bool write_kr232_container(const LinkedImage& linked, std::vector<std::uint8_t>& out,
                           std::string& error) {
    if (linked.entry > 0xFFFFFFFFu) {
        error = "kr232 entry exceeds 32 bits";
        return false;
    }
    Kr232Image image;
    image.entry = static_cast<std::uint32_t>(linked.entry);
    // A kernel image is linked above the vector table but its container base is 0;
    // only a user image records 0x08000000.
    image.image_base = linked.base == 0x08000000u ? 0x08000000u : 0u;
    for (const LinkedSection& section : linked.sections) {
        if (section.address > 0xFFFFFFFFu) {
            error = "kr232 section '" + section.name + "' address exceeds 32 bits";
            return false;
        }
        if (section.alignment > 0xFFFFu) {
            error = "kr232 section '" + section.name + "' alignment exceeds 16 bits";
            return false;
        }
        if (section.size > 0xFFFFFFFFu) {
            error = "kr232 section '" + section.name + "' is too large for the container";
            return false;
        }
        Kr232Section out_section;
        out_section.name = section.name;
        out_section.address = static_cast<std::uint32_t>(section.address);
        out_section.alignment = static_cast<std::uint16_t>(section.alignment);
        // The KRO type is not the container type: a `.data` section is KRO type 3
        // but a progbits (1) record, and `.bss` (KRO 4) is the nobits (8) record.
        // The writer previously copied the KRO number into the field, so `.data`
        // read as type 3, `.kdbg` (KRO Debug 8) read as nobits, and the container
        // flags were the linker's own rather than the type's. Derive both here the
        // way the kr216 writer does.
        switch (section.type) {
        case KroSectionType::None:
            // A hand-built kr232 Program can leave the KRO type unset (the
            // Section default). Keep those objects linkable: the flags still say
            // what the section is, so an allocated write-only extent with no
            // payload becomes nobits and everything else is progbits with the
            // input flags.
            out_section.type = ((section.flags & 0x1u) != 0 &&
                                (section.flags & 0x2u) != 0 &&
                                (section.flags & 0x4u) == 0 && section.data.empty())
                                   ? kTypeNobits
                                   : kTypeProgbits;
            out_section.flags = section.flags;
            if (is_nobits(out_section)) {
                out_section.size = section.size;
            }
            break;
        case KroSectionType::Text:
            out_section.type = kTypeProgbits;
            out_section.flags = 0x1 | 0x4;
            break;
        case KroSectionType::Rodata:
            out_section.type = kTypeProgbits;
            out_section.flags = 0x1;
            break;
        case KroSectionType::Data:
        case KroSectionType::InitArray:
        case KroSectionType::FiniArray:
        case KroSectionType::Other:
            out_section.type = kTypeProgbits;
            out_section.flags = 0x1 | 0x2;
            break;
        case KroSectionType::Bss:
            out_section.type = kTypeNobits;
            out_section.flags = 0x1 | 0x2;
            out_section.size = section.size;
            break;
        case KroSectionType::Debug:
            out_section.type = kTypeProgbits;
            out_section.flags = 0x8;
            out_section.address = 0;
            break;
        default:
            error = "kr232 section '" + section.name + "' has an unsupported type";
            return false;
        }
        if (!is_nobits(out_section)) {
            out_section.data = section.data;
        }
        if ((out_section.flags & 0x8u) != 0) {
            image.debug_present = true;
        }
        image.sections.push_back(std::move(out_section));
    }
    return write_kr232_image(image, out, error);
}

}  // namespace krc::linker
