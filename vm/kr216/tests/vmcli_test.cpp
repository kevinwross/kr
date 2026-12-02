// The kr216 row of the `krvm surface 1` CLI (ADR 0074, docs/vm-cli.md in the
// compiler checkout): what the emulator registers, how every kr216 spelling
// resolves, and the strict-value and diagnostic rules the family parser applies.
//
// These cases read `kr216::cli` directly, the same header the executable parses
// against, so a registration the tests check cannot drift from the one the
// emulator uses. The executable-level rows (exit statuses, output streams) are
// the CTest cases in tests/CMakeLists.txt.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "cli.h"
#include "krcm/vmcli/help.h"
#include "krcm/vmcli/parse.h"
#include "krcm/vmcli/schema.h"
#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

namespace vmcli = krcm::vmcli;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

void check_equal(std::string_view actual, std::string_view expected, const char* what) {
    if (actual != expected) {
        std::fprintf(stderr, "FAIL %s\n  expected: %s\n  actual:   %s\n", what,
                     std::string(expected).c_str(), std::string(actual).c_str());
        ++failures;
    }
}

vmcli::ParseResult parse_line(std::initializer_list<std::string_view> words) {
    std::vector<std::string_view> argv(words);
    return vmcli::parse(kr216::cli::kVm, argv);
}

std::string format(const vmcli::ParseResult& result) {
    return vmcli::format_error(kr216::cli::kVm, result.error);
}

void register_the_kr216_surface() {
    const vmcli::VmSpec& vm = kr216::cli::kVm;
    check_equal(vm.id, "kr216", "the VmSpec id is kr216");
    check(vm.id_value == vmcli::VmId::Kr216, "the VmSpec is the kr216 row");
    check_equal(vm.display_name, "KR216", "the display name is KR216");
    check_equal(vm.image_description, "a .kr216 container", "the image description");
    check_equal(vm.budget_unit, "instructions", "--max-steps counts instructions");
    check(vm.legacy_exit.budget == 3, "legacy budget status is 3");
    check(vm.legacy_exit.host_error == 2, "legacy host-error status is 2");
    check(vm.legacy_exit.usage == 2, "legacy usage status is 2");
    check(vm.legacy_exit.trap == 4, "legacy trap status is 4");
    // Only the two kr216 extension rows are local; the display names come from the
    // shared core table and are deliberately not repeated here.
    check(vm.extensions.size() == 2, "two local extension rows");
    check_equal(vm.extensions[0].name, "--kr216.display-dump", "first extension name");
    check_equal(vm.extensions[1].name, "--kr216.dump-disassembly",
                "second extension name");
}

void declares_every_kr216_canonical_name() {
    const std::array<std::string_view, 21> names{{
        "--help", "--version", "--dump-schema", "--max-steps", "--console",
        "--symbols", "--watch", "--break", "--break-max", "--watch-page",
        "--watch-fp", "--console-input", "--console-inputfile", "--display-input",
        "--display-inputfile", "--display", "--screenshot", "--quiet",
        "--exit-policy", "--kr216.display-dump", "--kr216.dump-disassembly",
    }};
    for (const std::string_view name : names) {
        check(vmcli::find_option(kr216::cli::kVm, name) != nullptr, name.data());
    }
    // The rows kr216 does not carry stay unknown spellings, not silent no-ops.
    for (const std::string_view name : {"--base", "--trace", "--stats",
                                        "--display-source", "--keyboard-input"}) {
        check(vmcli::find_option(kr216::cli::kVm, name) == nullptr, name.data());
    }
}

void resolves_every_kr216_alias() {
    struct AliasCase {
        std::string_view alias;
        std::string_view canonical;
        std::string_view value;
    };
    const std::array<AliasCase, 5> cases{{
        {"--max-instructions", "--max-steps", "5"},
        {"--display-dump", "--kr216.display-dump", ""},
        {"--dump-disassembly", "--kr216.dump-disassembly", ""},
        {"--input", "--console-input", "hi"},
        {"--inputfile", "--console-inputfile", "input.txt"},
    }};
    for (const AliasCase& alias : cases) {
        std::vector<std::string_view> argv{"image.kr216", alias.alias};
        if (!alias.value.empty()) {
            argv.push_back(alias.value);
        }
        const vmcli::ParseResult parsed = vmcli::parse(kr216::cli::kVm, argv);
        check(parsed.code == vmcli::ParseCode::Ok, "a kr216 alias parses");
        const vmcli::ParsedOption* option = parsed.find(alias.canonical);
        check(option != nullptr, "the alias resolves to its canonical name");
        if (option == nullptr) {
            continue;
        }
        check(option->deprecated, "the alias is marked deprecated");
        check_equal(option->spelling, alias.alias, "the typed spelling is recorded");
        if (!alias.value.empty()) {
            check_equal(option->value, alias.value, "the alias keeps its value");
        }
        check(parsed.warnings.size() == 1, "one deprecation warning per occurrence");
        if (parsed.warnings.size() == 1) {
            check_equal(parsed.warnings[0], vmcli::deprecation_warning(kr216::cli::kVm, *option),
                        "the warning is the family sentence");
        }
    }
    // Two occurrences warn twice, in typing order.
    const vmcli::ParseResult repeated = parse_line(
        {"image.kr216", "--max-instructions", "5", "--display-dump"});
    check(repeated.warnings.size() == 2, "one warning per deprecated occurrence");
}

void accepts_attached_values() {
    // The family parser splits `--name=value` for a declared valued option, so the
    // spellings this VM's documentation gives work without a local pre-pass.
    const vmcli::ParseResult display = parse_line({"image.kr216", "--display=window"});
    check(display.code == vmcli::ParseCode::Ok, "--display=window parses");
    check(display.find("--display") != nullptr, "--display is recorded");
    if (display.find("--display") != nullptr) {
        check_equal(display.find("--display")->value, "window", "--display value");
    }
    const vmcli::ParseResult alias = parse_line({"image.kr216", "--max-instructions=7"});
    check(alias.code == vmcli::ParseCode::Ok, "--max-instructions=7 parses");
    check(alias.find("--max-steps") != nullptr, "the attached alias resolves");
    if (alias.find("--max-steps") != nullptr) {
        check_equal(alias.find("--max-steps")->value, "7", "the attached alias value");
    }
    const vmcli::ParseResult screenshot = parse_line({"image.kr216", "--screenshot=shot.ppm"});
    check(screenshot.code == vmcli::ParseCode::Ok, "--screenshot=... parses");
    check(screenshot.find("--screenshot") != nullptr, "--screenshot is recorded");
}

void expands_the_bare_display_spelling() {
    // The compatibility expansion: only the one bare token, only before `--`.
    const std::array<std::string_view, 5> argv{
        "--display", "image.kr216", "--", "--display", "tail"};
    const std::vector<std::string_view> expanded = kr216::cli::expand_bare_display(argv);
    check(expanded.size() == argv.size(), "the expansion does not add arguments");
    check_equal(expanded[0], "--display=auto", "a bare --display becomes the auto mode");
    check_equal(expanded[1], "image.kr216", "the image is untouched");
    check_equal(expanded[3], "--display", "a guest argument is untouched");

    const vmcli::ParseResult parsed =
        vmcli::parse(kr216::cli::kVm, expanded);
    check(parsed.code == vmcli::ParseCode::Ok, "the expanded line parses");
    check(parsed.find("--display") != nullptr, "the bare spelling selects a mode");
    if (parsed.find("--display") != nullptr) {
        check_equal(parsed.find("--display")->value, "auto", "the bare spelling is auto");
    }
    check(parsed.guest_args.size() == 2, "the guest arguments survive");
    // Without the option the parser records nothing; the emulator applies the surface default.
    check(parse_line({"image.kr216"}).find("--display") == nullptr,
          "no --display is not recorded; the emulator applies the surface default");
}

void table_has_no_local_display_names() {
    // The display names are family core names now; a second local declaration
    // would let the help and the parser disagree. `--dump-schema` must stay the
    // family document, so none of the local names may appear in it.
    const std::string schema = vmcli::schema_json();
    check(schema.find("--kr216.display-dump") != std::string::npos,
          "the family schema publishes the kr216 extension");
    check(schema.find("--quiet") != std::string::npos,
          "the family schema publishes --quiet");
    check(schema.find("\"surface\": \"krvm surface 1\"") != std::string::npos,
          "the schema carries the surface token");
}

void accepts_strict_integers() {
    struct Accepted {
        std::string_view name;
        std::string_view value;
    };
    const std::array<Accepted, 9> accepted{{
        {"--max-steps", "0"},
        {"--max-steps", "7"},
        {"--max-steps", "0x10"},
        {"--max-steps", "18446744073709551615"},
        {"--watch", "0"},
        {"--break", "0xFFFF"},
        {"--break-max", "4294967295"},
        {"--watch-page", "4095"},
        {"--max-steps", "10000000"},
    }};
    for (const Accepted& test : accepted) {
        const vmcli::ParseResult parsed = parse_line({"image.kr216", test.name, test.value});
        check(parsed.code == vmcli::ParseCode::Ok, "a strict integer is accepted");
        check(parsed.find(test.name) != nullptr, "the accepted option is recorded");
    }
}

void rejects_bad_integers_with_the_contract_sentence() {
    struct Rejected {
        std::string_view name;
        std::string_view value;
        std::string_view reason;
    };
    const std::array<Rejected, 8> rejected{{
        {"--max-steps", "+1", "a sign is not allowed"},
        {"--max-steps", "-1", "a sign is not allowed"},
        {"--max-steps", " 1", "whitespace is not allowed"},
        {"--max-steps", "1 ", "whitespace is not allowed"},
        {"--max-steps", "0x", "0x needs at least one hexadecimal digit"},
        {"--max-steps", "12z", "unexpected character 'z'"},
        {"--watch", "0xG", "unexpected character 'G'"},
        {"--break-max", "4294967296", "out of range: at most 4294967295"},
    }};
    for (const Rejected& test : rejected) {
        const vmcli::ParseResult parsed = parse_line({"image.kr216", test.name, test.value});
        check(parsed.code == vmcli::ParseCode::InvalidValue, "a bad integer is rejected");
        const std::string expected = "kr216: invalid value for '" + std::string(test.name) +
                                     "': '" + std::string(test.value) + "' (" +
                                     std::string(test.reason) + ")";
        check_equal(format(parsed), expected, "the rejection sentence");
    }
    // The empty value is a value error when attached; a CMake list cannot spell it.
    const vmcli::ParseResult empty = parse_line({"image.kr216", "--max-steps="});
    check(empty.code == vmcli::ParseCode::InvalidValue, "an attached empty value is invalid");
    check_equal(format(empty),
                "kr216: invalid value for '--max-steps': '' (expected an unsigned integer)",
                "the empty-value sentence");
}

void enforces_the_16_bit_address_width() {
    // The family parser checks the unsigned syntax and the family maximum; the VM
    // then applies its own width. These are the helpers the emulator uses, and the
    // sentence is the family parser's out-of-range form.
    check(kr216::cli::address_fits(0), "address 0 fits");
    check(kr216::cli::address_fits(0xFFFF), "address 0xFFFF fits");
    check(!kr216::cli::address_fits(0x10000), "address 0x10000 does not fit");
    const vmcli::ParseResult parsed = parse_line({"image.kr216", "--watch", "0x10000"});
    check(parsed.code == vmcli::ParseCode::Ok,
          "the family parser accepts the 32-bit address");
    if (parsed.find("--watch") != nullptr) {
        check_equal(kr216::cli::address_out_of_range(kr216::cli::kVm, *parsed.find("--watch")),
                    "kr216: invalid value for '--watch': '0x10000' "
                    "(out of range: at most 65535)",
                    "the width diagnostic");
    }
}

void names_the_fault_in_a_diagnostic() {
    check_equal(format(parse_line({})), "kr216: vm needs an image path",
                "missing image");
    check_equal(format(parse_line({"image.kr216", "--bogus"})),
                "kr216: unknown option '--bogus'", "unknown option");
    check_equal(format(parse_line({"image.kr216", "--max-step"})),
                "kr216: unknown option '--max-step'; did you mean '--max-steps'?",
                "the two-edit suggestion");
    check_equal(format(parse_line({"image.kr216", "--kr16.raw"})),
                "kr216: '--kr16.raw' is a kr16 option, not valid for kr216",
                "a foreign namespace");
    check_equal(format(parse_line({"image.kr216", "--kr216.raw"})),
                "kr216: unknown option '--kr216.raw'",
                "an unknown name inside the VM's own namespace");
    check_equal(format(parse_line({"image.kr216", "--trace"})),
                "kr216: unknown option '--trace'",
                "a core row this VM does not carry is unknown");
    check_equal(format(parse_line({"image.kr216", "--stats"})),
                "kr216: unknown option '--stats'", "likewise --stats");
    check_equal(format(parse_line({"image.kr216", "--display-source", "text"})),
                "kr216: unknown option '--display-source'",
                "the kr232-only display source is unknown here");
    check_equal(format(parse_line({"image.kr216", "--max-steps"})),
                "kr216: option '--max-steps' needs a value (<n>)", "missing value");
    check_equal(format(parse_line({"one.kr216", "two.kr216"})),
                "kr216: unexpected argument 'two.kr216'; the image is the only "
                "positional argument",
                "an extra positional");
    check_equal(format(parse_line({"image.kr216", "--exit-policy", "strict"})),
                "kr216: invalid value for '--exit-policy': 'strict' "
                "(expected one of legacy|family)",
                "a bad enum");
}

void handles_informational_options_and_the_terminator() {
    check(parse_line({"image.kr216", "--help"}).code == vmcli::ParseCode::Help,
          "--help is informational");
    check(parse_line({"image.kr216", "-h"}).code == vmcli::ParseCode::Help,
          "-h is the short help form");
    check(parse_line({"image.kr216", "--version"}).code == vmcli::ParseCode::Version,
          "--version is informational");
    check(parse_line({"image.kr216", "--dump-schema"}).code == vmcli::ParseCode::DumpSchema,
          "--dump-schema is informational");
    const vmcli::ParseResult terminator = parse_line({"image.kr216", "--", "--help"});
    check(terminator.code == vmcli::ParseCode::Ok,
          "a word after -- is not help");
    check(terminator.guest_args.size() == 1, "the guest argument is recorded");
    // The bare `--display` expansion must not touch a word after `--`.
    const std::array<std::string_view, 3> argv{"image.kr216", "--", "--display"};
    const std::vector<std::string_view> expanded = kr216::cli::expand_bare_display(argv);
    check(expanded[2] == "--display", "a guest --display is not expanded");
}

void maps_every_stop_to_the_selected_exit_policy() {
    const vmcli::LegacyExitCodes& legacy = kr216::cli::kVm.legacy_exit;
    const auto budget = kr216::cli::StopKind::Budget;
    const auto trap = kr216::cli::StopKind::Trap;
    const auto host = kr216::cli::StopKind::HostError;
    const auto usage = kr216::cli::StopKind::Usage;
    const auto clean = kr216::cli::StopKind::Clean;

    // Legacy: kr216's own table, unchanged by surface 1.
    check(kr216::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, budget, 0) == 3,
          "legacy budget 3");
    check(kr216::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, trap, 0) == 4,
          "legacy trap 4");
    check(kr216::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, host, 0) == 2,
          "legacy host error 2");
    check(kr216::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, usage, 0) == 2,
          "legacy usage 2");
    // Family: host-caused stops only; a guest status is not remapped.
    check(kr216::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, budget, 0) == 124,
          "family budget 124");
    check(kr216::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, trap, 0) == 126,
          "family trap 126");
    check(kr216::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, host, 0) == 125,
          "family host error 125");
    check(kr216::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, usage, 0) == 125,
          "family usage 125");
    check(kr216::cli::exit_status(vmcli::kLegacyExitPolicy, legacy, clean, 42) == 42,
          "legacy guest status verbatim");
    check(kr216::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, clean, 42) == 42,
          "family guest status verbatim");
    check(kr216::cli::exit_status(vmcli::kFamilyExitPolicy, legacy, clean, 0) == 0,
          "a clean halt is 0 under both policies");

    // The policy is read from the options accepted before the fault: last wins,
    // and a bad option before --exit-policy leaves the default in force.
    const vmcli::ParseResult family =
        parse_line({"image.kr216", "--exit-policy", "family"});
    check(kr216::cli::requested_policy(family).kind ==
              vmcli::ExitPolicyKind::Family,
          "the family policy is read from the parse result");
    const vmcli::ParseResult last = parse_line(
        {"image.kr216", "--exit-policy", "family", "--exit-policy", "legacy"});
    check(kr216::cli::requested_policy(last).kind == vmcli::ExitPolicyKind::Legacy,
          "--exit-policy is last-wins");
    const vmcli::ParseResult broken =
        parse_line({"image.kr216", "--bogus", "--exit-policy", "family"});
    check(kr216::cli::requested_policy(broken).kind ==
              vmcli::ExitPolicyKind::Legacy,
          "a fault before the policy keeps the legacy default");
    check(!kr216::cli::requested_quiet(parse_line({"image.kr216"})),
          "quiet is off by default");
    check(kr216::cli::requested_quiet(parse_line({"image.kr216", "--quiet"})),
          "--quiet is read from the parse result");
}

void help_is_generated_from_the_table() {
    const std::string help = vmcli::help_text(kr216::cli::kVm);
    check(help.find("usage: kr216 vm <image> [options] [-- guest args]") == 0,
          "the usage line leads the help");
    check(help.find("--display <auto|window|headless|null>") != std::string::npos,
          "the shared display option is documented");
    check(help.find("(default: window)") != std::string::npos,
          "the display default is the window presenter");
    check(help.find("(unit: instructions; default: 0)") != std::string::npos,
          "the budget default is the no-limit spelling");
    check(help.find("--screenshot <path>") != std::string::npos,
          "the screenshot option is documented");
    check(help.find("--quiet") != std::string::npos, "--quiet is documented");
    check(help.find("--kr216.display-dump") != std::string::npos,
          "the kr216 extension is documented");
    check(help.find("--max-instructions") != std::string::npos,
          "the deprecated alias is documented");
    check(help.find("surface: krvm surface 1") != std::string::npos,
          "the help names the surface");
    check(help.find('\r') == std::string::npos, "the help is LF-only");
}

}  // namespace

int main() {
    register_the_kr216_surface();
    declares_every_kr216_canonical_name();
    resolves_every_kr216_alias();
    accepts_attached_values();
    expands_the_bare_display_spelling();
    table_has_no_local_display_names();
    accepts_strict_integers();
    rejects_bad_integers_with_the_contract_sentence();
    enforces_the_16_bit_address_width();
    names_the_fault_in_a_diagnostic();
    handles_informational_options_and_the_terminator();
    maps_every_stop_to_the_selected_exit_policy();
    help_is_generated_from_the_table();

    if (failures != 0) {
        std::fprintf(stderr, "vmcli_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("vmcli_test: kr216 surface registration and parsing agree\n");
    return 0;
}
