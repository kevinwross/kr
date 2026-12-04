#include "commands.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "kr216/encoding.h"
#include "kr216/image.h"

namespace kr216 {
namespace {

bool read_file(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return stream.eof() || !stream.fail();
}

// Prints one executable section as an address, bytes and assembly listing. The
// bytes come from the file's payload, so the listing is what the linker produced.
void disassemble_section(const std::vector<std::uint8_t>& bytes,
                         const ImageSection& section) {
    std::printf("; %s at %04X, %u bytes\n", section.name.c_str(), section.address,
                static_cast<unsigned>(section.size));
    std::uint32_t offset = 0;
    while (offset < section.size) {
        const std::uint8_t* code = bytes.data() + section.offset + offset;
        const std::size_t available = section.size - offset;
        const auto address = static_cast<std::uint16_t>(section.address + offset);
        Instruction instruction;
        // The listing knows the load address, so a relative branch shows its
        // absolute target rather than a displacement.
        const auto status = decode(code, available, instruction, address);
        if (status != DecodeStatus::Ok) {
            std::printf("%04X: %02X", address, code[0]);
            std::printf("                    %s\n",
                        status == DecodeStatus::NeedMoreBytes ? "?" : ".byte");
            offset += 1;
            continue;
        }
        char hex[32] = {};
        for (int index = 0; index < instruction.length; ++index) {
            std::snprintf(hex + index * 3, 4, "%02X ", code[index]);
        }
        std::printf("%04X: %-11s  %s\n", address, hex, disassemble(instruction).c_str());
        offset += instruction.length;
    }
}

}  // namespace

krcm::app::Stop run_dis(const std::string& image_path) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(image_path, bytes)) {
        std::fprintf(stderr, "kr216: cannot open %s\n", image_path.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    Image image;
    std::string error;
    if (!Image::parse(bytes.data(), bytes.size(), image, error)) {
        std::fprintf(stderr, "kr216: %s\n", error.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    for (const ImageSection& section : image.sections) {
        if (!section.allocated() || !section.executable() || section.nobits()) {
            continue;
        }
        disassemble_section(bytes, section);
    }
    return {krcm::app::StopKind::Clean, 0};
}

krcm::app::Stop run_size(const std::string& image_path) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(image_path, bytes)) {
        std::fprintf(stderr, "kr216: cannot open %s\n", image_path.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    Image image;
    std::string error;
    if (!Image::parse(bytes.data(), bytes.size(), image, error)) {
        std::fprintf(stderr, "kr216: %s\n", error.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    std::printf("container: entry=0x%04X base=0x%08X sections=%u\n", image.entry,
                image.image_base, static_cast<unsigned>(image.sections.size()));
    for (const ImageSection& section : image.sections) {
        std::printf("  %-16s addr=0x%04X size=%6u align=%2u type=%u flags=0x%04X\n",
                    section.name.c_str(), section.address, static_cast<unsigned>(section.size),
                    static_cast<unsigned>(section.alignment), static_cast<unsigned>(section.type),
                    static_cast<unsigned>(section.flags));
    }
    return {krcm::app::StopKind::Clean, 0};
}

}  // namespace kr216
