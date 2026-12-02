#include "commands.h"

#include "kr32/container/container.h"
#include "kr32/dis/disassembler.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace kr32 {
namespace {

bool read_file(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return input.eof() || !input.fail();
}

}  // namespace

krcm::app::Stop run_dis(const std::string& image_path) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(image_path, bytes)) {
        std::fprintf(stderr, "kr32 dis: cannot open %s\n", image_path.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    disassembler::Options options;
    options.base = 0x0001'0000;
    std::printf("%s", disassembler::disassemble(bytes, options).c_str());
    return {krcm::app::StopKind::Clean, 0};
}

krcm::app::Stop run_size(const std::string& image_path) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(image_path, bytes)) {
        std::fprintf(stderr, "kr32 size: cannot open %s\n", image_path.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    container::Image image;
    container::Error error;
    if (!container::read(bytes, image, error)) {
        std::fprintf(stderr, "kr32 size: %s\n", error.message.c_str());
        return {krcm::app::StopKind::HostError, 0};
    }
    std::printf("%-16s %10s %10s %10s\n", "SECTION", "ADDRESS", "SIZE", "ALIGN");
    for (const container::Section& section : image.sections) {
        std::printf("%-16s 0x%08X 0x%08X %10u\n", section.name.c_str(), section.address,
                    section.size, section.alignment);
    }
    std::printf("entry=0x%08X base=0x%08X type=%s\n", image.entry, image.base,
                image.type == container::ImageType::Executable ? "executable" : "object");
    return {krcm::app::StopKind::Clean, 0};
}

}  // namespace kr32
