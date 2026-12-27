#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "krc/debug/kdbg.h"
#include "krc/image/k232.h"
#include "krc/listing.h"
#include "krc/target/target.h"
#include "krc/toolchain.h"
#include "krc/version.h"
#include "linker/archive.h"

#include "../tool_cli.h"

#ifndef KRC_SYSROOT_DIR
#define KRC_SYSROOT_DIR "sysroot"
#endif

namespace frontend = krc::frontend;
namespace toolchain = krc::toolchain;
namespace toolcli = krc::toolcli;

namespace {

void print_usage(std::ostream& out) {
    out << "krc " << krc::kVersionString << " - KRCompiler driver\n"
        << "\n"
        << "Usage: krc [options] files...\n"
        << "       krc image [options] objects... -o image\n"
        << "\n"
        << "Options:\n"
        << "  --version              Print the compiler version\n"
        << "  --help, -h             Print this help\n"
        << "  --list-targets         List target profiles\n"
        << "  --target=NAME          Select kr32, kr216, kr232, or kr64\n"
        << "  -std=c11               Compile as C11 (the default)\n"
        << "  -std=c++17             Compile as C++ (also c++11, c++14)\n"
        << "  -fno-exceptions        Reject throw, try, and catch; no exception metadata\n"
        << "  -fno-rtti              Reject typeid and dynamic_cast; no RTTI metadata\n"
        << "  -fsyntax-only          Preprocess, parse, and check only\n"
        << "  -E                     Preprocess only, to stdout\n"
        << "  --dump-ast             Print the parsed AST\n"
        << "  --dump-ir              Lower to typed SSA IR and print it\n"
        << "  --dump-stats           Print IR instruction and block counts per function\n"
        << "  -O0                    Straightforward lowering\n"
        << "  -O1, -O                Enable the first optimiser pipeline\n"
        << "  -O2                    Second fixed point (the default)\n"
        << "  -Os                    Size-oriented optimisation\n"
        << "  --dump-symbols FILE    Dump KDBG symbols from a target image\n"
        << "  --json                 Use JSON with --dump-symbols\n"
        << "  -S                     Emit assembly (FILE.<target>.s, or -o FILE)\n"
        << "  -c                     Emit an object (.kro)\n"
        << "  --far-calls            KR232: emit wide calls for a large runtime\n"
        << "  -l [FILE]              Write a listing (default: output or source + .lst)\n"
        << "  --listing=FILE         Name the listing file\n"
        << "  -o FILE                Output path\n"
        << "  -I DIR, -IDIR          Add an include search directory\n"
        << "  -D NAME[=VALUE]        Define a preprocessor macro (also -DNAME[=VALUE])\n"
        << "  --sysroot DIR          Use DIR as the target sysroot\n"
        << "  --source-root DIR      Record debug source paths relative to an absolute DIR\n"
        << "  --root-map FROM=TO     Record debug paths under absolute FROM as TO/...\n"
        << "                         (repeatable; the first match wins)\n"
        << "  --record-absolute-paths  Record absolute debug paths no option covers\n"
        << "                         instead of refusing them (compile stage only)\n"
        << "\n"
        << "Targets:\n"
        << "  kr32                   ILP32; C and C++\n"
        << "  kr216                  IP16 with 32-bit long; C and C++\n"
        << "  kr232                  ILP32 without a 64-bit integer; C and C++\n"
        << "  kr64                   LP64 profile only; no code generation\n"
        << "\n"
        << "Exit status: 0 success; 1 processing or I/O failure;\n"
        << "             2 command-line usage error.\n"
        << "\n"
        << "Run 'krc image --help' for the link options.\n";
}

int fail(std::string_view message) {
    std::cerr << "krc: error: " << message << '\n';
    return 2;
}

// The command line was valid, but processing the inputs or writing the output
// failed. The Q5 convention separates these from usage errors (2).
int fail_processing(std::string_view message) {
    std::cerr << "krc: error: " << message << '\n';
    return 1;
}

void add_include_directory(std::vector<std::string>& paths,
                           const std::filesystem::path& path) {
    std::error_code error;
    if (std::filesystem::exists(path, error) && !error) {
        paths.push_back(path.string());
    }
}

bool read_text_file(const std::string& path, std::string& text, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "unable to open '" + path + "'";
        return false;
    }
    text.assign((std::istreambuf_iterator<char>(file)),
                std::istreambuf_iterator<char>());
    if (file.bad()) {
        error = "unable to read '" + path + "'";
        return false;
    }
    return true;
}

bool read_binary_file(const std::string& path, std::vector<std::uint8_t>& bytes,
                      std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open '" + path + "'";
        return false;
    }
    bytes.assign((std::istreambuf_iterator<char>(file)),
                 std::istreambuf_iterator<char>());
    if (file.bad()) {
        error = "cannot read '" + path + "'";
        return false;
    }
    return true;
}

bool write_text_file(const std::filesystem::path& path, std::string_view text,
                     std::string& error) {
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open '" + path.string() + "'";
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) {
        error = "failed to write '" + path.string() + "'";
        return false;
    }
    return true;
}

bool write_binary_file(const std::filesystem::path& path,
                       const std::vector<std::uint8_t>& bytes, std::string& error) {
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open '" + path.string() + "'";
        return false;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        error = "failed to write '" + path.string() + "'";
        return false;
    }
    return true;
}

toolchain::Target to_target(krc::target::TargetId id) {
    switch (id) {
    case krc::target::TargetId::Kr64:
        return toolchain::Target::Kr64;
    case krc::target::TargetId::Kr216:
        return toolchain::Target::Kr216;
    case krc::target::TargetId::Kr232:
        return toolchain::Target::Kr232;
    case krc::target::TargetId::Kr32:
        break;
    }
    return toolchain::Target::Kr32;
}

// The container and KDBG target ids are 1, 3, 4 and 5 for the surviving
// targets: removing kr16 leaves a hole at 2 rather than renumbering formats.
std::uint32_t image_target_id(krc::target::TargetId id) {
    switch (id) {
    case krc::target::TargetId::Kr32:
        return 1;
    case krc::target::TargetId::Kr64:
        return 3;
    case krc::target::TargetId::Kr216:
        return 4;
    case krc::target::TargetId::Kr232:
        return 5;
    }
    return 0;
}

toolchain::Diagnostic error_diagnostic(std::string message) {
    toolchain::Diagnostic diagnostic;
    diagnostic.severity = krc::frontend::Severity::Error;
    diagnostic.message = std::move(message);
    return diagnostic;
}

// Parses the `FROM=TO` operand of `--root-map` (ADR 0020). The split is at the
// last '=' so a directory name containing '=' stays part of FROM; the token TO
// is a portable prefix, so it may not contain one. The map is validated by the
// caller through the shared rule so the driver and the facade refuse the same
// values.
bool parse_root_map(std::string_view operand, krc::frontend::RecordedPathMap& map,
                    std::string& error) {
    const auto separator = operand.rfind('=');
    if (separator == std::string_view::npos || separator == 0 ||
        separator + 1 >= operand.size()) {
        error = "--root-map requires FROM=TO";
        return false;
    }
    map.from = std::string(operand.substr(0, separator));
    map.to = std::string(operand.substr(separator + 1));
    if (map.to.find('=') != std::string::npos) {
        error = "--root-map token '" + map.to + "' must not contain '='";
        return false;
    }
    return true;
}

// Validates and appends one `--root-map` value to `maps`, returning false with
// `error` filled when the operand or the resulting map is not portable.
bool add_root_map(std::string_view operand,
                  std::vector<krc::frontend::RecordedPathMap>& maps,
                  std::string& error) {
    krc::frontend::RecordedPathMap map;
    if (!parse_root_map(operand, map, error)) {
        return false;
    }
    if (!krc::frontend::validate_recorded_path_map(map, error)) {
        return false;
    }
    maps.push_back(std::move(map));
    return true;
}

// Validates one `-D` operand and appends it to `defines`. The name before the
// optional '=' must be a C identifier, and a present value must not be empty:
// the preprocessor applies the value as one token, so an empty replacement has
// no token to apply. A bad operand is a usage error, which is what makes it
// refuse before it reads a source file.
bool add_define(std::string_view operand, std::vector<std::string>& defines,
                std::string& error) {
    const auto identifier_start = [](char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= 'A' && character <= 'Z') || character == '_';
    };
    const auto equals = operand.find('=');
    const std::string_view name =
        equals == std::string_view::npos ? operand : operand.substr(0, equals);
    const bool valid_name =
        !name.empty() && identifier_start(name.front()) &&
        std::all_of(name.begin() + 1, name.end(), [&](char character) {
            return identifier_start(character) ||
                   (character >= '0' && character <= '9');
        });
    if (!valid_name) {
        error = "invalid define '" + std::string(operand) +
                "': NAME must be an identifier";
        return false;
    }
    if (equals != std::string_view::npos && equals + 1 == operand.size()) {
        error = "invalid define '" + std::string(operand) +
                "': VALUE must not be empty";
        return false;
    }
    defines.emplace_back(operand);
    return true;
}

}  // namespace

namespace {

// `krc image` builds one image from objects, assembly sources and archives: the
// command the guest-artefact pipeline calls. It shares the linker, the flat
// writer, the archive reader and the map renderer with `krld`, so the two cannot
// disagree about what an image is; only the command line differs.
int run_image(int argc, char** argv) {
    std::string target_name = "kr32";
    std::string entry = "_start";
    std::string output_path;
    std::string map_path;
    std::string source_root;
    std::vector<krc::frontend::RecordedPathMap> root_maps;
    std::string sym_path;
    std::string listing_path;
    std::string layout_path;
    bool want_listing = false;
    bool print_size = false;
    std::vector<std::string> inputs;
    bool flat = false;
    bool gc_sections = false;
    std::uint64_t base = 0;
    bool base_set = false;

    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--help" || argument == "-h") {
            std::cout << "usage: krc image [options] objects... -o image\n"
                         "  --target=NAME      kr32, kr216, kr232, or kr64 (default kr32)\n"
                         "  --base=ADDR        Image base (default: the target's load address)\n"
                         "  --entry=NAME       Entry symbol (default _start)\n"
                         "  --flat             Write the raw image instead of a container\n"
                         "  --source-root=DIR  Rewrite absolute debug source paths under DIR\n"
                         "  --root-map=FROM=TO Rewrite debug paths under absolute FROM as TO/...\n"
                         "                     (repeatable; the first match wins)\n"
                         "  --map=FILE         Write the deterministic image map\n"
                         "  --sym=FILE         Write the kr32 symbol sidecar\n"
                         "  --layout=FILE      Place sections using NAME ADDRESS lines\n"
                         "  --print-size       Print section addresses, sizes, and alignment\n"
                         "  -l [FILE]          Write a listing (default <output>.lst)\n"
                         "  --listing=FILE     Name the listing file\n"
                         "  --whole-archive    Link every archive member; archives are always\n"
                         "                     linked whole, so the flag is accepted for\n"
                         "                     compatibility and has no extra effect\n"
                         "  --gc-sections      Drop sections the entry cannot reach\n"
                         "  -o FILE            Output image\n"
                         "  --help, -h         Print this help\n"
                         "\n"
                         "Inputs may be KRO objects, .s assembly, or ar archives.\n"
                         "Exit status: 0 success; 1 processing or I/O failure;\n"
                         "             2 command-line usage error.\n";
            return 0;
        }
        if (argument == "-l") {
            want_listing = true;
            if (index + 1 < argc) {
                const std::string_view next = argv[index + 1];
                if (next.size() > 4 && next.substr(next.size() - 4) == ".lst") {
                    listing_path = std::string(next);
                    ++index;
                }
            }
            continue;
        }
        if (argument.starts_with("--listing=")) {
            want_listing = true;
            listing_path = std::string(argument.substr(std::string_view("--listing=").size()));
            continue;
        }
        if (argument == "-o") {
            if (index + 1 >= argc) {
                std::cerr << "krc image: -o requires a file\n";
                return 2;
            }
            output_path = argv[++index];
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
        if (argument.starts_with("--source-root=")) {
            source_root = std::string(argument.substr(std::string_view("--source-root=").size()));
            continue;
        }
        if (argument.starts_with("--root-map=")) {
            std::string error;
            if (!add_root_map(argument.substr(std::string_view("--root-map=").size()),
                              root_maps, error)) {
                std::cerr << "krc image: " << error << '\n';
                return 2;
            }
            continue;
        }
        if (argument.starts_with("--target=")) {
            target_name = std::string(argument.substr(std::string_view("--target=").size()));
            continue;
        }
        if (argument.starts_with("--entry=")) {
            entry = std::string(argument.substr(std::string_view("--entry=").size()));
            if (entry.empty()) {
                std::cerr << "krc image: --entry requires a name (omit it for _start)\n";
                return 2;
            }
            continue;
        }
        if (argument == "--map") {
            if (index + 1 >= argc) {
                std::cerr << "krc image: --map requires a file\n";
                return 2;
            }
            map_path = argv[++index];
            continue;
        }
        if (argument.starts_with("--map=")) {
            map_path = std::string(argument.substr(std::string_view("--map=").size()));
            continue;
        }
        if (argument == "--sym") {
            if (index + 1 >= argc) {
                std::cerr << "krc image: --sym requires a file\n";
                return 2;
            }
            sym_path = argv[++index];
            continue;
        }
        if (argument.starts_with("--sym=")) {
            sym_path = std::string(argument.substr(std::string_view("--sym=").size()));
            continue;
        }
        if (argument.starts_with("--layout=")) {
            layout_path = std::string(argument.substr(std::string_view("--layout=").size()));
            continue;
        }
        if (argument.starts_with("--base=")) {
            if (!toolcli::parse_address(
                    argument.substr(std::string_view("--base=").size()), base)) {
                std::cerr << "krc image: invalid --base value\n";
                return 2;
            }
            if (base == 0) {
                std::cerr << "krc image: --base 0 is not supported; omit --base for "
                             "the target default\n";
                return 2;
            }
            base_set = true;
            continue;
        }
        if (argument.starts_with("--")) {
            std::cerr << "krc image: unknown option '" << argument << "'\n";
            return 2;
        }
        inputs.emplace_back(argument);
    }

    if (inputs.empty() || output_path.empty()) {
        std::cerr << "krc image: inputs and -o are required\n";
        return 2;
    }
    const auto parsed = krc::target::parse_target(target_name);
    if (!parsed) {
        std::cerr << "krc image: unknown target '" << target_name << "'\n";
        return 2;
    }

    // G4: the writer suggests the convention. A -o with no suffix gets the
    // target's image extension -- or .flat for raw output -- and a suffix that
    // names a different target is refused, naming both, because it contradicts
    // --target rather than merely being unusual.
    {
        const std::filesystem::path requested(output_path);
        const std::string suffix = requested.extension().string();
        const std::string wanted =
            flat ? std::string(".flat")
                 : std::string(krc::target::image_extension(*parsed));
        if (suffix.empty()) {
            output_path =
                (requested.parent_path() / (requested.filename().string() + wanted)).string();
        } else if (const auto claimed = krc::target::target_for_extension(suffix);
                   claimed.has_value() && *claimed != *parsed) {
            std::cerr << "krc image: '" << output_path << "' says "
                      << krc::target::get_target(*claimed).name << " but --target is "
                      << krc::target::get_target(*parsed).name << '\n';
            return 2;
        }
    }
    toolchain::Options options;
    options.target = to_target(*parsed);
    options.entry = entry;
    options.base = base_set ? base : 0;
    options.gc_sections = gc_sections;
    options.symbol_sidecar = !sym_path.empty();
    options.root_maps = std::move(root_maps);
    options.source_root = source_root;
    if (!layout_path.empty()) {
        std::string layout_error;
        if (!toolcli::read_layout_file(layout_path, options.section_addresses,
                                       layout_error)) {
            std::cerr << "krc image: " << layout_error << '\n';
            return 1;
        }
    }

    std::vector<toolchain::Object> objects;
    std::vector<std::vector<toolchain::ListingRow>> per_object_listing;
    for (const auto& path : inputs) {
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            std::cerr << "krc image: cannot read '" << path << "'\n";
            return 1;
        }
        std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input),
                                        std::istreambuf_iterator<char>()};
        // Archives are expanded eagerly, exactly as `krld` reads them; with
        // --gc-sections the linker then drops members and sections the entry
        // cannot reach. Content decides, not the suffix.
        if (krc::linker::is_archive(bytes)) {
            std::vector<krc::linker::ArchiveMember> members;
            std::string archive_error;
            if (!krc::linker::read_archive(bytes, members, archive_error)) {
                std::cerr << "krc image: " << path << ": " << archive_error << '\n';
                return 1;
            }
            for (const krc::linker::ArchiveMember& member : members) {
                objects.push_back(toolchain::Object{
                    path + "(" + member.name + ")",
                    std::vector<std::uint8_t>(member.data.begin(), member.data.end())});
                per_object_listing.push_back({});
            }
            continue;
        }
        // The content decides, not the suffix (G7): an explicit path names a
        // file, and an object called program.s must still link.
        if (!toolchain::is_relocatable_object(bytes)) {
            const std::string text(bytes.begin(), bytes.end());
            const auto assembled = toolchain::assemble(text, options);
            if (!assembled.ok) {
                std::cerr << "krc image: " << path << ": " << assembled.error << '\n';
                return 1;
            }
            objects.push_back(toolchain::Object{path, assembled.object});
            per_object_listing.push_back(std::move(assembled.listing));
            continue;
        }
        objects.push_back(toolchain::Object{path, std::move(bytes)});
        // An object file carries bytes, not statement rows, so an input that was
        // already assembled contributes no statements to the listing.
        per_object_listing.push_back({});
    }

    const auto linked = want_listing
                            ? toolchain::link_with_listing(objects, per_object_listing, options)
                            : toolchain::link(objects, options);
    if (!linked.ok) {
        std::cerr << "krc image: " << linked.error << '\n';
        return 1;
    }

    if (print_size) {
        toolcli::print_section_sizes(std::cout, linked.sections);
    }
    // `--sym` is a kr32 sidecar. Check the request before creating the image, map
    // or listing, so a failed run does not leave a partial set of outputs (H-07).
    if (!sym_path.empty() && linked.sidecar.empty()) {
        std::cerr << "krc image: --sym is defined for kr32 images; this target wrote none\n";
        return 1;
    }
    const auto bytes = flat ? toolchain::flatten(linked) : linked.image;
    std::ofstream image(output_path, std::ios::binary);
    if (!image) {
        std::cerr << "krc image: cannot write '" << output_path << "'\n";
        return 1;
    }
    image.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    if (!image) {
        std::cerr << "krc image: failed to write '" << output_path << "'\n";
        return 1;
    }
    if (!map_path.empty()) {
        std::ofstream map(map_path);
        map << toolchain::map_text(linked);
        if (!map) {
            std::cerr << "krc image: cannot write map '" << map_path << "'\n";
            return 1;
        }
    }
    if (!sym_path.empty()) {
        std::ofstream sidecar(sym_path, std::ios::binary);
        sidecar.write(reinterpret_cast<const char*>(linked.sidecar.data()),
                      static_cast<std::streamsize>(linked.sidecar.size()));
        if (!sidecar) {
            std::cerr << "krc image: cannot write sidecar '" << sym_path << "'\n";
            return 1;
        }
    }
    if (want_listing) {
        // H2/H3: the linked listing is the composed document -- header, section
        // table, statements with final addresses, symbol table -- and its name is
        // the output name plus .lst unless -l named a file.
        krc::listing::Document document;
        document.title = output_path;
        document.target = std::string(krc::target::get_target(*parsed).name);
        document.linked = true;
        // The rows are already at their final addresses, so the base is stated,
        // not added.
        document.base = 0;
        document.image_base = linked.base;
        document.word_bytes = (*parsed == krc::target::TargetId::Kr216) ? 2 : 4;
        const std::string path =
            listing_path.empty() ? output_path + ".lst" : listing_path;
        std::ofstream listing_out(path);
        listing_out << krc::listing::render(linked.listing, linked.symbols,
                                           linked.sections, document);
        if (!listing_out) {
            std::cerr << "krc image: cannot write listing '" << path << "'\n";
            return 1;
        }
    }
    std::cout << "krc image: linked " << objects.size() << " object(s) to " << output_path
              << " (entry " << linked.entry << ")\n";
    return 0;
}

// The sysroot the compiler uses when no --sysroot is given. Prefer the layout
// beside the executable (an installed release carries its sysroot there) and
// fall back to the build tree's staged path only when no installed one exists;
// checking the baked path first made an installed release use a stale build
// tree whenever the build directory was still present.
std::string default_sysroot(std::string_view argv0) {
    std::error_code error;
    const std::filesystem::path compiled(KRC_SYSROOT_DIR);
    const std::filesystem::path executable = std::filesystem::absolute(argv0, error);
    if (!error) {
        const std::filesystem::path directory = executable.parent_path();
        for (const std::filesystem::path& candidate :
             {directory / ".." / "share" / "krc" / "sysroot",
              directory / ".." / "sysroot", directory / "sysroot"}) {
            if (std::filesystem::exists(candidate / "include", error)) {
                return candidate.lexically_normal().string();
            }
        }
    }
    return compiled.string();
}

} // namespace
int main(int argc, char** argv) {
    if (argc >= 2 && std::string_view(argv[1]) == "image") {
        return run_image(argc - 1, argv + 1);
    }
    std::string target_name = "kr32";
    std::vector<std::string> inputs;
    std::vector<std::string> include_paths;
    std::vector<std::string> defines;
    bool syntax_only = false;
    bool preprocess_only = false;
    bool dump_ast = false;
    bool dump_ir = false;
    bool dump_stats = false;
    int optimization = 2;
    bool emit_assembly = false;
    bool want_listing = false;
    std::string listing_path;
    bool emit_object = false;
    bool far_calls = false;
    bool dump_symbols = false;
    bool json_output = false;
    bool cxx_mode = false;
    // Exception handling is on unless `-fno-exceptions` is given, which makes
    // the front end reject `throw`, `try`, and `catch`.
    bool exceptions = true;
    // Run-time type information is on unless `-fno-rtti` is given, which makes
    // the front end reject `typeid` and `dynamic_cast`.
    bool rtti = true;
    std::string output_path;
    std::string sysroot_path = default_sysroot(argc > 0 ? argv[0] : "");
    std::string source_root;
    std::vector<frontend::RecordedPathMap> root_maps;
    bool record_absolute_paths = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];

        if (argument == "--version") {
            std::cout << "krc " << krc::kVersionString << '\n'
                  << "build " << krc::kBuildType << ", revision " << krc::kBuildRevision
                  << ", " << krc::kBuildCompiler << '\n';
            return 0;
        }
        if (argument == "--help" || argument == "-h") {
            print_usage(std::cout);
            return 0;
        }
        if (argument == "--list-targets") {
            for (const auto& profile : krc::target::target_profiles()) {
                std::cout << profile.name << "  " << krc::target::to_string(profile.family)
                          << "  pointer=" << profile.pointer_bits
                          << "  data=" << krc::target::to_string(profile.data_model)
                          << "  backend=" << (profile.backend_available ? "yes" : "no") << '\n';
            }
            return 0;
        }
        if (argument.starts_with("--target=")) {
            const auto value = argument.substr(std::string_view("--target=").size());
            if (value.empty()) {
                return fail("--target requires a value");
            }
            target_name = std::string(value);
            continue;
        }
        if (argument == "--target") {
            if (i + 1 >= argc) {
                return fail("--target requires a value");
            }
            target_name = argv[++i];
            continue;
        }
        if (argument.starts_with("-std=")) {
            const auto value = argument.substr(std::string_view("-std=").size());
            if (value == "c++11" || value == "c++14" || value == "c++17") {
                cxx_mode = true;
                continue;
            }
            if (value != "c11") {
                return fail("only -std=c11 and the C++ subset are supported");
            }
            continue;
        }
        if (argument == "-fno-exceptions") {
            exceptions = false;
            continue;
        }
        if (argument == "-fno-rtti") {
            rtti = false;
            continue;
        }
        if (argument == "-fsyntax-only") {
            syntax_only = true;
            continue;
        }
        if (argument == "-E") {
            preprocess_only = true;
            continue;
        }
        if (argument == "--dump-ast") {
            dump_ast = true;
            continue;
        }
        if (argument == "--dump-ir") {
            dump_ir = true;
            continue;
        }
        if (argument == "--dump-stats") {
            dump_stats = true;
            continue;
        }
        // `-O0` is straightforward lowering; `-O1` adds the optimiser passes
        // plan.md §8.8 lists and `-O2` runs the text pipeline to a second fixed
        // point, which is the default. The level is not inferred from anywhere
        // else, so a build without the flag is `-O2` and stays byte-identical to
        // one that names it.
        if (argument == "-O0") {
            optimization = 0;
            continue;
        }
        if (argument == "-O1" || argument == "-O") {
            optimization = 1;
            continue;
        }
        if (argument == "-O2") {
            optimization = 2;
            continue;
        }
        if (argument == "-Os") {
            optimization = 3;
            continue;
        }
        if (argument == "--dump-symbols") {
            dump_symbols = true;
            continue;
        }
        if (argument == "--json") {
            json_output = true;
            continue;
        }
        if (argument == "-S") {
            emit_assembly = true;
            continue;
        }
        if (argument == "-l") {
            want_listing = true;
            // H3: -l takes an optional file name, recognised by its .lst suffix.
            // A following argument that is not a listing name is a source path and
            // must stay one, so the suffix decides rather than the position.
            if (i + 1 < argc) {
                const std::string_view next = argv[i + 1];
                if (next.size() > 4 && next.substr(next.size() - 4) == ".lst") {
                    listing_path = std::string(next);
                    ++i;
                }
            }
            continue;
        }
        if (argument.starts_with("--listing=")) {
            want_listing = true;
            listing_path = std::string(argument.substr(std::string_view("--listing=").size()));
            continue;
        }
        if (argument == "-I") {
            if (i + 1 >= argc) {
                return fail("-I requires a directory");
            }
            include_paths.emplace_back(argv[++i]);
            continue;
        }
        if (argument.starts_with("-I") && argument.size() > 2) {
            include_paths.emplace_back(std::string(argument.substr(2)));
            continue;
        }
        // Preprocessor definitions, in the attached and separated spellings the
        // toolchain's callers use: `-DNAME[=VALUE]` and `-D NAME[=VALUE]`. The
        // operand is validated here so a malformed definition is a usage error
        // before any source is read, not a macro nothing can reference.
        if (argument == "-D") {
            if (i + 1 >= argc) {
                return fail("-D requires a definition");
            }
            std::string error;
            if (!add_define(argv[++i], defines, error)) {
                return fail(error);
            }
            continue;
        }
        if (argument.starts_with("-D") && argument.size() > 2) {
            std::string error;
            if (!add_define(argument.substr(2), defines, error)) {
                return fail(error);
            }
            continue;
        }
        if (argument == "--sysroot") {
            if (i + 1 >= argc) {
                return fail("--sysroot requires a directory");
            }
            sysroot_path = argv[++i];
            continue;
        }
        if (argument.starts_with("--sysroot=") && argument.size() > 10) {
            sysroot_path = std::string(argument.substr(10));
            continue;
        }
        // The compile-time half of ADR 0020's source-path policy: the debug data
        // this invocation produces records paths relative to DIR. The link stage
        // accepts the same option, and passing it here only is what makes an
        // object independent of the absolute root it was built from.
        if (argument == "--source-root") {
            if (i + 1 >= argc) {
                return fail("--source-root requires an absolute directory");
            }
            source_root = argv[++i];
            continue;
        }
        if (argument.starts_with("--source-root=")) {
            source_root =
                std::string(argument.substr(std::string_view("--source-root=").size()));
            if (source_root.empty()) {
                return fail("--source-root requires an absolute directory");
            }
            continue;
        }
        // The sysroot/header half of ADR 0020's path policy: an external root is
        // recorded as a stable token instead of its host path. Repeatable; the
        // first matching entry wins, so a nested root is passed before an
        // enclosing one.
        if (argument == "--root-map") {
            if (i + 2 >= argc) {
                return fail("--root-map requires FROM and TO");
            }
            std::string error;
            if (!add_root_map(std::string(argv[i + 1]) + "=" + argv[i + 2], root_maps,
                              error)) {
                return fail(error);
            }
            i += 2;
            continue;
        }
        if (argument.starts_with("--root-map=")) {
            std::string error;
            if (!add_root_map(argument.substr(std::string_view("--root-map=").size()),
                              root_maps, error)) {
                return fail(error);
            }
            continue;
        }
        // The opt-out from the fail-closed recorded-path policy (ADR 0020's third
        // amendment). It permits the historical recording, not a different
        // rewrite; it only matters when `--source-root` or `--root-map` is given.
        if (argument == "--record-absolute-paths") {
            record_absolute_paths = true;
            continue;
        }
        if (argument == "-c") {
            emit_object = true;
            continue;
        }
        if (argument == "--far-calls") {
            far_calls = true;
            continue;
        }
        if (argument == "-o") {
            if (i + 1 >= argc) {
                return fail("-o requires a file");
            }
            output_path = argv[++i];
            continue;
        }
        if (!argument.empty() && argument.front() == '-') {
            return fail("unknown option '" + std::string(argument) + "'");
        }
        inputs.emplace_back(argument);
    }

    const auto target_id = krc::target::parse_target(target_name);
    if (!target_id) {
        return fail("unknown target '" + target_name +
                    "' (expected kr32, kr216, kr232, or kr64)");
    }
    const auto& profile = krc::target::get_target(*target_id);

    // The compile-time source-path policy (ADR 0020). A root that is not absolute
    // cannot name the prefix of an absolute recorded path, and an input outside
    // every mapped root would keep its absolute form, so both are refused here
    // rather than leaving an object that still depends on where it was built. A
    // relative input is already portable and is copied unchanged.
    if (!source_root.empty()) {
        if (dump_symbols) {
            return fail("--source-root applies to compilation and linking, not "
                        "--dump-symbols");
        }
        if (!std::filesystem::path(source_root).is_absolute()) {
            return fail("--source-root '" + source_root + "' must be an absolute path");
        }
    }
    if (!root_maps.empty() && dump_symbols) {
        return fail("--root-map applies to compilation and linking, not --dump-symbols");
    }
    if (record_absolute_paths && dump_symbols) {
        return fail("--record-absolute-paths applies to compilation, not --dump-symbols");
    }
    // A build that passes no recorded-path option records exactly what it was
    // given, as before; only a build that asked for portability is checked. The
    // opt-out restores the historical behaviour for every input, which is why it
    // also skips this early check: the compile stage then permits the same path.
    if (!record_absolute_paths && (!source_root.empty() || !root_maps.empty())) {
        for (const auto& input : inputs) {
            if (!std::filesystem::path(input).is_absolute()) {
                continue;
            }
            if (frontend::classify_recorded_path(source_root, root_maps, input) !=
                frontend::RecordedPathClass::Unmapped) {
                continue;
            }
            if (!source_root.empty()) {
                return fail("--source-root '" + source_root + "' does not contain input '" +
                            input + "'");
            }
            return fail("no --root-map contains input '" + input + "'");
        }
    }

    // `--dump-symbols` takes the image as an ordinary input, so the documented
    // `krc --dump-symbols --json IMAGE` order works as well as `--dump-symbols
    // IMAGE --json`.
    if (inputs.empty() && !dump_symbols) {
        // No operands is an incomplete invocation, not a successful no-op: the
        // Q5 convention puts usage/required-argument errors on stderr with exit 2.
        print_usage(std::cerr);
        return 2;
    }

    for (const auto& input : inputs) {
        const auto extension = std::filesystem::path(input).extension().string();
        if (extension == ".cpp" || extension == ".cc" || extension == ".cxx") {
            cxx_mode = true;
        }
    }

    if (json_output && !dump_symbols) {
        return fail("--json is only valid with --dump-symbols");
    }

    if (dump_symbols) {
        if (inputs.empty()) {
            return fail("--dump-symbols requires a file");
        }
        if (inputs.size() != 1) {
            return fail("--dump-symbols accepts exactly one image");
        }
        std::vector<std::uint8_t> bytes;
        std::string error;
        if (!read_binary_file(inputs.front(), bytes, error)) {
            return fail_processing(error);
        }
        krc::debug::KdbgImage image;
        // A `.kr232` container is not a KDBG image: its debug payload is the
        // `.kdbg` section, which is decoded directly.
        const bool is_container = bytes.size() >= 4 && bytes[0] == 'K' && bytes[1] == '2' &&
                                  bytes[2] == '3' && bytes[3] == '2';
        if (is_container) {
            std::span<const std::uint8_t> payload;
            if (!krc::image::read_k232_section(bytes, ".kdbg", payload, error)) {
                return fail_processing(error);
            }
            if (!krc::debug::decode_kdbg(payload, image, error)) {
                return fail_processing(error);
            }
        } else if (!krc::debug::decode_kdbg_image(bytes, image, error)) {
            return fail_processing(error);
        }
        // A known suffix that contradicts the payload is refused and both values
        // are named, because that is what catches a renamed or mixed-up image. An
        // unknown suffix names nothing and is accepted: program.kr32.backup is a
        // person being deliberate, not an error.
        const auto suffix = std::filesystem::path(inputs.front()).extension().string();
        if (const auto named = krc::target::target_for_extension(suffix)) {
            const auto expected = image_target_id(*named);
            if (image.target_id != expected) {
                return fail_processing(std::string("the file name says ") + suffix +
                                       " but the image carries target " +
                                       std::to_string(image.target_id) + ", so it is a " +
                                       std::string(krc::target::to_string(*named)) +
                                       " image only by name");
            }
        }
        std::cout << (json_output ? krc::debug::dump_kdbg_json(image)
                                  : krc::debug::dump_kdbg_text(image));
        return 0;
    }

    const std::filesystem::path sysroot(sysroot_path);
    add_include_directory(include_paths, sysroot / "include");
    add_include_directory(include_paths, sysroot / std::string(profile.name) / "include");

    toolchain::Options options;
    options.target = to_target(*target_id);
    options.cxx = cxx_mode;
    options.exceptions = exceptions;
    options.rtti = rtti;
    options.optimize = optimization;
    options.include_paths = include_paths;
    // The preprocessor applies these after the target's predefined macros, so a
    // `-D` value can override or extend what the profile defines.
    options.defines = defines;
    // The same option values reach the linker; it leaves the paths the compiler
    // already made relative alone, so the two stages compose.
    options.source_root = source_root;
    options.root_maps = root_maps;
    options.record_absolute_paths = record_absolute_paths;
    if (emit_assembly || emit_object) {
        options.stage = toolchain::Stage::Assembly;
    } else if (dump_ir || dump_stats) {
        options.stage = toolchain::Stage::Ir;
    } else {
        options.stage = toolchain::Stage::Syntax;
    }
    options.dump_ast = dump_ast;
    options.dump_ir = dump_ir;
    options.dump_stats = dump_stats;
    // A bare `krc --target=kr216 file.c` is a request to produce something, like
    // the other targets' default paths: assembly on stdout, or an object when -o
    // names a file. The old fall-through printed the front-end-only message after
    // the backend existed.
    if (target_id == krc::target::TargetId::Kr216 && options.stage == toolchain::Stage::Syntax &&
        !syntax_only && !preprocess_only && !dump_ast && !dump_ir && !dump_stats &&
        !want_listing) {
        options.stage = toolchain::Stage::Assembly;
        if (output_path.empty()) {
            emit_assembly = true;
        } else {
            emit_object = true;
        }
    }
    // -S and -c each write their whole output to -o, so one path cannot hold both
    // (the object would overwrite the assembly), nor can several sources share
    // one -o: every source would write the same file and the last would win with
    // no diagnostic (M-35). Check after the bare-kr216 stage upgrade above, which
    // can select an emitter without the flags.
    if ((emit_assembly || emit_object) && !output_path.empty()) {
        if (emit_assembly && emit_object) {
            return fail("-S and -c both write to -o; run them separately");
        }
        if (inputs.size() > 1) {
            return fail(
                "cannot use one -o with multiple inputs when writing assembly or an "
                "object; pass one -o per source or omit -o");
        }
    }

    std::vector<toolchain::Diagnostic> diagnostics;
    bool failed = false;

    // H2/H3: the listing is named by D5's rule -- an explicit -l wins, then the
    // output name plus .lst, then the source stem -- and rendered through the one
    // shared renderer, so every target's listing has the same shape.
    const auto write_listing = [&](const std::vector<toolchain::ListingRow>& rows,
                                   const std::vector<toolchain::SymbolInfo>& symbols,
                                   const std::vector<toolchain::SectionInfo>& sections,
                                   const std::string& title, bool linked,
                                   std::uint64_t base, const std::string& source,
                                   std::string& error) {
        krc::listing::Document document;
        document.title = title;
        document.target = std::string(profile.name);
        document.linked = linked;
        document.base = base;
        switch (*target_id) {
            case krc::target::TargetId::Kr216:
                document.word_bytes = 2;
                break;
            default:
                document.word_bytes = 4;
                break;
        }
        std::filesystem::path path;
        if (!listing_path.empty()) {
            path = listing_path;
        } else if (!output_path.empty()) {
            path = std::string(output_path) + ".lst";
        } else {
            // H3: the stem goes in the working directory, as -S already does for
            // generated assembly, so a build writes its outputs where it runs.
            path = std::filesystem::path(source).filename().replace_extension(".lst");
        }
        return write_text_file(path, krc::listing::render(rows, symbols, sections, document),
                               error);
    };

    for (const auto& input : inputs) {
        const auto input_extension = std::filesystem::path(input).extension().string();
        // `krc -l prog.s` lists an assembly file without producing an object: the
        // request is the listing, and writing a .kro nobody asked for would be a
        // side effect of asking to read.
        if (want_listing && !emit_object && !emit_assembly &&
            input_extension == ".s") {
            std::string text;
            std::string error;
            if (!read_text_file(input, text, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
                continue;
            }
            toolchain::Options assemble_options = options;
            assemble_options.far_calls = far_calls;
            assemble_options.target = to_target(*target_id);
            assemble_options.source_name = input;
            const auto assembled = toolchain::assemble(text, assemble_options);
            if (!assembled.ok) {
                diagnostics.push_back(error_diagnostic(assembled.error));
                failed = true;
                continue;
            }
            if (!write_listing(assembled.listing, {}, {}, input, false, 0, input, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
            continue;
        }
        if (emit_object && input_extension == ".s") {
            if (target_id != krc::target::TargetId::Kr216 &&
                target_id != krc::target::TargetId::Kr232) {
                diagnostics.push_back(error_diagnostic(
                    "target '" + std::string(profile.name) +
                    "' does not accept assembly input for -c"));
                failed = true;
                continue;
            }
            std::string text;
            std::string error;
            if (!read_text_file(input, text, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
                continue;
            }
            toolchain::Options assemble_options = options;
            assemble_options.far_calls = far_calls;
            assemble_options.target = to_target(*target_id);
            assemble_options.source_name = input;
            const auto assembled =
                toolchain::assemble(text, assemble_options);
            if (!assembled.ok) {
                diagnostics.push_back(error_diagnostic(assembled.error));
                failed = true;
                continue;
            }
            const auto path = output_path.empty()
                                  ? std::filesystem::path(input).replace_extension(".kro")
                                  : std::filesystem::path(output_path);
            if (!write_binary_file(path, assembled.object, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
            continue;
        }

        if (preprocess_only) {
            std::string text;
            std::string error;
            if (!read_text_file(input, text, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
                continue;
            }
            const toolchain::Source source{input, text};
            const auto preprocessed = toolchain::preprocess(source, options);
            diagnostics.insert(diagnostics.end(), preprocessed.diagnostics.begin(),
                               preprocessed.diagnostics.end());
            if (!preprocessed.ok) {
                failed = true;
                continue;
            }
            bool first = true;
            for (const auto& token : preprocessed.tokens) {
                if (!first) {
                    std::cout << ' ';
                }
                std::cout << token.text;
                first = false;
            }
            std::cout << '\n';
            continue;
        }

        std::string text;
        std::string error;
        if (!read_text_file(input, text, error)) {
            diagnostics.push_back(error_diagnostic(error));
            failed = true;
            continue;
        }
        toolchain::Options file_options = options;
        file_options.source_name = input;
        file_options.far_calls = far_calls;
        const toolchain::Source source{input, text};
        const auto compiled = toolchain::compile(source, file_options);
        diagnostics.insert(diagnostics.end(), compiled.diagnostics.begin(),
                           compiled.diagnostics.end());
        // A partial AST is dumped even when parsing reported errors, matching the
        // drift the compiler has always allowed: the dump is what shows the
        // reader where the parser stopped.
        if (dump_ast) {
            std::cout << compiled.ast_dump;
        }
        if (dump_ir) {
            std::cout << compiled.ir_dump;
        }
        if (dump_stats) {
            std::cout << compiled.stats;
        }
        if (!compiled.ok) {
            failed = true;
            continue;
        }
        if (!emit_assembly && !emit_object) {
            continue;
        }

        // G2: an object is named for the target it was assembled for --
        // prog.kr32.kro -- because one source is routinely built for several
        // targets in one directory. Images keep their single-extension names.
        const auto emit_path = [&](std::string_view extension) {
            if (!output_path.empty()) {
                return std::filesystem::path(output_path);
            }
            if (extension == ".kro") {
                const std::string target_label(
                    krc::target::get_target(*target_id).name);
                return std::filesystem::path(input).replace_extension(
                    "." + target_label + ".kro");
            }
            return std::filesystem::path(input).replace_extension(extension);
        };

        if (want_listing && !emit_object) {
            // `-S -l`: the listing comes from assembling what the compiler
            // generated, which is the only way to know the encoded bytes.
            const auto assembled =
                toolchain::assemble(compiled.assembly, compiled.debug_info, file_options);
            if (!assembled.ok) {
                diagnostics.push_back(error_diagnostic(assembled.error));
                failed = true;
                continue;
            }
            if (!write_listing(assembled.listing, {}, {}, input, false, 0, input, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
        }

        if (emit_assembly) {
            if (output_path.empty()) {
                // G8: generated assembly is a file named for its target, so
                // prog.c produces prog.kr32.s rather than a stream a caller has
                // to redirect. An explicit -o still wins.
                const std::string target_label(
                    krc::target::get_target(*target_id).name);
                const std::filesystem::path generated =
                    std::filesystem::path(std::filesystem::path(input).filename())
                        .replace_extension("." + target_label + ".s");
                if (!write_text_file(generated, compiled.assembly, error)) {
                    diagnostics.push_back(
                        error_diagnostic("cannot open assembly output '" +
                                         generated.string() + "'"));
                    failed = true;
                }
            } else if (!write_text_file(output_path, compiled.assembly, error)) {
                diagnostics.push_back(
                    error_diagnostic("cannot open assembly output '" +
                                     std::string(output_path) + "'"));
                failed = true;
            }
        }
        if (emit_object &&
            (target_id == krc::target::TargetId::Kr216 ||
             target_id == krc::target::TargetId::Kr232)) {
            const auto assembled =
                toolchain::assemble(compiled.assembly, compiled.debug_info, file_options);
            if (!assembled.ok) {
                diagnostics.push_back(error_diagnostic(assembled.error));
                failed = true;
                continue;
            }
            if (!write_binary_file(emit_path(".kro"), assembled.object, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
            if (want_listing &&
                !write_listing(assembled.listing, {}, {}, input, false, 0, input, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
            continue;
        }

        if (emit_object && target_id == krc::target::TargetId::Kr32) {
            const auto assembled =
                toolchain::assemble(compiled.assembly, compiled.debug_info, file_options);
            if (!assembled.ok) {
                diagnostics.push_back(error_diagnostic(assembled.error));
                failed = true;
                continue;
            }
            if (!write_binary_file(emit_path(".kro"), assembled.object, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
            if (want_listing &&
                !write_listing(assembled.listing, {}, {}, input, false, 0, input, error)) {
                diagnostics.push_back(error_diagnostic(error));
                failed = true;
            }
        }
    }

    if (!diagnostics.empty()) {
        std::cerr << toolchain::format_diagnostics(diagnostics);
    }
    if (failed || toolchain::has_errors(diagnostics)) {
        return 1;
    }

    // `--dump-stats` counts as a request: D-049 makes it the metric every pass is
    // judged by, so asking for the numbers is a complete invocation rather than a
    // missing output.
    if (syntax_only || preprocess_only || dump_ast || dump_ir || dump_stats ||
        emit_assembly || emit_object || want_listing) {
        return 0;
    }

    std::cerr << "krc: no output requested for the " << profile.name
              << " target; pass -S or -c to emit code, or -fsyntax-only to check only\n";
    return 2;
}
