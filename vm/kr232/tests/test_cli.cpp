#include "harness.h"

#include "cli.h"

#include <krcm/vmcli/help.h>
#include <krcm/vmcli/parse.h>
#include <krcm/vmcli/schema.h>
#include <krcm/vmcli/spec.h>
#include <krcm/vmcli/version.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace vmcli = krcm::vmcli;

// The harness has CHECK only. A failed precondition here would otherwise dereference
// the null `find` result on the next line, so REQUIRE reports and stops the case.
#define REQUIRE(expr)         \
    do {                      \
        if (!(expr)) {        \
            CHECK(expr);      \
            return;           \
        }                     \
    } while (false)

namespace {

// Parses one command line for kr232. `argv` elements are string_views, which is
// how the emulator passes its own arguments to the family parser.
vmcli::ParseResult parse_kr232(std::span<const std::string_view> argv) {
    return vmcli::parse(kr232::cli::kVm, argv);
}

std::string format_kr232(const vmcli::ParseResult& result) {
    return vmcli::format_error(kr232::cli::kVm, result.error);
}

// The canonical names kr232 exposes. The list is the golden schema's kr232 option
// array reduced to names; every row must resolve as a declared option. The host
// options (`--quiet`, `--display`, `--display-source`, `--screenshot`) are core
// rows of the family table, so they resolve through `kCoreOptions` and are printed
// by the family schema document.
constexpr std::array<std::string_view, 24> kCanonicalNames{{
    "--help", "--version", "--dump-schema", "--base", "--max-steps", "--console",
    "--symbols", "--trace", "--stats", "--watch", "--break", "--break-max",
    "--watch-page", "--watch-fp", "--display-input", "--display-inputfile",
    "--exit-policy", "--kr232.frame-hash", "--kr232.transcript", "--kr232.user",
    "--display", "--display-source", "--screenshot", "--quiet",
}};

struct AliasCase {
    std::string_view alias;
    std::string_view canonical;
    std::string_view value;  // empty for a flag
};

}  // namespace

TEST_CASE(cli_registers_the_kr232_surface) {
    const vmcli::VmSpec& vm = kr232::cli::kVm;
    CHECK(vm.id == "kr232");
    CHECK(vm.id_value == vmcli::VmId::Kr232);
    CHECK(vm.budget_unit == "instructions");
    CHECK(vm.legacy_exit.budget == 0);
    CHECK(vm.legacy_exit.host_error == 2);
    CHECK(vm.legacy_exit.usage == 2);
    CHECK(vm.legacy_exit.trap == 1);
    // Only the three family kr232 extensions; the host options kr232 accepts are
    // core rows of the family table and are not repeated in this VmSpec.
    CHECK(vm.extensions.size() == 3);
    for (const vmcli::OptionSpec& extension : vm.extensions) {
        CHECK(extension.name.rfind("--kr232.", 0) == 0);
    }
}

TEST_CASE(cli_declares_every_canonical_name) {
    for (const std::string_view name : kCanonicalNames) {
        CHECK(vmcli::find_option(kr232::cli::kVm, name) != nullptr);
    }
    // The host options are in the family table now, so the family schema document
    // publishes them for kr232 rather than the front end adding them locally.
    const std::string schema = krcm::vmcli::schema_json();
    CHECK(schema.find("--quiet") != std::string::npos);
    CHECK(schema.find("--display") != std::string::npos);
    CHECK(schema.find("--display-source") != std::string::npos);
    CHECK(schema.find("--screenshot") != std::string::npos);
}

TEST_CASE(cli_resolves_every_alias_to_its_canonical_name) {
    constexpr std::array<AliasCase, 5> aliases{{
        {"--frame-hash", "--kr232.frame-hash", ""},
        {"--transcript", "--kr232.transcript", ""},
        {"--user", "--kr232.user", "program.kr232"},
        {"--input", "--display-input", "hello"},
        {"--inputfile", "--display-inputfile", "input.txt"},
    }};
    for (const AliasCase& alias : aliases) {
        std::array<std::string_view, 3> argv{"image.kr232", alias.alias, alias.value};
        const std::span<const std::string_view> line =
            alias.value.empty()
                ? std::span<const std::string_view>(argv.data(), 2)
                : std::span<const std::string_view>(argv.data(), 3);
        const vmcli::ParseResult parsed = parse_kr232(line);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        const vmcli::ParsedOption* option = parsed.find(alias.canonical);
        REQUIRE(option != nullptr);
        CHECK(option->deprecated);
        CHECK(option->spelling == alias.alias);
        if (!alias.value.empty()) {
            CHECK(option->value == alias.value);
        }
        REQUIRE(parsed.warnings.size() == 1);
        const std::string expected = vmcli::deprecation_warning(kr232::cli::kVm, *option);
        CHECK(parsed.warnings[0] == expected);
        CHECK(expected.find("is deprecated; use '") != std::string::npos);
        CHECK(expected.find(alias.canonical) != std::string::npos);
    }
}

TEST_CASE(cli_accepts_strict_integers) {
    // One option per value kind: address, unbounded count, bounded count.
    constexpr std::array<std::string_view, 3> names{"--base", "--max-steps", "--break-max"};
    constexpr std::array<std::string_view, 4> accepted{"0", "7", "0x10", "4294967295"};
    for (const std::string_view name : names) {
        for (const std::string_view value : accepted) {
            const std::array<std::string_view, 3> argv{"image.kr232", name, value};
            const vmcli::ParseResult parsed = parse_kr232(argv);
            REQUIRE(parsed.code == vmcli::ParseCode::Ok);
            const vmcli::ParsedOption* option = parsed.find(name);
            REQUIRE(option != nullptr);
            CHECK(option->value == value);
        }
    }
}

TEST_CASE(cli_rejects_bad_integers_with_the_contract_sentence) {
    struct Case {
        std::string_view name;
        std::string_view value;
        std::string_view reason;
    };
    constexpr std::array<Case, 8> cases{{
        {"--base", "", "expected an unsigned address"},
        {"--base", "+1", "a sign is not allowed"},
        {"--base", "-1", "a sign is not allowed"},
        {"--base", " 1", "whitespace is not allowed"},
        {"--max-steps", "1 ", "whitespace is not allowed"},
        {"--max-steps", "0x", "0x needs at least one hexadecimal digit"},
        {"--max-steps", "12z", "unexpected character 'z'"},
        {"--watch", "0xG", "unexpected character 'G'"},
    }};
    for (const Case& test : cases) {
        const std::array<std::string_view, 3> argv{"image.kr232", test.name, test.value};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        const std::string expected =
            "kr232: invalid value for '" + std::string(test.name) + "': '" +
            std::string(test.value) + "' (" + std::string(test.reason) + ")";
        CHECK(format_kr232(parsed) == expected);
    }
    // The maximum is per option, and the sentence names it.
    {
        constexpr std::array<std::string_view, 3> argv{"image.kr232", "--base", "0x100000000"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        CHECK(format_kr232(parsed) ==
              "kr232: invalid value for '--base': '0x100000000' "
              "(out of range: at most 4294967295)");
    }
    {
        constexpr std::array<std::string_view, 3> argv{
            "image.kr232", "--max-steps", "18446744073709551616"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        CHECK(format_kr232(parsed) ==
              "kr232: invalid value for '--max-steps': '18446744073709551616' "
              "(out of range: at most 18446744073709551615)");
    }
    {
        constexpr std::array<std::string_view, 3> argv{
            "image.kr232", "--break-max", "4294967296"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        CHECK(format_kr232(parsed) ==
              "kr232: invalid value for '--break-max': '4294967296' "
              "(out of range: at most 4294967295)");
    }
}

TEST_CASE(cli_names_the_fault_in_a_diagnostic) {
    {
        constexpr std::array<std::string_view, 2> argv{"image.kr232", "--bogus"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::UnknownOption);
        CHECK(format_kr232(parsed) == "kr232: unknown option '--bogus'");
    }
    {
        constexpr std::array<std::string_view, 2> argv{"image.kr232", "--max-step"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::UnknownOption);
        CHECK(parsed.error.suggestion == "--max-steps");
        CHECK(format_kr232(parsed) ==
              "kr232: unknown option '--max-step'; did you mean '--max-steps'?");
    }
    {
        constexpr std::array<std::string_view, 2> argv{"image.kr232", "--kr16.raw"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::ForeignNamespace);
        CHECK(format_kr232(parsed) ==
              "kr232: '--kr16.raw' is a kr16 option, not valid for kr232");
    }
    {
        constexpr std::array<std::string_view, 2> argv{"image.kr232", "--kr232.raw"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::UnknownOption);
        CHECK(format_kr232(parsed) == "kr232: unknown option '--kr232.raw'");
    }
    {
        constexpr std::array<std::string_view, 2> argv{"one.kr232", "two.kr232"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::UnexpectedPositional);
        CHECK(format_kr232(parsed) ==
              "kr232: unexpected argument 'two.kr232'; the image is the only "
              "positional argument");
    }
    {
        constexpr std::array<std::string_view, 0> argv{};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::MissingImage);
        CHECK(format_kr232(parsed) == "kr232: vm needs an image path");
    }
    {
        constexpr std::array<std::string_view, 2> argv{"image.kr232", "--max-steps"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::MissingValue);
        CHECK(format_kr232(parsed) ==
              "kr232: option '--max-steps' needs a value (<n>)");
    }
    {
        constexpr std::array<std::string_view, 3> argv{
            "image.kr232", "--exit-policy", "strict"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        CHECK(format_kr232(parsed) ==
              "kr232: invalid value for '--exit-policy': 'strict' "
              "(expected one of legacy|family)");
    }
}

TEST_CASE(cli_validates_the_display_options) {
    // The three display modes and the two sources are enums, so the family parser
    // owns the spelling and the diagnostic. `null` is the presenter backend's name
    // for headless and is accepted as the same mode.
    for (const std::string_view mode : {"auto", "window", "headless", "null"}) {
        const std::array<std::string_view, 3> argv{"image.kr232", "--display", mode};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        const vmcli::ParsedOption* option = parsed.find("--display");
        REQUIRE(option != nullptr);
        CHECK(option->value == mode);
    }
    for (const std::string_view source : {"auto", "framebuffer", "text"}) {
        const std::array<std::string_view, 3> argv{"image.kr232", "--display-source",
                                                  source};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        const vmcli::ParsedOption* option = parsed.find("--display-source");
        REQUIRE(option != nullptr);
        CHECK(option->value == source);
    }
    {
        const std::array<std::string_view, 2> argv{"image.kr232", "--display=wide"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        CHECK(format_kr232(parsed) ==
              "kr232: invalid value for '--display': 'wide' "
              "(expected one of auto|window|headless|null)");
    }
    {
        const std::array<std::string_view, 2> argv{"image.kr232", "--display-source=loud"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::InvalidValue);
        CHECK(format_kr232(parsed) ==
              "kr232: invalid value for '--display-source': 'loud' "
              "(expected one of auto|framebuffer|text)");
    }
}

TEST_CASE(cli_accepts_attached_display_values_and_keeps_guest_args) {
    // The family parser owns the attached `--name=value` form for a declared
    // valued option; the front end does no splitting. The guest arguments after
    // `--` are never touched.
    {
        const std::array<std::string_view, 4> argv{
            "image.kr232", "--display=window", "--display-source=text",
            "--screenshot=shot.ppm"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        REQUIRE(parsed.find("--display") != nullptr);
        CHECK(parsed.find("--display")->value == "window");
        CHECK(parsed.find("--display")->spelling == "--display");
        REQUIRE(parsed.find("--display-source") != nullptr);
        CHECK(parsed.find("--display-source")->value == "text");
        REQUIRE(parsed.find("--screenshot") != nullptr);
        CHECK(parsed.find("--screenshot")->value == "shot.ppm");
    }
    {
        const std::array<std::string_view, 3> argv{
            "image.kr232", "--", "--display=window"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        REQUIRE(parsed.guest_args.size() == 1);
        CHECK(parsed.guest_args[0] == "--display=window");
    }
    {
        // A flag written with `=` is not a value: the whole argument stays the
        // spelling and is reported as unknown, as the frozen diagnostics require.
        const std::array<std::string_view, 2> argv{"image.kr232", "--trace=on"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::UnknownOption);
        CHECK(format_kr232(parsed) == "kr232: unknown option '--trace=on'");
    }
}

TEST_CASE(cli_parses_options_before_the_image_and_stops_at_double_dash) {
    {
        // Options may precede the image; the image is the only positional.
        constexpr std::array<std::string_view, 4> argv{
            "--base", "0x08000000", "image.kr232", "--max-steps"};
        vmcli::ParseResult parsed = parse_kr232(argv);
        // The last --max-steps has no value; the point here is that the image was
        // found after the first option.
        REQUIRE(parsed.code == vmcli::ParseCode::MissingValue);
        constexpr std::array<std::string_view, 4> complete{
            "--base", "0x08000000", "image.kr232", "--trace"};
        parsed = parse_kr232(complete);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        CHECK(parsed.image == "image.kr232");
        CHECK(parsed.find("--base") != nullptr);
    }
    {
        constexpr std::array<std::string_view, 4> argv{
            "image.kr232", "--", "--help", "--bogus"};
        const vmcli::ParseResult parsed = parse_kr232(argv);
        REQUIRE(parsed.code == vmcli::ParseCode::Ok);
        REQUIRE(parsed.guest_args.size() == 2);
        CHECK(parsed.guest_args[0] == "--help");
        CHECK(parsed.guest_args[1] == "--bogus");
    }
}

TEST_CASE(cli_maps_every_stop_to_the_selected_exit_policy) {
    constexpr auto budget = kr232::cli::StopKind::Budget;
    constexpr auto trap = kr232::cli::StopKind::Trap;
    constexpr auto host = kr232::cli::StopKind::HostError;
    constexpr auto usage = kr232::cli::StopKind::Usage;
    constexpr auto clean = kr232::cli::StopKind::Clean;
    const vmcli::LegacyExitCodes& legacy = kr232::cli::kVm.legacy_exit;

    // Legacy: kr232's own table, unchanged by surface 1.
    CHECK(kr232::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, budget, 0) == 0);
    CHECK(kr232::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, trap, 0) == 1);
    CHECK(kr232::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, host, 0) == 2);
    CHECK(kr232::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, usage, 0) == 2);
    // Family: host-caused stops only; a guest status is not remapped.
    CHECK(kr232::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, budget, 0) == 124);
    CHECK(kr232::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, trap, 0) == 126);
    CHECK(kr232::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, host, 0) == 125);
    CHECK(kr232::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, usage, 0) == 125);
    CHECK(kr232::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, clean, 42) == 42);
    CHECK(kr232::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, clean, 42) == 42);
    CHECK(kr232::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, clean, 0) == 0);
}

TEST_CASE(cli_help_and_schema_are_generated_from_the_table) {
    const std::string help = vmcli::help_text(kr232::cli::kVm);
    CHECK(help.find("usage: kr232 vm <image> [options] [-- guest args]") == 0);
    CHECK(help.find("--quiet") != std::string::npos);
    CHECK(help.find("--kr232.frame-hash") != std::string::npos);
    CHECK(help.find("--frame-hash") != std::string::npos);
    // The display options are documented in the generated help with their value
    // words, so a user does not have to read the source for the accepted modes.
    CHECK(help.find("--display <auto|window|headless|null>") != std::string::npos);
    CHECK(help.find("--display-source <auto|framebuffer|text>") != std::string::npos);
    CHECK(help.find("--screenshot <path>") != std::string::npos);
    // The surface-1 defaults printed by the help are the family table's: no budget
    // (0 runs until the machine stops) and presentation in the platform window.
    CHECK(help.find("(unit: instructions; default: 0)") != std::string::npos);
    CHECK(help.find("headless/null is the null backend (default: window)") !=
          std::string::npos);
    CHECK(help.find("surface: krvm surface 1") != std::string::npos);
    CHECK(help.find('\r') == std::string::npos);

    // The defaults the front end interprets are the table's, so a changed table
    // reaches the run rather than leaving this repository on an old default.
    const vmcli::OptionSpec* steps = vmcli::find_option(kr232::cli::kVm, "--max-steps");
    REQUIRE(steps != nullptr);
    CHECK(steps->default_for(vmcli::VmId::Kr232) == "0");
    const vmcli::OptionSpec* display = vmcli::find_option(kr232::cli::kVm, "--display");
    REQUIRE(display != nullptr);
    CHECK(display->default_for(vmcli::VmId::Kr232) == "window");

    // The schema is the family document generated from the family tables: the
    // display options and `--quiet` are published there now, and the document is
    // stable between calls.
    const std::string schema = vmcli::schema_json();
    CHECK(schema.find("\"surface\": \"krvm surface 1\"") != std::string::npos);
    CHECK(schema.find("\"id\": \"kr232\"") != std::string::npos);
    CHECK(schema.find("\"unit\": \"instructions\"") != std::string::npos);
    CHECK(schema.find("--quiet") != std::string::npos);
    CHECK(schema.find("--display-source") != std::string::npos);
    CHECK(schema.back() == '\n');
    CHECK(schema == vmcli::schema_json());
}
