#include <doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "asm/kr232_object.h"
#include "krc/debug/kdbg.h"
#include "krc/toolchain.h"
#include "linker/kro_object.h"

namespace {

krc::toolchain::Source source(std::string name, std::string_view text) {
    return krc::toolchain::Source{std::move(name), text};
}

// A host's own `.lst` format. The facade returns rows; this function is what a
// VM front end would write, and it exists here to show the row model is enough
// to render one.
std::string format_listing(const std::vector<krc::toolchain::ListingRow>& rows) {
    std::string output;
    for (const auto& row : rows) {
        if (row.bytes.empty()) {
            continue;
        }
        char address[9] = {};
        std::snprintf(address, sizeof(address), "%08llX",
                      static_cast<unsigned long long>(row.address));
        output += address;
        output += "  ";
        for (const auto byte : row.bytes) {
            static constexpr char digits[] = "0123456789ABCDEF";
            output.push_back(digits[byte >> 4]);
            output.push_back(digits[byte & 0x0F]);
            output.push_back(' ');
        }
        output += " ";
        output += row.text;
        output.push_back('\n');
    }
    return output;
}

class EmptyWorkingDirectory {
public:
    EmptyWorkingDirectory() {
        std::error_code error;
        path_ = std::filesystem::current_path(error) / "krc-toolchain-cwd";
        if (error) {
            message_ = error.message();
            return;
        }
        std::filesystem::remove_all(path_, error);
        error.clear();
        std::filesystem::create_directories(path_, error);
        if (error) {
            message_ = error.message();
            return;
        }
        previous_ = std::filesystem::current_path(error);
        if (error) {
            message_ = error.message();
            return;
        }
        std::filesystem::current_path(path_, error);
        if (error) {
            message_ = error.message();
            return;
        }
        ok_ = true;
    }

    ~EmptyWorkingDirectory() {
        std::error_code error;
        if (ok_) {
            std::filesystem::current_path(previous_, error);
        }
        std::filesystem::remove_all(path_, error);
    }

    EmptyWorkingDirectory(const EmptyWorkingDirectory&) = delete;
    EmptyWorkingDirectory& operator=(const EmptyWorkingDirectory&) = delete;

    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] const std::string& message() const { return message_; }

    [[nodiscard]] std::size_t entry_count() const {
        std::error_code error;
        std::size_t count = 0;
        for (std::filesystem::directory_iterator it(path_, error);
             !error && it != std::filesystem::directory_iterator(); ++it) {
            ++count;
        }
        return count;
    }

private:
    std::filesystem::path path_;
    std::filesystem::path previous_;
    std::string message_;
    bool ok_ = false;
};

}  // namespace

TEST_CASE("The facade builds an image from text with no files") {
    krc::toolchain::Options options;
    const auto result = krc::toolchain::build(
        std::vector<krc::toolchain::Source>{source("answer.c", "int main() { return 42; }")},
        options);
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(result.diagnostics.empty());
    REQUIRE(result.image.size() > 64);
    CHECK_EQ(result.image[0], 'K');
    CHECK_EQ(result.image[1], '3');
    CHECK_EQ(result.image[2], '2');
    CHECK(result.entry != 0);
    CHECK_FALSE(result.listing.empty());
}

TEST_CASE("Two sequential builds are byte-identical") {
    krc::toolchain::Options options;
    const std::vector<krc::toolchain::Source> sources{
        source("twice.c", "int add(int a, int b) { return a + b; }\nint main() { return add(1, 2); }")};
    const auto first = krc::toolchain::build(sources, options);
    const auto second = krc::toolchain::build(sources, options);
    REQUIRE_MESSAGE(first.ok, first.error);
    REQUIRE_MESSAGE(second.ok, second.error);
    CHECK(first.image == second.image);
    REQUIRE_EQ(first.listing.size(), second.listing.size());
    for (std::size_t index = 0; index < first.listing.size(); ++index) {
        CHECK_EQ(first.listing[index].address, second.listing[index].address);
        CHECK_EQ(first.listing[index].bytes, second.listing[index].bytes);
        CHECK_EQ(first.listing[index].text, second.listing[index].text);
    }
}

TEST_CASE("A root-remapped build is byte-identical for two host roots") {
    // Two hosts compile the same source at different absolute paths; each passes
    // its own root, so both record `src/prog.c`. The object has to be the same
    // (the compile-time rewrite, ADR 0020) and the image has to be the same (the
    // link-time rewrite): a section table that kept the pre-rewrite size would
    // carry the length of the host path into the record and make the image differ.
    const std::string text =
        "int add(int a, int b) { return a + b; }\nint main() { return add(1, 2); }";
    const auto long_root = std::filesystem::current_path() / "host-one" / "very" /
                           "long" / "checkout";
    const auto short_root = std::filesystem::current_path() / "host-two";
    krc::toolchain::Options long_options;
    long_options.source_root = long_root.string();
    krc::toolchain::Options short_options;
    short_options.source_root = short_root.string();

    const auto compile_object = [](const krc::toolchain::Source& unit,
                                   const krc::toolchain::Options& options,
                                   std::vector<std::uint8_t>& object) {
        const auto compiled = krc::toolchain::compile(unit, options);
        CHECK_MESSAGE(compiled.ok, compiled.error);
        const auto assembled =
            krc::toolchain::assemble(compiled.assembly, compiled.debug_info, options);
        CHECK_MESSAGE(assembled.ok, assembled.error);
        object = assembled.object;
    };
    const krc::toolchain::Source long_unit{(long_root / "src" / "prog.c").string(), text};
    const krc::toolchain::Source short_unit{(short_root / "src" / "prog.c").string(), text};
    std::vector<std::uint8_t> long_object;
    std::vector<std::uint8_t> short_object;
    compile_object(long_unit, long_options, long_object);
    compile_object(short_unit, short_options, short_object);
    CHECK(long_object == short_object);

    const auto long_build =
        krc::toolchain::build(std::vector<krc::toolchain::Source>{long_unit}, long_options);
    const auto short_build =
        krc::toolchain::build(std::vector<krc::toolchain::Source>{short_unit}, short_options);
    REQUIRE_MESSAGE(long_build.ok, long_build.error);
    REQUIRE_MESSAGE(short_build.ok, short_build.error);
    CHECK(long_build.image == short_build.image);
}

TEST_CASE("A sysroot-mapped build is byte-identical for two host roots") {
    // The sysroot/header half of ADR 0020: a translation unit whose recorded name
    // is under an external root records the stable token instead of the root, so
    // two hosts that install the same sysroot in different absolute places
    // produce identical objects and images. The source text comes from memory, so
    // the test pins the mapping without depending on a staged sysroot.
    const std::string text = "int main() { return 0; }";
    const auto host_one = std::filesystem::current_path() / "host-one" / "stage";
    const auto host_two = std::filesystem::current_path() / "host-two" / "deep" / "stage";
    const auto compile_at = [&text](const std::filesystem::path& host) {
        krc::toolchain::Options options;
        options.root_maps = {krc::frontend::RecordedPathMap{host.string(), "sysroot"}};
        const krc::toolchain::Source unit{
            (host / "sysroot" / "include" / "prog.c").string(), text};
        const auto compiled = krc::toolchain::compile(unit, options);
        CHECK_MESSAGE(compiled.ok, compiled.error);
        const auto assembled =
            krc::toolchain::assemble(compiled.assembly, compiled.debug_info, options);
        CHECK_MESSAGE(assembled.ok, assembled.error);
        return assembled.object;
    };
    const auto one_object = compile_at(host_one);
    const auto two_object = compile_at(host_two);
    CHECK_FALSE(one_object.empty());
    CHECK(one_object == two_object);

    const auto build_at = [&text](const std::filesystem::path& host) {
        krc::toolchain::Options options;
        options.root_maps = {krc::frontend::RecordedPathMap{host.string(), "sysroot"}};
        return krc::toolchain::build(
            std::vector<krc::toolchain::Source>{
                krc::toolchain::Source{
                    (host / "sysroot" / "include" / "prog.c").string(), text}},
            options);
    };
    const auto one_build = build_at(host_one);
    const auto two_build = build_at(host_two);
    REQUIRE_MESSAGE(one_build.ok, one_build.error);
    REQUIRE_MESSAGE(two_build.ok, two_build.error);
    CHECK(one_build.image == two_build.image);
}

TEST_CASE("A malformed root map is refused before a record is written") {
    krc::toolchain::Options options;
    options.root_maps = {krc::frontend::RecordedPathMap{"relative/dir", "sysroot"}};
    const auto result = krc::toolchain::compile(source("prog.c", "int main() { return 0; }"),
                                                options);
    CHECK_FALSE(result.ok);
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.front().message.find("must be an absolute path") !=
          std::string::npos);
}

TEST_CASE("A strict build refuses an uncovered absolute translation-unit name") {
    // The caller-supplied name reaches the KR216 label hash and the KR232
    // assembler's record and hash, so the fail-closed policy covers it even when
    // the source text comes from memory (ADR 0020's third amendment).
    const auto base = std::filesystem::current_path();
    const auto root = (base / "tu-name-checkout").string();
    const auto foreign_name = (base / "tu-name-elsewhere" / "prog.c").string();
    const std::string text = "int main() { return 0; }";

    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr216;
    options.source_root = root;
    options.source_name = foreign_name;
    const auto refused = krc::toolchain::compile(source("prog.c", text), options);
    CHECK_FALSE(refused.ok);
    REQUIRE_FALSE(refused.diagnostics.empty());
    CHECK(refused.diagnostics.front().message.find("covered by no --root-map") !=
          std::string::npos);
    CHECK(refused.diagnostics.front().message.find(foreign_name) != std::string::npos);

    // The opt-out records the name unchanged, and a name under the source root is
    // rewritten rather than refused.
    krc::toolchain::Options opted_out = options;
    opted_out.record_absolute_paths = true;
    CHECK(krc::toolchain::compile(source("prog.c", text), opted_out).ok);
    krc::toolchain::Options rooted = options;
    rooted.source_name = (std::filesystem::path(root) / "src" / "prog.c").string();
    CHECK(krc::toolchain::compile(source("prog.c", text), rooted).ok);

    // The KR232 assembler records the same name, so it refuses it there too.
    krc::toolchain::Options kr232;
    kr232.target = krc::toolchain::Target::Kr232;
    kr232.source_root = root;
    kr232.source_name = foreign_name;
    const auto assembled =
        krc::toolchain::assemble(".text\nmain:\n    RET\n", kr232);
    CHECK_FALSE(assembled.ok);
    CHECK(assembled.error.find("covered by no --root-map") != std::string::npos);
    CHECK(assembled.error.find(foreign_name) != std::string::npos);
}

TEST_CASE("A build from strings leaves the working directory empty") {
    EmptyWorkingDirectory directory;
    REQUIRE_MESSAGE(directory.ok(), directory.message());
    krc::toolchain::Options options;
    const auto result = krc::toolchain::build(
        std::vector<krc::toolchain::Source>{source("cwd.c", "int main() { return 0; }")},
        options);
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK_EQ(directory.entry_count(), 0);
}

TEST_CASE("The listing reproduces the assembly statements and addresses") {
    const std::string assembly =
        ".text\n"
        ".Ldbg.main.3.1:\n"
        "main:\n"
        "    MOV R0, #42\n"
        "    RET\n";
    krc::toolchain::Options options;
    const auto assembled = krc::toolchain::assemble(assembly, options);
    REQUIRE_MESSAGE(assembled.ok, assembled.error);

    const auto find_row = [&](std::string_view text) -> const krc::toolchain::ListingRow* {
        for (const auto& row : assembled.listing) {
            if (row.text == text) {
                return &row;
            }
        }
        return nullptr;
    };
    const auto* move = find_row("MOV R0, #42");
    const auto* ret = find_row("RET");
    REQUIRE(move != nullptr);
    REQUIRE(ret != nullptr);
    CHECK_EQ(move->section, ".text");
    CHECK_EQ(move->source_line, 3);
    CHECK_EQ(move->bytes.size(), 4);
    CHECK_EQ(ret->address, move->address + 4);

    const auto listing = format_listing(assembled.listing);
    CHECK(listing.find("MOV R0, #42") != std::string::npos);
    CHECK(listing.find("00000000") != std::string::npos);
}

TEST_CASE("A linked build places its listing at final addresses") {
    krc::toolchain::Options options;
    const auto result = krc::toolchain::build(
        std::vector<krc::toolchain::Source>{source("final.c", "int main() { return 7; }")},
        options);
    REQUIRE_MESSAGE(result.ok, result.error);

    // KR32 emits each function in its own `.text.<function>` section, so the
    // base `.text` may be absent or empty. Each row is checked against the
    // section it names, and the main function's section must be one of the
    // per-function text sections rather than a monolithic `.text`.
    bool saw_function_section = false;
    bool saw_instruction = false;
    for (const auto& row : result.listing) {
        if (row.section.rfind(".text", 0) != 0 || row.bytes.empty()) {
            continue;
        }
        const krc::toolchain::SectionInfo* section = nullptr;
        for (const auto& candidate : result.sections) {
            if (candidate.name == row.section) {
                section = &candidate;
                break;
            }
        }
        REQUIRE(section != nullptr);
        REQUIRE(section->size != 0);
        if (row.section.rfind(".text.", 0) == 0) {
            saw_function_section = true;
        }
        saw_instruction = true;
        CHECK(row.address >= section->address);
        CHECK(row.address + row.bytes.size() <= section->address + section->size);
    }
    CHECK(saw_function_section);
    CHECK(saw_instruction);
}

TEST_CASE("Diagnostics are data a host can render after the call") {
    krc::toolchain::Options options;
    const auto result = krc::toolchain::compile(
        source("broken.c", "int main() { return missing; }"), options);
    CHECK_FALSE(result.ok);
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.front().file == "broken.c");
    CHECK(result.diagnostics.front().line == 1);
    const auto text = krc::toolchain::format_diagnostics(result.diagnostics);
    CHECK(text.find("broken.c:1:") != std::string::npos);
    CHECK(text.find("error:") != std::string::npos);
}

// 4.15: a declaration is not a statement. The alloca for `int local;` used to
// carry a line-2 label at the same address as the `local = 7;` store, so a
// debugger stopping there reported line 2 for line 3.
TEST_CASE("flatten places allocated sections at their linked addresses") {
    // A1 of the build cleanup plan: the flat image is what a boot loader reads,
    // so the bytes must land at the addresses the linker chose and everything
    // between sections must be zero rather than uninitialised.
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.entry = "_start";
    options.base = 0x1000;

    const std::string text =
        ".text\n"
        ".global _start\n"
        "_start:\n"
        "  MOV R2, #7\n"
        ".data\n"
        ".global value\n"
        "value:\n"
        "  .WORD 0x11223344\n";
    const auto assembled = krc::toolchain::assemble(text, options);
    REQUIRE(assembled.ok);

    const std::vector<krc::toolchain::Object> objects{{"flat_probe.s", assembled.object}};
    const auto linked = krc::toolchain::link(objects, options);
    REQUIRE(linked.ok);

    // Both sections occupy memory, so both carry bytes; a debug section would not.
    std::uint64_t end = linked.base;
    std::size_t allocated = 0;
    for (const auto& section : linked.sections) {
        if (section.bytes.empty()) {
            continue;
        }
        ++allocated;
        end = std::max(end, section.address + section.size);
    }
    REQUIRE(allocated >= 2);

    const auto flat = krc::toolchain::flatten(linked);
    REQUIRE(flat.size() == end - linked.base);

    // The data word is stored little-endian at its own address.
    const auto data = std::find_if(linked.sections.begin(), linked.sections.end(),
                                   [](const krc::toolchain::SectionInfo& section) {
                                       return section.name == ".data";
                                   });
    REQUIRE(data != linked.sections.end());
    REQUIRE(data->size >= 4);
    const auto offset = static_cast<std::size_t>(data->address - linked.base);
    CHECK(flat[offset + 0] == 0x44);
    CHECK(flat[offset + 1] == 0x33);
    CHECK(flat[offset + 2] == 0x22);
    CHECK(flat[offset + 3] == 0x11);

    // Every byte outside an allocated section is zero.
    std::vector<bool> covered(flat.size(), false);
    for (const auto& section : linked.sections) {
        if (section.bytes.empty()) {
            continue;
        }
        const auto start = static_cast<std::size_t>(section.address - linked.base);
        for (std::size_t index = 0; index < section.size; ++index) {
            covered[start + index] = true;
        }
    }
    for (std::size_t index = 0; index < flat.size(); ++index) {
        if (!covered[index]) {
            CHECK(flat[index] == 0);
        }
    }
}
TEST_CASE("the symbol sidecar carries the image symbols and a CRC of the flat form") {
    // A2 of the build cleanup plan. The kr32 OS reads this sidecar, and its
    // consumer (kr32/include/kr32/os/symbols.h) refuses one whose `__sym_crc`
    // does not equal the CRC32 of the flat image it placed in memory.
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.entry = "_start";
    options.base = 0x1000;
    options.symbol_sidecar = true;

    const std::string text =
        ".text\n"
        ".global _start\n"
        "_start:\n"
        "  MOV R2, #7\n"
        ".data\n"
        ".global value\n"
        "value:\n"
        "  .WORD 0x11223344\n";
    const auto assembled = krc::toolchain::assemble(text, options);
    REQUIRE(assembled.ok);
    const std::vector<krc::toolchain::Object> objects{{"sidecar_probe.s", assembled.object}};
    const auto linked = krc::toolchain::link(objects, options);
    REQUIRE(linked.ok);
    REQUIRE_FALSE(linked.sidecar.empty());

    // It is a kr32 container: magic "K32\0".
    REQUIRE(linked.sidecar.size() > 4);
    CHECK(linked.sidecar[0] == 'K');
    CHECK(linked.sidecar[1] == '3');
    CHECK(linked.sidecar[2] == '2');
    CHECK(linked.sidecar[3] == 0x00);

    // The checksum section is present, and its four bytes are the CRC32 of the
    // flat image, which is what the OS compares against.
    const std::string sidecar_text(linked.sidecar.begin(), linked.sidecar.end());
    CHECK(sidecar_text.find("__sym_crc") != std::string::npos);
    const auto flat = krc::toolchain::flatten(linked);
    const auto checksum = krc::linker::crc32(flat);
    bool found = false;
    for (std::size_t index = 0; index + 4 <= linked.sidecar.size(); ++index) {
        const auto value = static_cast<std::uint32_t>(linked.sidecar[index]) |
                           (static_cast<std::uint32_t>(linked.sidecar[index + 1]) << 8) |
                           (static_cast<std::uint32_t>(linked.sidecar[index + 2]) << 16) |
                           (static_cast<std::uint32_t>(linked.sidecar[index + 3]) << 24);
        if (value == checksum) {
            found = true;
            break;
        }
    }
    CHECK(found);
}

TEST_CASE("A function's definition line maps to its entry address") {
    const std::string text =
        "int add(int a, int b) {\n"
        "    return a + b;\n"
        "}\n"
        "\n"
        "int main(void) {\n"
        "    return add(1, 2);\n"
        "}\n";
    for (const auto target : {krc::toolchain::Target::Kr32,
                              krc::toolchain::Target::Kr216}) {
        krc::toolchain::Options options;
        options.target = target;
        const auto compiled = krc::toolchain::compile(source("entry.c", text), options);
        REQUIRE_MESSAGE(compiled.ok, compiled.error);
        const auto begin = compiled.assembly.find(".Ladd.begin:");
        const auto entry_block = compiled.assembly.find(".Ladd.entry:");
        REQUIRE(begin != std::string::npos);
        REQUIRE(entry_block != std::string::npos);
        CHECK(begin < entry_block);

        const auto built = krc::toolchain::build(
            std::vector<krc::toolchain::Source>{source("entry.c", text)}, options);
        REQUIRE_MESSAGE(built.ok, built.error);
        krc::debug::KdbgImage image;
        std::string error;
        REQUIRE_MESSAGE(krc::debug::decode_kdbg_image(built.image, image, error), error);

        const krc::debug::KdbgFunction* add = nullptr;
        for (const auto& function : image.functions) {
            if (function.name == "add") {
                add = &function;
            }
        }
        REQUIRE(add != nullptr);
        bool at_entry = false;
        for (const auto& line : image.lines) {
            if (line.address == add->start && line.line == 1) {
                at_entry = true;
            }
        }
        CHECK_MESSAGE(at_entry, "target " << static_cast<int>(target));
    }
}

TEST_CASE("A recorded loop local's frame home and register range agree at the edges") {
    // G-215 closure. At -O2 the loop counter is kept in a callee-saved register
    // inside the loop, described by a `P`/Location record, while every assignment
    // still writes the frame home the `V` record names. The two descriptions have
    // to agree at the range edges: the register is seeded in the preheader so it
    // already holds the variable at the header label the range starts on, and the
    // latch stores before the exit label so a read outside the range is the slot.
    // The slot offset comes from the `V` record and the labels from the link
    // symbols, so the assertions do not depend on a particular frame layout.
    const std::string text =
        "int walk(int *data, int limit) {\n"
        "    int total = 0;\n"
        "    for (int index = 0; index < limit; ++index) {\n"
        "        data[index] = index + index;\n"
        "        total += index;\n"
        "    }\n"
        "    return total;\n"
        "}\n"
        "int main(void) {\n"
        "    return walk((int *)0, 4) + walk((int *)0, 5);\n"
        "}\n";
    krc::toolchain::Options options;
    options.optimize = 2;
    options.target = krc::toolchain::Target::Kr32;
    const auto compiled = krc::toolchain::compile(source("g215_loop.c", text), options);
    REQUIRE_MESSAGE(compiled.ok, compiled.error);

    const auto built =
        krc::toolchain::build(std::vector<krc::toolchain::Source>{source("g215_loop.c", text)},
                              options);
    REQUIRE_MESSAGE(built.ok, built.error);
    krc::debug::KdbgImage image;
    std::string error;
    REQUIRE_MESSAGE(krc::debug::decode_kdbg_image(built.image, image, error), error);

    bool walk_defined = false;
    for (const auto& function : image.functions) {
        walk_defined = walk_defined || function.name == "walk";
    }
    REQUIRE_MESSAGE(walk_defined, "walk was inlined out of the image");

    const krc::debug::KdbgVariable* index = nullptr;
    for (const auto& variable : image.variables) {
        if (variable.function == "walk" && variable.name == "index") {
            index = &variable;
        }
    }
    REQUIRE_MESSAGE(index != nullptr, "KDBG lost the recorded local's V record");
    CHECK(index->offset > 0);

    // The home stays usable: no VarInfo flag bit 2, so a reader outside the range
    // reads the slot rather than reporting the variable unavailable.
    bool slot_unusable = false;
    for (const auto& info : image.variable_info) {
        if (info.function == "walk" && info.name == "index") {
            slot_unusable = (info.flags & 0x4U) != 0U;
        }
    }
    CHECK_FALSE(slot_unusable);

    // One register range, over the loop, for the recorded local.
    REQUIRE(image.locations.size() == 1);
    const auto& range = image.locations.front();
    CHECK(range.function == "walk");
    CHECK(range.name == "index");
    CHECK_FALSE(range.fp);
    CHECK(range.reg == 8);
    const auto symbol_address = [&built](const std::string& name) -> std::uint64_t {
        for (const auto& symbol : built.symbols) {
            if (symbol.name == name) {
                return symbol.value;
            }
        }
        return 0;
    };
    const auto header = symbol_address(".Lwalk.for.cond");
    const auto exit = symbol_address(".Lwalk.for.end");
    REQUIRE_MESSAGE(header != 0, "the header label is not in the link symbols");
    REQUIRE_MESSAGE(exit != 0, "the exit label is not in the link symbols");
    // The half-open range is exactly [header, exit): the register is seeded before
    // the header, and the latch's store has run before the exit is reached.
    CHECK(range.start == header);
    CHECK(range.end == exit);
    CHECK(range.start < range.end);

    // Only the function's own body: a slot offset is not unique across functions.
    const auto begin = compiled.assembly.find(".Lwalk.begin:");
    const auto finish = compiled.assembly.find(".Lwalk.end:");
    REQUIRE(begin != std::string::npos);
    REQUIRE(finish != std::string::npos);
    REQUIRE(begin < finish);
    const auto body = compiled.assembly.substr(begin, finish - begin);
    const auto slot = "[R7 + " + std::to_string(index->offset) + "]";
    const auto count = [&body](const std::string& operation, const std::string& operand) {
        std::size_t total = 0;
        for (auto at = body.find(operation);
             at != std::string::npos; at = body.find(operation, at + 1)) {
            const auto line_end = body.find('\n', at);
            const auto line = body.substr(at, line_end == std::string::npos
                                                  ? std::string::npos
                                                  : line_end - at);
            if (line.find(operand) != std::string::npos) {
                ++total;
            }
        }
        return total;
    };
    // No read of the slot survives: the register carries every loop read. Both
    // assignments still write it, so the V/`W` description outside the range is
    // true at every instruction boundary; the latch writes the same register the
    // next iteration reads.
    CHECK_MESSAGE(count("LOAD ", slot) == 0, body);
    CHECK_MESSAGE(count("STORE ", slot) == 2, body);
    CHECK_MESSAGE(body.find("MOV R8, #0") != std::string::npos, body);
    CHECK_MESSAGE(count("STORE ", slot + ", R8") == 1, body);
    // R8 is callee-saved, so the function saves it in the prologue and restores
    // it on the way out; a caller never sees the promotion.
    CHECK_MESSAGE(count("STORE ", "], R8") >= 1, body);
    CHECK_MESSAGE(body.find("LOAD R8, [R7 + ") != std::string::npos, body);
    // The bridge is the producer's own spelling of that range; the linker turns
    // it into the KDBG record the test decoded above.
    CHECK_MESSAGE(compiled.debug_info.find(
                      "P walk index R8 .Lwalk.for.cond .Lwalk.for.end") !=
                      std::string::npos,
                  compiled.debug_info);
}

namespace {

// Compiles one translation unit for KR32 at `level` and decodes its KDBG image,
// so a refusal case can assert that no register range was claimed.
struct DecodedBuild {
    bool ok = false;
    std::string error;
    krc::debug::KdbgImage image;
    std::string assembly;
};

DecodedBuild decode_kr32(const std::string& text, int level) {
    DecodedBuild decoded;
    krc::toolchain::Options options;
    options.optimize = level;
    options.target = krc::toolchain::Target::Kr32;
    const auto compiled = krc::toolchain::compile(source("probe.c", text), options);
    if (!compiled.ok) {
        decoded.error = compiled.error;
        return decoded;
    }
    decoded.assembly = compiled.assembly;
    const auto built = krc::toolchain::build(
        std::vector<krc::toolchain::Source>{source("probe.c", text)}, options);
    if (!built.ok) {
        decoded.error = built.error;
        return decoded;
    }
    if (!krc::debug::decode_kdbg_image(built.image, decoded.image, decoded.error)) {
        return decoded;
    }
    decoded.ok = true;
    return decoded;
}

}  // namespace

TEST_CASE("A loop with a call in it keeps its counter in the frame") {
    // The register this producer claims is callee-saved, but it only reasons
    // about code it can see: a call inside the loop could clobber it (a
    // hand-written callee need not honour the ABI), so the loop is refused and
    // no Location record is emitted. Two call sites keep `helper` from being
    // inlined, which is what makes the call stay in the loop.
    const std::string text =
        "int helper(int value) { return value + 1; }\n"
        "int loop(int limit) {\n"
        "    int total = 0;\n"
        "    for (int index = 0; index < limit; ++index) {\n"
        "        total += helper(index) + helper(index + 1);\n"
        "    }\n"
        "    return total;\n"
        "}\n"
        "int main(void) { return loop(3) + loop(4); }\n";
    const auto decoded = decode_kr32(text, 2);
    REQUIRE_MESSAGE(decoded.ok, decoded.error);
    CHECK(decoded.image.locations.empty());
    CHECK(decoded.assembly.find("CALL helper") != std::string::npos);
}

TEST_CASE("A counter read after the loop keeps its frame home") {
    // The same producer refuses a load outside the loop: the `P` range would not
    // cover it, so the read has to stay a frame load. Refusing the promotion
    // keeps one description of the variable true everywhere rather than two that
    // disagree after the loop.
    const std::string text =
        "int counted(int limit) {\n"
        "    int index;\n"
        "    for (index = 0; index < limit; ++index) {\n"
        "    }\n"
        "    return index;\n"
        "}\n"
        "int main(void) { return counted(3) + counted(4); }\n";
    const auto decoded = decode_kr32(text, 2);
    REQUIRE_MESSAGE(decoded.ok, decoded.error);
    CHECK(decoded.image.locations.empty());
}

TEST_CASE("The register range is produced at -O1 as well as -O2") {
    // The producer lives in the allocation stage, which both optimising levels
    // run; the range is the same loop. At -O0 there is no allocation, so the
    // promise is deliberately absent there too.
    const std::string text =
        "int walk(int *data, int limit) {\n"
        "    int total = 0;\n"
        "    for (int index = 0; index < limit; ++index) {\n"
        "        data[index] = index + index;\n"
        "        total += index;\n"
        "    }\n"
        "    return total;\n"
        "}\n"
        "int main(void) { return walk((int *)0, 4) + walk((int *)0, 5); }\n";
    const auto optimized = decode_kr32(text, 1);
    REQUIRE_MESSAGE(optimized.ok, optimized.error);
    REQUIRE(optimized.image.locations.size() == 1);
    CHECK(optimized.image.locations.front().function == "walk");
    CHECK(optimized.image.locations.front().name == "index");

    const auto plain = decode_kr32(text, 0);
    REQUIRE_MESSAGE(plain.ok, plain.error);
    CHECK(plain.image.locations.empty());
}

namespace {

// One translation unit compiled for KR32 at -O2, which is the level the OS
// images are built at; the assembly is what each comparison case inspects. The
// source text comes from memory, so the case pins the code generation, not a
// path in the tree.
std::string compile_for_kr32_at_o2(std::string_view text) {
    krc::toolchain::Options options;
    options.optimize = 2;
    const auto compiled = krc::toolchain::compile(source("bound.c", text), options);
    REQUIRE_MESSAGE(compiled.ok, compiled.error);
    return compiled.assembly;
}

}  // namespace

TEST_CASE("An unsigned 2^n bound compares inline through 2^n-1") {
    // G-216: the KR32 ALU inline immediate is a signed 11-bit field, so the paging
    // loop's `index < 1024` cannot name its bound and used to pay a materialised
    // register. `index <= 1023` is the same comparison and names its bound inline;
    // the bitcast IRGen puts around the unsigned literal must not hide the
    // constant from that choice.
    const auto assembly = compile_for_kr32_at_o2(
        "unsigned int clear(unsigned int *code) {\n"
        "    unsigned int index = 0;\n"
        "    while (index < 1024) {\n"
        "        code[index] = 0;\n"
        "        ++index;\n"
        "    }\n"
        "    return index;\n"
        "}");
    CHECK_MESSAGE(assembly.find("#1023") != std::string::npos, assembly);
    CHECK_MESSAGE(assembly.find("#1024") == std::string::npos, assembly);
}

TEST_CASE("The inline compare canonicalisation covers signed and negative bounds") {
    // The `>=` and `<=` pairs move the constant the other way and flip the
    // strictness so the neighbouring constant is the same comparison:
    // `value >= 1024` is `value > 1023`, and `value <= -1025` is `value < -1024`.
    const auto above =
        compile_for_kr32_at_o2("int at_least(int value) { return value >= 1024; }");
    CHECK_MESSAGE(above.find("#1023") != std::string::npos, above);
    CHECK_MESSAGE(above.find("#1024") == std::string::npos, above);
    CHECK_MESSAGE(above.find("JGT") != std::string::npos, above);

    const auto at_most =
        compile_for_kr32_at_o2("int at_most(int value) { return value <= -1025; }");
    CHECK_MESSAGE(at_most.find("#-1024") != std::string::npos, at_most);
    CHECK_MESSAGE(at_most.find("#-1025") == std::string::npos, at_most);
    CHECK_MESSAGE(at_most.find("JLT") != std::string::npos, at_most);
}

TEST_CASE("A comparison whose literal already fits keeps its form") {
    // The rewrite is for an out-of-range literal only: a literal already inside
    // the field, and one no neighbour brings into it, keep exactly the comparison
    // the IR wrote, so the pass cannot churn every compare in the tree.
    const auto fitting =
        compile_for_kr32_at_o2("int below(int value) { return value < 1023; }");
    CHECK_MESSAGE(fitting.find("JLT") != std::string::npos, fitting);
    CHECK_MESSAGE(fitting.find("#1022") == std::string::npos, fitting);

    const auto far =
        compile_for_kr32_at_o2("int below(int value) { return value < 100000; }");
    CHECK_MESSAGE(far.find("#100000") != std::string::npos, far);
    CHECK_MESSAGE(far.find("#99999") == std::string::npos, far);
}

TEST_CASE("a malformed .debug_info record names its input object") {
    // L3/M-30 through the facade: the toolchain passes each Object's diagnostic
    // name into the linker so the refusal says which input carried the bad record.
    krc::linker::KroObject object;
    object.target_id = 1;
    object.pointer_width = 32;
    object.abi_version = 1;
    krc::linker::KroSection text;
    text.name = ".text";
    text.type = krc::linker::KroSectionType::Text;
    text.flags = 0x1 | 0x4;
    text.alignment = 4;
    text.data = {0, 0};
    text.size = 2;
    object.sections.push_back(text);
    krc::linker::KroSection debug;
    debug.name = ".debug_info";
    debug.type = krc::linker::KroSectionType::Debug;
    debug.flags = 0;
    debug.alignment = 1;
    debug.data = {'S', ' ', 'x', ' ', 'y', 0};
    debug.size = debug.data.size();
    object.sections.push_back(debug);
    krc::linker::KroSymbol start;
    start.name = "_start";
    start.binding = krc::linker::KroSymbolBinding::Global;
    start.type = krc::linker::KroSymbolType::Function;
    start.section = 0;
    object.symbols.push_back(start);

    std::vector<std::uint8_t> object_bytes;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::write_object(object, object_bytes, error), error);

    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.entry = "_start";
    std::vector<krc::toolchain::Object> link_inputs;
    link_inputs.push_back(krc::toolchain::Object{"bad-debug.o", object_bytes});
    const krc::toolchain::LinkResult linked = krc::toolchain::link(link_inputs, options);
    CHECK_FALSE(linked.ok);
    CHECK(linked.error.find("bad-debug.o") != std::string::npos);
    CHECK(linked.error.find("S x y") != std::string::npos);
    CHECK(linked.error.find("source id") != std::string::npos);
}

TEST_CASE("flatten skips a section that does not fit the image span") {
    // L2 hardening: even when a LinkResult reaches flatten() with a section below
    // the image base (or an extent that wraps), the flat image must not receive a
    // wrapped offset or an out-of-bounds copy.
    krc::toolchain::LinkResult linked;
    linked.base = 0x1000;
    krc::toolchain::SectionInfo low;
    low.name = ".data";
    low.address = 0x0800;
    low.size = 4;
    low.alignment = 4;
    low.bytes = {1, 2, 3, 4};
    linked.sections.push_back(low);
    CHECK(krc::toolchain::flatten(linked).empty());

    // A valid section beside the below-base one still flattens at its own offset;
    // the bad section contributes nothing.
    krc::toolchain::SectionInfo text;
    text.name = ".text";
    text.address = 0x1000;
    text.size = 2;
    text.alignment = 4;
    text.bytes = {0xAA, 0xBB};
    linked.sections.push_back(text);
    const auto mixed = krc::toolchain::flatten(linked);
    REQUIRE(mixed.size() == 2);
    CHECK(mixed[0] == 0xAA);
    CHECK(mixed[1] == 0xBB);

    krc::toolchain::LinkResult wrapping;
    wrapping.base = 0;
    krc::toolchain::SectionInfo near_end;
    near_end.name = ".bss";
    near_end.address = std::numeric_limits<std::uint64_t>::max() - 2;
    near_end.size = 8;
    near_end.bytes = {1, 2, 3, 4, 5, 6, 7, 8};
    wrapping.sections.push_back(near_end);
    CHECK(krc::toolchain::flatten(wrapping).empty());
}

TEST_CASE("a layout below the image base is refused by the link facade") {
    krc::toolchain::Options options;
    options.target = krc::toolchain::Target::Kr32;
    options.entry = "_start";
    options.base = 0x1000;
    options.section_addresses.push_back({".data", 0x0});
    const std::string text =
        ".text\n"
        ".global _start\n"
        "_start:\n"
        "  MOV R2, #7\n"
        ".data\n"
        ".global value\n"
        "value:\n"
        "  .WORD 0x11223344\n";
    const auto assembled = krc::toolchain::assemble(text, options);
    REQUIRE(assembled.ok);
    std::vector<krc::toolchain::Object> inputs;
    inputs.push_back(krc::toolchain::Object{"below.s", assembled.object});
    const auto linked = krc::toolchain::link(inputs, options);
    CHECK_FALSE(linked.ok);
    CHECK(linked.image.empty());
    CHECK(linked.error.find("below the image base") != std::string::npos);
}

TEST_CASE("a --sym request for a non-kr32 link is refused before an image exists") {
    // H-07: the krld/krc image paths only write once `link` returns ok. Refusing
    // the kr32-only sidecar request inside the facade leaves result.image empty,
    // so a failed --sym run cannot leave a container on disk.
    krc::asm_kr232::Program program;
    program.sections.push_back(krc::asm_kr232::Section{".text", {0x73}, 4});  // sys
    program.symbols.push_back(krc::asm_kr232::Symbol{"main", 0, 0, true});
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::linker::KroObject object;
    std::string error;
    REQUIRE_MESSAGE(krc::asm_kr232::make_object(program, profile, object, error), error);
    std::vector<std::uint8_t> object_bytes;
    REQUIRE_MESSAGE(krc::linker::write_object(object, object_bytes, error), error);

    std::vector<krc::toolchain::Object> inputs;
    inputs.push_back(krc::toolchain::Object{"start.o", object_bytes});
    // Both spellings are refused: with --target=kr232 and with the tool's
    // default declared target (kr32), because the linked object target is kr232.
    for (const auto declared :
         {krc::toolchain::Target::Kr32, krc::toolchain::Target::Kr232}) {
        krc::toolchain::Options options;
        options.target = declared;
        options.symbol_sidecar = true;
        const auto linked = krc::toolchain::link(inputs, options);
        CHECK_FALSE(linked.ok);
        CHECK(linked.image.empty());
        CHECK(linked.sidecar.empty());
        CHECK(linked.error.find("--sym is defined for kr32 images") != std::string::npos);
    }
}

TEST_CASE("a KRO target id without an image writer is refused") {
    // DGX Low: target ids 2 (removed KR16) and 3 (profile-only KR64) fell through
    // to the KR32 executable writer instead of erroring.
    for (const std::uint32_t target : {2u, 3u}) {
        krc::linker::KroObject object;
        object.target_id = target;
        object.pointer_width = target == 2 ? 16 : 64;
        object.abi_version = 1;
        krc::linker::KroSection text;
        text.name = ".text";
        text.type = krc::linker::KroSectionType::Text;
        text.flags = 0x1 | 0x4;
        text.alignment = 4;
        text.data = {0, 0};
        text.size = 2;
        object.sections.push_back(text);
        krc::linker::KroSymbol start;
        start.name = "_start";
        start.binding = krc::linker::KroSymbolBinding::Global;
        start.type = krc::linker::KroSymbolType::Function;
        start.section = 0;
        object.symbols.push_back(start);
        std::vector<std::uint8_t> bytes;
        std::string error;
        REQUIRE_MESSAGE(krc::linker::write_object(object, bytes, error), error);
        krc::toolchain::Options options;
        options.entry = "_start";
        std::vector<krc::toolchain::Object> inputs;
        inputs.push_back(krc::toolchain::Object{"old-target.o", bytes});
        const auto linked = krc::toolchain::link(inputs, options);
        CHECK_FALSE(linked.ok);
        CHECK(linked.image.empty());
        CHECK(linked.error.find("has no executable image writer") != std::string::npos);
        CHECK(linked.error.find("target id " + std::to_string(target)) !=
              std::string::npos);
    }
}
