#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "krc/frontend/source_manager.h"
#include "krc/target/target.h"
#include "krc/toolchain.h"
#include "krc/version.h"
#include "linker/archive.h"
#include "linker/kro_object.h"

#include "../tool_cli.h"

namespace toolchain = krc::toolchain;
namespace toolcli = krc::toolcli;

namespace {

void print_usage(std::ostream& out) {
    out << "krld " << krc::kVersionString << " - KRCompiler linker\n"
        << "\n"
        << "Usage: krld [options] objects... -o image\n"
        << "\n"
        << "Options:\n"
        << "  --version              Print the linker version\n"
        << "  --help, -h             Print this help\n"
        << "  --target=NAME          Target for .s inputs: kr32, kr216, kr232,\n"
        << "                         or kr64\n"
        << "  --entry=NAME           Entry symbol (default _start)\n"
        << "  --base=ADDR            Image base (default: 0x10000 for kr32/kr64, 0x200\n"
        << "                         for kr216/kr232)\n"
        << "  --flat                 Write the raw image instead of a container: allocated\n"
        << "                         sections at their addresses, no header\n"
        << "  -o FILE                Output image\n"
        << "  --map=FILE, --map FILE Write a deterministic image map\n"
        << "  --sym=FILE, --sym FILE Write the kr32 symbol sidecar: the image sections\n"
        << "                         plus the CRC of its flat form (kr32 only)\n"
        << "  --layout=FILE          Place sections using NAME ADDRESS lines\n"
        << "  --source-root=DIR      Rewrite absolute debug source paths under DIR\n"
        << "  --root-map=FROM=TO     Rewrite debug paths under absolute FROM as TO/...\n"
        << "                         (repeatable; the first match wins)\n"
        << "  --print-size           Print section addresses, sizes, and alignment\n"
        << "  --whole-archive        Link every archive member; archives are always\n"
        << "                         linked whole, so the flag is accepted for\n"
        << "                         compatibility and has no extra effect\n"
        << "  --gc-sections          Drop unreachable sections (opt-in)\n"
        << "\n"
        << "Inputs are KRO objects, .s assembly, or archives. The objects determine\n"
        << "the image target, so --target is needed only to assemble .s inputs.\n"
        << "\n"
        << "Exit status: 0 success; 1 processing or I/O failure;\n"
        << "             2 command-line usage error.\n";
}

bool read_binary_file(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << "krld: cannot open '" << path << "'\n";
        return false;
    }
    bytes.assign((std::istreambuf_iterator<char>(file)),
                 std::istreambuf_iterator<char>());
    if (file.bad()) {
        std::cerr << "krld: cannot read '" << path << "'\n";
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string entry = "_start";
    std::uint64_t base = 0x00010000;
    bool base_set = false;
    std::string output;
    std::string map_path;
    std::string layout_path;
    std::string source_root;
    std::vector<krc::frontend::RecordedPathMap> root_maps;
    bool print_size = false;
    // `--flat` writes the image the way a boot loader reads it: no container
    // header, allocated sections at their linked addresses.
    bool flat = false;
    std::string sym_path;
    bool gc_sections = false;
    std::optional<krc::target::TargetId> options_target;
    std::vector<std::string> inputs;

    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--version") {
            std::cout << "krld " << krc::kVersionString << '\n'
                  << "build " << krc::kBuildType << ", revision " << krc::kBuildRevision
                  << ", " << krc::kBuildCompiler << '\n';
            return 0;
        }
        if (argument == "--help" || argument == "-h") {
            print_usage(std::cout);
            return 0;
        }
        if (argument == "-o") {
            if (index + 1 >= argc) {
                std::cerr << "krld: -o requires a file\n";
                return 2;
            }
            output = argv[++index];
            continue;
        }
        if (argument.starts_with("--source-root=")) {
            source_root =
                std::string(argument.substr(std::string_view("--source-root=").size()));
            continue;
        }
        if (argument.starts_with("--root-map=")) {
            const auto operand =
                argument.substr(std::string_view("--root-map=").size());
            const auto separator = operand.rfind('=');
            if (separator == std::string_view::npos || separator == 0 ||
                separator + 1 >= operand.size()) {
                std::cerr << "krld: --root-map requires FROM=TO\n";
                return 2;
            }
            krc::frontend::RecordedPathMap map{std::string(operand.substr(0, separator)),
                                               std::string(operand.substr(separator + 1))};
            if (map.to.find('=') != std::string::npos) {
                std::cerr << "krld: --root-map token '" << map.to
                          << "' must not contain '='\n";
                return 2;
            }
            std::string map_error;
            if (!krc::frontend::validate_recorded_path_map(map, map_error)) {
                std::cerr << "krld: " << map_error << '\n';
                return 2;
            }
            root_maps.push_back(std::move(map));
            continue;
        }
        if (argument.starts_with("--target=")) {
            const auto name =
                argument.substr(std::string_view("--target=").size());
            const auto parsed = krc::target::parse_target(name);
            if (!parsed) {
                std::cerr << "krld: unknown target '" << name << "'\n";
                return 2;
            }
            options_target = *parsed;
            continue;
        }
        if (argument.starts_with("--entry=")) {
            entry = std::string(argument.substr(std::string_view("--entry=").size()));
            if (entry.empty()) {
                std::cerr << "krld: --entry requires a name (omit it for _start)\n";
                return 2;
            }
            continue;
        }
        if (argument.starts_with("--map=")) {
            map_path = std::string(argument.substr(std::string_view("--map=").size()));
            continue;
        }
        if (argument.starts_with("--layout=")) {
            layout_path = std::string(argument.substr(std::string_view("--layout=").size()));
            continue;
        }
        if (argument == "--map") {
            if (index + 1 >= argc) {
                std::cerr << "krld: --map requires a file\n";
                return 2;
            }
            map_path = argv[++index];
            continue;
        }
        if (argument.starts_with("--sym=")) {
            sym_path = std::string(argument.substr(std::string_view("--sym=").size()));
            continue;
        }
        if (argument == "--sym") {
            if (index + 1 >= argc) {
                std::cerr << "krld: --sym requires a file\n";
                return 2;
            }
            sym_path = argv[++index];
            continue;
        }
        if (argument == "--flat") {
            flat = true;
            continue;
        }
        if (argument == "--print-size") {
            print_size = true;
            continue;
        }
        if (argument == "--whole-archive") {
            // Archives are expanded eagerly, so every input archive is already
            // linked whole. Accept the flag so a link line written for a lazy
            // linker works unchanged; it adds nothing.
            continue;
        }
        if (argument == "--gc-sections") {
            gc_sections = true;
            continue;
        }
        if (argument.starts_with("--base=")) {
            if (!toolcli::parse_address(argument.substr(std::string_view("--base=").size()),
                                        base)) {
                std::cerr << "krld: invalid --base value\n";
                return 2;
            }
            if (base == 0) {
                std::cerr << "krld: --base 0 is not supported; omit --base for "
                             "the target default\n";
                return 2;
            }
            base_set = true;
            continue;
        }
        if (!argument.empty() && argument.front() == '-') {
            std::cerr << "krld: unknown option '" << argument << "'\n";
            return 2;
        }
        inputs.emplace_back(argument);
    }

    if (inputs.empty() || output.empty()) {
        print_usage(std::cerr);
        return 2;
    }

    toolchain::Options options;
    options.target = toolchain::Target::Kr32;
    if (options_target) {
        switch (*options_target) {
        case krc::target::TargetId::Kr32: options.target = toolchain::Target::Kr32; break;
        case krc::target::TargetId::Kr64: options.target = toolchain::Target::Kr64; break;
        case krc::target::TargetId::Kr216: options.target = toolchain::Target::Kr216; break;
        case krc::target::TargetId::Kr232: options.target = toolchain::Target::Kr232; break;
        }
    }
    options.base = base_set ? base : 0;
    options.entry = entry;
    options.gc_sections = gc_sections;
    options.source_root = source_root;
    options.root_maps = std::move(root_maps);
    options.symbol_sidecar = !sym_path.empty();

    std::vector<toolchain::Object> objects;
    for (const auto& path : inputs) {
        std::vector<std::uint8_t> bytes;
        if (!read_binary_file(path, bytes)) {
            return 1;
        }
        if (krc::linker::is_archive(bytes)) {
            std::vector<krc::linker::ArchiveMember> members;
            std::string error;
            if (!krc::linker::read_archive(bytes, members, error)) {
                std::cerr << "krld: " << path << ": " << error << '\n';
                return 1;
            }
            for (const auto& member : members) {
                objects.push_back(toolchain::Object{
                    path + "(" + member.name + ")",
                    std::vector<std::uint8_t>(member.data.begin(), member.data.end())});
            }
            continue;
        }
        // The content decides, not the suffix: an explicit path names a file, and
        // an object that happens to be called program.s must still link.
        if (!krc::linker::is_object(bytes)) {
            const std::string text(bytes.begin(), bytes.end());
            const auto assembled = toolchain::assemble(text, options);
            if (!assembled.ok) {
                std::cerr << "krld: " << path << ": " << assembled.error << '\n';
                return 1;
            }
            objects.push_back(toolchain::Object{path, assembled.object});
            continue;
        }
        objects.push_back(toolchain::Object{path, std::move(bytes)});
    }

    if (!layout_path.empty()) {
        std::string layout_error;
        if (!toolcli::read_layout_file(layout_path, options.section_addresses,
                                       layout_error)) {
            std::cerr << "krld: " << layout_error << '\n';
            return 1;
        }
    }

    const auto linked = toolchain::link(objects, options);
    if (!linked.ok) {
        std::cerr << "krld: " << linked.error << '\n';
        return 1;
    }

    if (print_size) {
        toolcli::print_section_sizes(std::cout, linked.sections);
    }
    // Refuse an unsupported sidecar request before creating the image or map, so
    // a failed --sym run leaves no output behind (H-07). The link facade already
    // refuses this case; the guard also protects a model that reaches here with
    // an empty sidecar for any other reason.
    if (!sym_path.empty() && linked.sidecar.empty()) {
        std::cerr << "krld: --sym is defined for kr32 images; this target wrote none\n";
        return 1;
    }
    const auto bytes = flat ? krc::toolchain::flatten(linked) : linked.image;
    if (!map_path.empty()) {
        std::ofstream map(map_path);
        if (!map) {
            std::cerr << "krld: cannot write map '" << map_path << "'\n";
            return 1;
        }
        map << krc::toolchain::map_text(linked);
        if (!map) {
            std::cerr << "krld: failed to write '" << map_path << "'\n";
            return 1;
        }
    }

    std::ofstream file(output, std::ios::binary);
    if (!file) {
        std::cerr << "krld: cannot open output '" << output << "'\n";
        return 1;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        std::cerr << "krld: failed to write '" << output << "'\n";
        return 1;
    }
    if (!sym_path.empty()) {
        std::ofstream sidecar(sym_path, std::ios::binary);
        if (!sidecar) {
            std::cerr << "krld: cannot write sidecar '" << sym_path << "'\n";
            return 1;
        }
        sidecar.write(reinterpret_cast<const char*>(linked.sidecar.data()),
                      static_cast<std::streamsize>(linked.sidecar.size()));
        if (!sidecar) {
            std::cerr << "krld: failed to write '" << sym_path << "'\n";
            return 1;
        }
    }
    std::cout << "krld: linked " << objects.size() << " object(s) to " << output
              << " (entry " << linked.entry << ")\n";
    return 0;
}
