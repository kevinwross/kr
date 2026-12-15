#include "doctest.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "krcm/surface2/help.h"
#include "krcm/surface2/model.h"
#include "krcm/surface2/parse.h"

using namespace krcm::surface2;

namespace {

std::vector<std::string_view> words(std::initializer_list<std::string_view> args) {
    return std::vector<std::string_view>(args.begin(), args.end());
}

ParseResult run(VmId vm, std::initializer_list<std::string_view> args) {
    return parse(vm, words(args));
}

bool is_ascii(const std::string& text) {
    for (const char character : text) {
        if (static_cast<unsigned char>(character) >= 0x80) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("surface2: the tables are well formed") {
    const auto& model = spec();
    CHECK(model.commands.size() == 4);
    CHECK(model.options.size() == 48);
    CHECK(model.vms.size() == kVmCount);
    for (const auto& command : model.commands) {
        CHECK(command.vm_mask != 0);
        CHECK(find_command(command.name) == &command);
    }
    for (const auto& option : model.options) {
        CHECK(find_option(option.name) == &option);
        CHECK((option.kind == OptionKind::Flag) == (option.type == ValueType::None));
        CHECK((option.type == ValueType::Enum) == !option.values.empty());
    }
    CHECK(find_command("shell") == nullptr);
    CHECK(find_option("--quiet") == nullptr);
    CHECK(find_option("--exit-policy") == nullptr);
    CHECK(find_option("--transcript") == nullptr);
}

TEST_CASE("surface2: a vm command parses its image and typed values") {
    const auto result = run(VmId::Kr232, {"vm", "game.kr232", "--max-steps", "250",
                                          "--base", "0x80000000", "--stats"});
    REQUIRE_MESSAGE(result.ok, result.error);
    REQUIRE(result.parsed.command != nullptr);
    CHECK(result.parsed.command->name == "vm");
    CHECK(result.parsed.image == "game.kr232");
    CHECK(result.parsed.find("--max-steps").number == 250);
    CHECK(result.parsed.find("--base").number == 0x80000000ull);
    CHECK(result.parsed.find("--stats").flag);
    CHECK_FALSE(result.parsed.find("--trace").set);
}

TEST_CASE("surface2: guest arguments follow the terminator") {
    const auto result =
        run(VmId::Kr232, {"vm", "game.kr232", "--stats", "--", "--not-an-option", "42"});
    REQUIRE_MESSAGE(result.ok, result.error);
    REQUIRE(result.parsed.guest_args.size() == 2);
    CHECK(result.parsed.guest_args[0] == "--not-an-option");
    CHECK(result.parsed.guest_args[1] == "42");
    CHECK(result.parsed.find("--stats").flag);
}

TEST_CASE("surface2: an unknown option is a typo with a suggestion") {
    const auto result = run(VmId::Kr232, {"vm", "game.kr232", "--max-step", "10"});
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("unknown option '--max-step'") != std::string::npos);
    CHECK(result.error.find("did you mean '--max-steps'?") != std::string::npos);
    CHECK(result.error.rfind("kr232: ", 0) == 0);
}

TEST_CASE("surface2: no numbered gap cells remain") {
    const auto schema = schema_json();
    CHECK(schema.find("gap:") == std::string::npos);
}

TEST_CASE("surface2: a structurally n/a option says why") {
    const auto result = run(VmId::Kr216, {"vm", "game.kr216", "--ram", "1M"});
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("'--ram' is not applicable; kr216 memory is fixed by its image") !=
          std::string::npos);
}

TEST_CASE("surface2: enum values are validated against the VM's declared set") {
    const auto bad = run(VmId::Kr232, {"vm", "game.kr232", "--display", "toolarge"});
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("invalid value for '--display': 'toolarge' (expected one of:") !=
          std::string::npos);

    const auto dump = run(VmId::Kr232, {"vm", "game.kr232", "--dump", "display"});
    REQUIRE_MESSAGE(dump.ok, dump.error);
    CHECK(dump.parsed.find("--dump").text == "display");

    // --dump's value set is per VM: frame-hash exists on kr232 but not on kr216.
    const auto wrong_vm = run(VmId::Kr216, {"vm", "game.kr216", "--dump", "frame-hash"});
    CHECK_FALSE(wrong_vm.ok);
    CHECK(wrong_vm.error.find("expected one of: display, disassembly") != std::string::npos);
}

TEST_CASE("surface2: sizes take one suffix") {
    const auto good = run(VmId::Kr32, {"vm", "game.kr32", "--fs-quota", "5M"});
    REQUIRE_MESSAGE(good.ok, good.error);
    CHECK(good.parsed.find("--fs-quota").number == 5ull * 1024ull * 1024ull);

    const auto bad = run(VmId::Kr32, {"vm", "game.kr32", "--fs-quota", "5MM"});
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("'5MM' (one suffix allowed)") != std::string::npos);
}

TEST_CASE("surface2: addresses and counts are strict") {
    const auto address = run(VmId::Kr232, {"vm", "game.kr232", "--break", "0x1F00"});
    REQUIRE_MESSAGE(address.ok, address.error);
    CHECK(address.parsed.find("--break").number == 0x1F00u);

    const auto bad_address = run(VmId::Kr232, {"vm", "game.kr232", "--break", "1_000"});
    CHECK_FALSE(bad_address.ok);
    CHECK(bad_address.error.find("expected an address") != std::string::npos);

    const auto bad_count = run(VmId::Kr232, {"vm", "game.kr232", "--max-steps", "-1"});
    CHECK_FALSE(bad_count.ok);
    CHECK(bad_count.error.find("expected a non-negative count") != std::string::npos);
}

TEST_CASE("surface2: structural command errors are one line") {
    const auto no_command = parse(VmId::Kr216, {});
    CHECK_FALSE(no_command.ok);
    CHECK(no_command.error.find("expected a command (vm, dis, size, dbg)") != std::string::npos);

    const auto unknown = run(VmId::Kr216, {"boot", "image.kr216"});
    CHECK_FALSE(unknown.ok);
    CHECK(unknown.error.find("unknown command 'boot'") != std::string::npos);

    const auto missing_image = run(VmId::Kr232, {"vm", "--stats"});
    CHECK_FALSE(missing_image.ok);
    CHECK(missing_image.error.find("'vm' needs an image") != std::string::npos);

    const auto extra = run(VmId::Kr232, {"vm", "a.kr232", "b.kr232"});
    CHECK_FALSE(extra.ok);
    CHECK(extra.error.find("only one image is accepted") != std::string::npos);

    const auto os_removed = run(VmId::Kr32, {"os"});
    CHECK_FALSE(os_removed.ok);
    CHECK(os_removed.error.find("unknown command 'os'") != std::string::npos);
}

TEST_CASE("surface2: duplicate non-repeatable options are refused") {
    const auto result = run(VmId::Kr232, {"vm", "game.kr232", "--stats", "--stats"});
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("'--stats' was given more than once") != std::string::npos);
}

TEST_CASE("surface2: the display font scale is a typed family count with the debugger default") {
    const OptionSpec* option = find_option("--display-font-scale");
    REQUIRE(option != nullptr);
    CHECK(option->kind == OptionKind::Value);
    CHECK(option->type == ValueType::Count);
    CHECK(option->default_text == "130");
    for (const auto& vm : spec().vms) {
        CHECK(option->vms[vm_index(vm.id)].kind == Support::Kind::Implemented);
    }

    const auto parsed = run(VmId::Kr232, {"vm", "game.kr232", "--display-font-scale", "125"});
    REQUIRE_MESSAGE(parsed.ok, parsed.error);
    CHECK(parsed.parsed.find("--display-font-scale").number == 125);

    // Counts are strict; the 50-200 range itself is the VM's host-error check.
    const auto bad = run(VmId::Kr216, {"vm", "game.kr216", "--display-font-scale", "1.3"});
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("expected a non-negative count") != std::string::npos);

    const auto help = help_text(VmId::Kr32, "vm");
    CHECK(help.find("--display-font-scale <count>  default: 130") != std::string::npos);
}

TEST_CASE("surface2: help and version are deterministic and VM-aware") {
    const auto help = help_text(VmId::Kr232);
    CHECK(help.find("krvm surface 2") != std::string::npos);
    CHECK(help.find("Usage: kr232 <command> [<image>] [options] [-- guest args]") !=
          std::string::npos);
    CHECK(help.find("--console-input <text>") != std::string::npos);
    CHECK(help.find("[gap]") == std::string::npos);  // every numbered gap is closed
    CHECK(help == help_text(VmId::Kr232));

    const auto version = version_text(VmId::Kr232);
    CHECK(version.find("krvm surface 2 (schema 2)") == 0);
    CHECK(version.find("kr232 0.1.0 (ISA 1, container 1, host ABI 1, debug 1)") !=
          std::string::npos);
}

TEST_CASE("surface2: the schema names the whole family and is stable") {
    const auto schema = schema_json();
    CHECK(schema == schema_json());
    CHECK(schema.find("\"schema_version\": 2") != std::string::npos);
    CHECK(schema.find("\"spellings\"") == std::string::npos);
    CHECK(schema.find("\"exit_policy\"") != std::string::npos);
    for (const auto& option : spec().options) {
        // Build the quoted name explicitly: GCC 12 at -O3 reports a -Wrestrict
        // warning inside the inlined `const char* + std::string` operator.
        std::string quoted;
        quoted.reserve(option.name.size() + 2);
        quoted.push_back('"');
        quoted.append(option.name);
        quoted.push_back('"');
        CHECK(schema.find(quoted) != std::string::npos);
    }
}

TEST_CASE("surface2: the schema golden is byte-identical") {
    const std::filesystem::path root = KRC_SOURCE_DIR;
    const std::filesystem::path golden =
        root / "tests" / "fixtures" / "surface2" / "schema.json";
    const auto generated = schema_json();
    bool record = false;
#ifdef _MSC_VER
    char* value = nullptr;
    size_t size = 0;
    _dupenv_s(&value, &size, "KRC_RECORD_SURFACE2_SCHEMA");
    record = value != nullptr;
    std::free(value);
#else
    record = std::getenv("KRC_RECORD_SURFACE2_SCHEMA") != nullptr;
#endif
    if (record) {
        std::filesystem::create_directories(golden.parent_path());
        std::ofstream output(golden, std::ios::binary);
        REQUIRE(output.good());
        output << generated;
        return;
    }
    std::ifstream input(golden, std::ios::binary);
    REQUIRE_MESSAGE(input.good(), "cannot open the schema golden at " << golden.string());
    const std::string expected((std::istreambuf_iterator<char>(input)),
                               std::istreambuf_iterator<char>());
    CHECK(generated == expected);
}
// A Windows console in an OEM code page renders UTF-8 punctuation as mojibake
// (`Surface 2 ΓÇö ...`), so every user-facing page stays 7-bit ASCII.
TEST_CASE("surface2: the help and version text is ASCII") {
    for (const auto& vm : spec().vms) {
        for (const std::string_view command : {std::string_view{}, std::string_view{"vm"}}) {
            CHECK_MESSAGE(is_ascii(help_text(vm.id, command)),
                          "help for " << vm.id << " is not ASCII");
        }
        CHECK_MESSAGE(is_ascii(version_text(vm.id)),
                      "version text for " << vm.id << " is not ASCII");
    }
}
TEST_CASE("surface2: the help usage line names the machine") {
    for (const auto& machine : spec().vms) {
        for (const std::string_view command : {std::string_view{}, std::string_view{"vm"}}) {
            const std::string text = help_text(machine.id, command);
            const auto usage = text.find("Usage: ");
            REQUIRE(usage != std::string::npos);
            const auto line_end = text.find('\n', usage);
            REQUIRE(line_end != std::string::npos);
            const std::string line = text.substr(usage, line_end - usage);
            CHECK_MESSAGE(line.find(std::string(vm_name(machine.id))) != std::string::npos,
                          line << " does not name " << vm_name(machine.id));
            CHECK_MESSAGE(line.find("<vm>") == std::string::npos,
                          line << " still carries the <vm> placeholder");
        }
    }
}
