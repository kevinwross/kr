#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

#include "doctest.h"
#include "krcm/vmcli/help.h"
#include "krcm/vmcli/parse.h"
#include "krcm/vmcli/schema.h"
#include "krcm/vmcli/spec.h"
#include "krcm/vmcli/version.h"

namespace {

using krcm::vmcli::AliasSpec;
using krcm::vmcli::OptionClass;
using krcm::vmcli::OptionSpec;
using krcm::vmcli::ParseCode;
using krcm::vmcli::ParseResult;
using krcm::vmcli::VmId;
using krcm::vmcli::VmSpec;

[[nodiscard]] const VmSpec& vm_by_id(std::string_view id) {
    for (const VmSpec& vm : krcm::vmcli::kVms) {
        if (vm.id == id) {
            return vm;
        }
    }
    return krcm::vmcli::kVms[0];
}

[[nodiscard]] std::string read_fixture(const char* relative) {
    const std::string path = std::string(KRC_SOURCE_DIR) + "/" + relative;
    std::ifstream file(path, std::ios::binary);
    REQUIRE_MESSAGE(file.good(), "cannot open fixture: " << path);
    return std::string(std::istreambuf_iterator<char>(file),
                       std::istreambuf_iterator<char>());
}

// A two-row extension table for the synthetic spec, so the help golden covers a
// flag and a valued extension without depending on any real VM's table.
constexpr std::array<OptionSpec, 2> kSyntheticExtensions{{
    krcm::vmcli::option("--synth.alpha", OptionClass::Extension,
                       krcm::vmcli::kFlagValue, krcm::vmcli::kVmKr32, "enable alpha"),
    krcm::vmcli::option("--synth.beta", OptionClass::Extension,
                       krcm::vmcli::kCountValue, krcm::vmcli::kVmKr32, "beta count",
                       krcm::vmcli::defaults("7")),
}};

constexpr VmSpec kSyntheticVm = krcm::vmcli::make_vm(
    "synth", "SYNTH", "a .synth image", VmId::Kr32, "ticks", kSyntheticExtensions,
    krcm::vmcli::legacy_exit_codes(9, 9, 2, 9, "synthetic"));

// The generated help for kSyntheticVm with no aliases. The golden is the whole
// text: a column change or an added option is a visible, reviewed diff.
constexpr std::string_view kSyntheticHelpGolden = R"(usage: synth vm <image> [options] [-- guest args]

Run a SYNTH image (a .synth image).

Common options:
  -h, --help                    print the generated help and exit
  --version                     print the version tuple and exit
  --dump-schema                 print the surface-1 schema document and exit
  --base <addr>                 load a flat image at this address (default: 0x10000)
  --max-steps <n>               stop after this many units; 0 means no limit (unit: ticks; default: 0)
  --console                     use stdin and stdout as the guest console and stop at end of input
  --symbols <path>              label a trap report from a `krc --dump-symbols` listing
  --trace                       print an instruction trace
  --stats                       print the execution totals when the run stops
  --watch <addr>                report every write to a word at this address
  --break <addr>                dump state when the PC reaches this address
  --break-max <n>               stop after this many --break hits (default: 1)
  --watch-page <addr>           report every write inside the page containing this address
  --watch-fp                    report every frame-pointer change
  --console-input <text>        queue text on the console input device
  --console-inputfile <path>    queue a file's bytes on the console input device
  --quiet                       suppress deprecation warnings on stderr
  --exit-policy <legacy|family> choose the exit-status policy; legacy is the default (default: legacy)

synth options:
  --synth.alpha                 enable alpha
  --synth.beta <n>              beta count (default: 7)

Aliases (deprecated; removed at next major release):
  (none)

surface: krvm surface 1
)";

}  // namespace

TEST_CASE("vmcli: the surface token is the frozen contract") {
    CHECK(krcm::vmcli::kSurface == "krvm surface 1");
    CHECK(krcm::vmcli::kSurfaceVersion == 1);
    CHECK(krcm::vmcli::kSchemaDocument == "krvm-surface-1");
    CHECK(krcm::vmcli::kSchemaVersion == 1);
    CHECK(krcm::vmcli::kAliasRemoval == "next major release");
    CHECK(krcm::vmcli::versionText() == "krvm surface 1 (schema 1)");
    CHECK(krcm::vmcli::kVms.size() == 4);
    // The core table publishes 25 canonical names: the 21 rows of the frozen
    // surface plus the four promoted display names (ADR 0074). The display names
    // are canonical with no legacy spelling, so the 49-row map is unchanged.
    CHECK(krcm::vmcli::kCoreOptions.size() == 25);
}

TEST_CASE("vmcli: the 49 spellings each resolve to exactly one surface-1 name") {
    using krcm::vmcli::find_option;
    using krcm::vmcli::kSpellings;

    CHECK(kSpellings.size() == 49);

    std::size_t deprecated = 0;
    for (const AliasSpec& row : kSpellings) {
        CAPTURE(row.spelling);
        CHECK_FALSE(row.spelling.empty());
        CHECK_FALSE(row.canonical.empty());
        if (row.deprecated()) {
            ++deprecated;
        }
        std::size_t targets = 0;
        for (const VmSpec& vm : krcm::vmcli::kVms) {
            const std::string_view target = row.target_for(vm.id_value);
            if ((row.vms & krcm::vmcli::vm_bit(vm.id_value)) == 0) {
                CHECK(target.empty());
                continue;
            }
            // The row maps to exactly one declared name on every VM it covers.
            REQUIRE_FALSE(target.empty());
            CHECK(find_option(vm, target) != nullptr);
            ++targets;
            if (target.rfind("--", 0) == 0 && target.find('.') != std::string_view::npos) {
                const std::string own_prefix = "--" + std::string(vm.id) + ".";
                CAPTURE(target);
                CHECK(target.rfind(own_prefix, 0) == 0);
            }
            const krcm::vmcli::ResolvedOption resolved =
                krcm::vmcli::resolve(vm, row.spelling);
            CHECK(resolved.found());
            CHECK(resolved.canonical == target);
            CHECK(resolved.deprecated == row.deprecated());
        }
        CHECK(targets >= 1);
    }
    CHECK(deprecated == 33);
}

TEST_CASE("vmcli: --trace and --stats exclude kr216, which carries neither") {
    using krcm::vmcli::find_option;

    // kr216 is the only VM that never accepted either name, so the core table
    // must not publish them for it: an adopting parser would accept options the
    // machine does not implement.
    constexpr std::array<std::string_view, 3> carrying{"kr32", "kr16", "kr232"};
    for (const std::string_view id : carrying) {
        CAPTURE(id);
        CHECK(find_option(vm_by_id(id), "--trace") != nullptr);
        CHECK(find_option(vm_by_id(id), "--stats") != nullptr);
    }
    CHECK(find_option(vm_by_id("kr216"), "--trace") == nullptr);
    CHECK(find_option(vm_by_id("kr216"), "--stats") == nullptr);

    // The 49-spelling map keeps recording what the pre-adoption binaries accept:
    // kr32, kr16 and kr232 for --trace; kr32 and kr16 for --stats.
    for (const AliasSpec& row : krcm::vmcli::kSpellings) {
        if (row.spelling == "--trace") {
            CHECK(row.vms == (krcm::vmcli::kVmKr32 | krcm::vmcli::kVmKr16 |
                              krcm::vmcli::kVmKr232));
        }
        if (row.spelling == "--stats") {
            CHECK(row.vms == (krcm::vmcli::kVmKr32 | krcm::vmcli::kVmKr16));
        }
    }
    CHECK(krcm::vmcli::help_text(vm_by_id("kr216")).find("--trace") == std::string::npos);
    CHECK(krcm::vmcli::help_text(vm_by_id("kr216")).find("--stats") == std::string::npos);
}

TEST_CASE("vmcli: the display options are declared per VM and validate values") {
    using krcm::vmcli::find_option;
    using krcm::vmcli::format_error;
    using krcm::vmcli::parse;

    const VmSpec& kr32 = vm_by_id("kr32");
    const VmSpec& kr16 = vm_by_id("kr16");
    const VmSpec& kr216 = vm_by_id("kr216");
    const VmSpec& kr232 = vm_by_id("kr232");

    // Per-VM support: kr232 presents a committed framebuffer or a terminal,
    // kr216 a terminal only, and kr32/kr16 keep their own commands for now.
    const OptionSpec* display = find_option(kr232, "--display");
    REQUIRE(display != nullptr);
    CHECK(display->supports(VmId::Kr232));
    CHECK(display->supports(VmId::Kr216));
    CHECK_FALSE(display->supports(VmId::Kr32));
    CHECK_FALSE(display->supports(VmId::Kr16));
    CHECK(display->value.takes_value());
    CHECK(display->value.enum_values == "auto|window|headless|null");
    // Presentation is on by default: omitting `--display` opens a platform
    // window, and a headless caller opts out with `--display=null`.
    CHECK(display->default_for(VmId::Kr232) == "window");
    CHECK(display->default_for(VmId::Kr216) == "window");

    // The budget default is "no limit" on every VM, whatever its unit.
    const OptionSpec* budget = find_option(kr32, "--max-steps");
    REQUIRE(budget != nullptr);
    for (const VmSpec& vm : krcm::vmcli::kVms) {
        CAPTURE(vm.id);
        CHECK(budget->default_for(vm.id_value) == "0");
    }

    const OptionSpec* source = find_option(kr232, "--display-source");
    REQUIRE(source != nullptr);
    CHECK(source->supports(VmId::Kr232));
    CHECK_FALSE(source->supports(VmId::Kr216));
    CHECK(source->value.enum_values == "auto|framebuffer|text");
    CHECK(source->default_for(VmId::Kr232) == "auto");

    const OptionSpec* screenshot = find_option(kr216, "--screenshot");
    REQUIRE(screenshot != nullptr);
    CHECK(screenshot->supports(VmId::Kr216));
    CHECK(screenshot->supports(VmId::Kr232));
    CHECK_FALSE(screenshot->supports(VmId::Kr32));

    // `--quiet` is the common warning-suppression switch, so every VM carries it.
    const OptionSpec* quiet = find_option(kr16, "--quiet");
    REQUIRE(quiet != nullptr);
    for (const VmSpec& vm : krcm::vmcli::kVms) {
        CAPTURE(vm.id);
        CHECK(quiet->supports(vm.id_value));
    }

    // The promoted names are canonical and have no legacy spelling, so they stay
    // outside the 49-row map.
    for (const AliasSpec& row : krcm::vmcli::kSpellings) {
        CHECK(row.spelling != "--display");
        CHECK(row.spelling != "--display-source");
        CHECK(row.spelling != "--screenshot");
        CHECK(row.spelling != "--quiet");
    }

    constexpr std::array<std::string_view, 4> modes{
        "auto", "window", "headless", "null"};
    for (const std::string_view mode : modes) {
        CAPTURE(mode);
        const std::array<std::string_view, 3> line{"image.kr232", "--display", mode};
        const ParseResult parsed = parse(kr232, line);
        REQUIRE(parsed.code == ParseCode::Ok);
        REQUIRE(parsed.find("--display") != nullptr);
        CHECK(parsed.find("--display")->value == mode);
    }

    constexpr std::array<std::string_view, 3> bad_display{
        "image.kr232", "--display", "strict"};
    const ParseResult invalid = parse(kr232, bad_display);
    CHECK(invalid.code == ParseCode::InvalidValue);
    CHECK(format_error(kr232, invalid.error) ==
          "kr232: invalid value for '--display': 'strict' (expected one of "
          "auto|window|headless|null)");

    constexpr std::array<std::string_view, 3> bad_source{
        "image.kr232", "--display-source", "loud"};
    const ParseResult bad_source_result = parse(kr232, bad_source);
    CHECK(bad_source_result.code == ParseCode::InvalidValue);
    CHECK(format_error(kr232, bad_source_result.error) ==
          "kr232: invalid value for '--display-source': 'loud' (expected one of "
          "auto|framebuffer|text)");

    // A VM without the second display device does not declare the source option.
    constexpr std::array<std::string_view, 3> unsupported{
        "image.kr216", "--display-source", "text"};
    CHECK(parse(kr216, unsupported).code == ParseCode::UnknownOption);

    constexpr std::array<std::string_view, 2> empty_screenshot{
        "image.kr232", "--screenshot="};
    const ParseResult screenshot_result = parse(kr232, empty_screenshot);
    CHECK(screenshot_result.code == ParseCode::InvalidValue);
    CHECK(format_error(kr232, screenshot_result.error) ==
          "kr232: invalid value for '--screenshot': '' (expected a non-empty path)");

    // A flag takes no value, attached or separate.
    constexpr std::array<std::string_view, 2> quiet_line{"image.kr232", "--quiet"};
    const ParseResult quiet_result = parse(kr232, quiet_line);
    REQUIRE(quiet_result.code == ParseCode::Ok);
    REQUIRE(quiet_result.find("--quiet") != nullptr);
    CHECK(quiet_result.find("--quiet")->value.empty());
    CHECK(quiet_result.warnings.empty());
    for (const VmSpec& vm : krcm::vmcli::kVms) {
        CAPTURE(vm.id);
        const std::array<std::string_view, 2> line{"image", "--quiet"};
        CHECK(parse(vm, line).code == ParseCode::Ok);
    }
    constexpr std::array<std::string_view, 2> quiet_attached{
        "image.kr232", "--quiet=1"};
    CHECK(parse(kr232, quiet_attached).code == ParseCode::UnknownOption);

    // The generated help publishes the names on the VMs that carry them, with the
    // surface-1 defaults: `--display` presents in a window unless told otherwise,
    // and `--max-steps` has no limit on every VM.
    const std::string kr232_help = krcm::vmcli::help_text(kr232);
    CHECK(kr232_help.find("--display <auto|window|headless|null>") != std::string::npos);
    CHECK(kr232_help.find("headless/null is the null backend (default: window)") !=
          std::string::npos);
    CHECK(kr232_help.find("--display-source <auto|framebuffer|text>") !=
          std::string::npos);
    CHECK(kr232_help.find("--screenshot <path>") != std::string::npos);
    CHECK(kr232_help.find("(unit: instructions; default: 0)") != std::string::npos);
    CHECK(kr232_help.find("--quiet") != std::string::npos);
    const std::string kr216_help = krcm::vmcli::help_text(kr216);
    CHECK(kr216_help.find("--display <auto|window|headless|null>") != std::string::npos);
    CHECK(kr216_help.find("(default: window)") != std::string::npos);
    CHECK(kr216_help.find("(unit: instructions; default: 0)") != std::string::npos);
    CHECK(kr216_help.find("--display-source") == std::string::npos);
    const std::string kr32_help = krcm::vmcli::help_text(kr32);
    CHECK(kr32_help.find("--display <") == std::string::npos);
    CHECK(kr32_help.find("(unit: instructions; default: 0)") != std::string::npos);
    CHECK(kr32_help.find("--quiet") != std::string::npos);
    const std::string kr16_help = krcm::vmcli::help_text(kr16);
    CHECK(kr16_help.find("(unit: cycles; default: 0)") != std::string::npos);
}

TEST_CASE("vmcli: a valued option accepts its value attached with =") {
    using krcm::vmcli::format_error;
    using krcm::vmcli::parse;

    const VmSpec& kr232 = vm_by_id("kr232");
    const VmSpec& kr216 = vm_by_id("kr216");

    constexpr std::array<std::string_view, 2> attached{"image.kr232", "--display=window"};
    const ParseResult attached_result = parse(kr232, attached);
    REQUIRE(attached_result.code == ParseCode::Ok);
    REQUIRE(attached_result.find("--display") != nullptr);
    CHECK(attached_result.find("--display")->value == "window");
    CHECK(attached_result.find("--display")->spelling == "--display");

    // The separate form records the same option and value.
    constexpr std::array<std::string_view, 3> separate{
        "image.kr232", "--display", "window"};
    const ParseResult separate_result = parse(kr232, separate);
    REQUIRE(separate_result.code == ParseCode::Ok);
    REQUIRE(separate_result.find("--display") != nullptr);
    CHECK(separate_result.find("--display")->value == "window");

    // A deprecated alias accepts the attached form and still warns once.
    constexpr std::array<std::string_view, 2> alias{"image.kr216", "--max-instructions=5"};
    const ParseResult alias_result = parse(kr216, alias);
    REQUIRE(alias_result.code == ParseCode::Ok);
    REQUIRE(alias_result.find("--max-steps") != nullptr);
    CHECK(alias_result.find("--max-steps")->value == "5");
    CHECK(alias_result.find("--max-steps")->spelling == "--max-instructions");
    REQUIRE(alias_result.warnings.size() == 1);
    CHECK(alias_result.warnings[0] ==
          "kr216: '--max-instructions' is deprecated; use '--max-steps' (removed at "
          "next major release)");

    // An attached empty value is a value error, not a missing one.
    constexpr std::array<std::string_view, 2> empty{"image.kr232", "--max-steps="};
    const ParseResult empty_result = parse(kr232, empty);
    CHECK(empty_result.code == ParseCode::InvalidValue);
    CHECK(format_error(kr232, empty_result.error) ==
          "kr232: invalid value for '--max-steps': '' (expected an unsigned integer)");

    // After `--`, an attached-looking word is a guest argument.
    constexpr std::array<std::string_view, 3> guest{"image.kr232", "--", "--display=window"};
    const ParseResult guest_result = parse(kr232, guest);
    REQUIRE(guest_result.code == ParseCode::Ok);
    REQUIRE(guest_result.guest_args.size() == 1);
    CHECK(guest_result.guest_args[0] == "--display=window");
}

TEST_CASE("vmcli: strict numeric validation accepts and rejects") {
    using krcm::vmcli::NumberStatus;
    using krcm::vmcli::parse_unsigned;
    using krcm::vmcli::parse_value;

    CHECK(parse_unsigned("0", 100).status == NumberStatus::Ok);
    CHECK(parse_unsigned("0", 100).value == 0);
    CHECK(parse_unsigned("100", 100).status == NumberStatus::Ok);
    CHECK(parse_unsigned("100", 100).value == 100);
    CHECK(parse_unsigned("0x10", 255).value == 16);
    CHECK(parse_unsigned("18446744073709551615", 0xFFFF'FFFF'FFFF'FFFFull).status ==
          NumberStatus::Ok);

    // The rejection table: empty, sign, hexadecimal without digits, trailing
    // junk, whitespace, and an out-of-range value.
    CHECK(parse_unsigned("", 100).status == NumberStatus::Empty);
    CHECK(parse_unsigned("+1", 100).status == NumberStatus::Sign);
    CHECK(parse_unsigned("-1", 100).status == NumberStatus::Sign);
    CHECK(parse_unsigned("0x", 100).status == NumberStatus::MissingDigits);
    CHECK(parse_unsigned("0xG", 100).status == NumberStatus::TrailingJunk);
    CHECK(parse_unsigned("0xG", 100).position == 2);
    CHECK(parse_unsigned("12z", 100).status == NumberStatus::TrailingJunk);
    CHECK(parse_unsigned("12z", 100).position == 2);
    CHECK(parse_unsigned(" 1", 100).status == NumberStatus::Whitespace);
    CHECK(parse_unsigned("1 ", 100).status == NumberStatus::Whitespace);
    CHECK(parse_unsigned("101", 100).status == NumberStatus::OutOfRange);
    CHECK(parse_unsigned("0x100", 255).status == NumberStatus::OutOfRange);
    CHECK(parse_unsigned("18446744073709551616", 0xFFFF'FFFF'FFFF'FFFFull).status ==
          NumberStatus::OutOfRange);

    // The value specs apply the same rules and their own maximum.
    CHECK(parse_value(krcm::vmcli::kAddressValue, "0x10000").status == NumberStatus::Ok);
    CHECK(parse_value(krcm::vmcli::kAddressValue, "").status == NumberStatus::Empty);
    CHECK(parse_value(krcm::vmcli::kAddressValue, "0x100000000").status ==
          NumberStatus::OutOfRange);
    CHECK(parse_value(krcm::vmcli::kSuffixedSizeValue, "0").value == 0);
    CHECK(parse_value(krcm::vmcli::kSuffixedSizeValue, "5M").value == 5u * 1024u * 1024u);
    CHECK(parse_value(krcm::vmcli::kSuffixedSizeValue, "1G").value == 1024ull * 1024ull * 1024ull);
    CHECK(parse_value(krcm::vmcli::kSuffixedSizeValue, "1T").status ==
          NumberStatus::TrailingJunk);
    CHECK(parse_value(krcm::vmcli::kTextValue, "").status == NumberStatus::Empty);
    CHECK(parse_value(krcm::vmcli::kTextValue, "x").status == NumberStatus::Ok);
}

TEST_CASE("vmcli: the suggestion threshold is two edits") {
    using krcm::vmcli::edit_distance;
    using krcm::vmcli::kSuggestionThreshold;
    using krcm::vmcli::suggest;

    constexpr std::array<std::string_view, 3> candidates{
        "--max-steps", "--base", "--console"};

    CHECK(kSuggestionThreshold == 2);
    CHECK(edit_distance("--max-step", "--max-steps") == 1);
    CHECK(edit_distance("", "--base") == 6);
    CHECK(edit_distance("--mix-steXs", "--max-steps") == 2);
    CHECK(edit_distance("--mix-stXXs", "--max-steps") == 3);
    CHECK(suggest("--max-step", candidates) == "--max-steps");
    CHECK(suggest("--mix-steXs", candidates) == "--max-steps");   // two edits: accepted
    CHECK(suggest("--mix-stXXs", candidates).empty());            // three edits: silent
    CHECK(suggest("--zzzzzzz", candidates).empty());
    CHECK(suggest("--base", candidates).empty());  // an exact match is not a typo
    CHECK(suggest("--x", candidates).empty());     // shorter than the threshold
    CHECK(suggest("--max-step", std::span<const std::string_view>{}).empty());
}

TEST_CASE("vmcli: a foreign namespace is a named error") {
    using krcm::vmcli::format_error;
    using krcm::vmcli::parse;

    const VmSpec& kr32 = vm_by_id("kr32");
    constexpr std::array<std::string_view, 2> foreign{"image.kr32", "--kr16.raw"};
    const ParseResult result = parse(kr32, foreign);
    CHECK(result.code == ParseCode::ForeignNamespace);
    CHECK(result.error.foreign_vm == "kr16");
    CHECK(format_error(kr32, result.error) ==
          "kr32: '--kr16.raw' is a kr16 option, not valid for kr32");

    // The namespace is foreign even when the other VM does not declare the name.
    constexpr std::array<std::string_view, 2> fake{"image.kr32", "--kr16.bogus"};
    CHECK(parse(kr32, fake).code == ParseCode::ForeignNamespace);

    // An unknown name inside the VM's own namespace stays an unknown option.
    constexpr std::array<std::string_view, 2> own{"image.kr32", "--kr32.raw"};
    const ParseResult own_result = parse(kr32, own);
    CHECK(own_result.code == ParseCode::UnknownOption);

    // A namespace that does not exist is an unknown option, not a foreign one.
    constexpr std::array<std::string_view, 2> invented{"image.kr32", "--kr99.raw"};
    CHECK(parse(kr32, invented).code == ParseCode::UnknownOption);
}

TEST_CASE("vmcli: the parser resolves aliases, values and guest arguments") {
    using krcm::vmcli::format_error;
    using krcm::vmcli::parse;
    using krcm::vmcli::deprecation_warning;

    const VmSpec& kr32 = vm_by_id("kr32");
    const VmSpec& kr216 = vm_by_id("kr216");
    const VmSpec& kr16 = vm_by_id("kr16");

    constexpr std::array<std::string_view, 8> full{
        "image.kr32", "--max-steps", "5", "--kr32.arg", "x", "--", "--help", "tail"};
    const ParseResult parsed = parse(kr32, full);
    REQUIRE(parsed.code == ParseCode::Ok);
    CHECK(parsed.image == "image.kr32");
    REQUIRE(parsed.find("--max-steps") != nullptr);
    CHECK(parsed.find("--max-steps")->value == "5");
    REQUIRE(parsed.find("--kr32.arg") != nullptr);
    CHECK(parsed.find("--kr32.arg")->value == "x");
    REQUIRE(parsed.guest_args.size() == 2);
    CHECK(parsed.guest_args[0] == "--help");
    CHECK(parsed.guest_args[1] == "tail");
    CHECK(parsed.warnings.empty());

    // A deprecated spelling maps to the canonical name and warns once.
    constexpr std::array<std::string_view, 3> old_budget{
        "image.kr216", "--max-instructions", "5"};
    const ParseResult deprecated = parse(kr216, old_budget);
    REQUIRE(deprecated.code == ParseCode::Ok);
    REQUIRE(deprecated.find("--max-steps") != nullptr);
    CHECK(deprecated.find("--max-steps")->value == "5");
    CHECK(deprecated.find("--max-steps")->deprecated);
    REQUIRE(deprecated.warnings.size() == 1);
    const std::string expected_warning =
        "kr216: '--max-instructions' is deprecated; use '--max-steps' (removed at next major release)";
    CHECK(deprecated.warnings[0] == expected_warning);
    CHECK(deprecation_warning(kr216, *deprecated.find("--max-steps")) == expected_warning);

    // The three --input meanings are resolved per VM.
    constexpr std::array<std::string_view, 3> kr32_input{"image.kr32", "--input", "hi"};
    REQUIRE(parse(kr32, kr32_input).find("--console-input") != nullptr);
    constexpr std::array<std::string_view, 3> kr232_input{"image.kr232", "--input", "hi"};
    REQUIRE(parse(vm_by_id("kr232"), kr232_input).find("--display-input") != nullptr);
    constexpr std::array<std::string_view, 3> kr16_input{"image.kr16", "--input", "keys.txt"};
    REQUIRE(parse(kr16, kr16_input).find("--keyboard-inputfile") != nullptr);

    // The budget unit stays per-VM while the spelling is common.
    CHECK(kr16.budget_unit == "cycles");
    CHECK(kr32.budget_unit == "instructions");
}

TEST_CASE("vmcli: parser diagnostics name the fault") {
    using krcm::vmcli::format_error;
    using krcm::vmcli::parse;

    const VmSpec& kr32 = vm_by_id("kr32");

    constexpr std::array<std::string_view, 0> no_image{};
    const ParseResult missing = parse(kr32, no_image);
    CHECK(missing.code == ParseCode::MissingImage);
    CHECK(format_error(kr32, missing.error) == "kr32: vm needs an image path");

    constexpr std::array<std::string_view, 2> missing_value{"image.kr32", "--max-steps"};
    const ParseResult missing_option = parse(kr32, missing_value);
    CHECK(missing_option.code == ParseCode::MissingValue);
    CHECK(format_error(kr32, missing_option.error) ==
          "kr32: option '--max-steps' needs a value (<n>)");

    constexpr std::array<std::string_view, 3> bad_number{
        "image.kr32", "--max-steps", "x2"};
    const ParseResult invalid = parse(kr32, bad_number);
    CHECK(invalid.code == ParseCode::InvalidValue);
    CHECK(format_error(kr32, invalid.error) ==
          "kr32: invalid value for '--max-steps': 'x2' (unexpected character 'x')");

    constexpr std::array<std::string_view, 3> out_of_range{
        "image.kr32", "--base", "0x100000000"};
    const ParseResult range = parse(kr32, out_of_range);
    CHECK(range.code == ParseCode::InvalidValue);
    CHECK(format_error(kr32, range.error) ==
          "kr32: invalid value for '--base': '0x100000000' (out of range: at most 4294967295)");

    constexpr std::array<std::string_view, 2> empty_path{"image.kr32", "--symbols"};
    CHECK(parse(kr32, empty_path).code == ParseCode::MissingValue);

    constexpr std::array<std::string_view, 2> two_images{"one.kr32", "two.kr32"};
    const ParseResult positional = parse(kr32, two_images);
    CHECK(positional.code == ParseCode::UnexpectedPositional);
    CHECK(format_error(kr32, positional.error) ==
          "kr32: unexpected argument 'two.kr32'; the image is the only positional argument");

    constexpr std::array<std::string_view, 3> bad_enum{
        "image.kr32", "--exit-policy", "strict"};
    const ParseResult enumeration = parse(kr32, bad_enum);
    CHECK(enumeration.code == ParseCode::InvalidValue);
    CHECK(format_error(kr32, enumeration.error) ==
          "kr32: invalid value for '--exit-policy': 'strict' (expected one of legacy|family)");

    constexpr std::array<std::string_view, 2> typo{"image.kr32", "--max-step"};
    const ParseResult suggestion = parse(kr32, typo);
    CHECK(suggestion.code == ParseCode::UnknownOption);
    CHECK(suggestion.error.suggestion == "--max-steps");
    CHECK(format_error(kr32, suggestion.error) ==
          "kr32: unknown option '--max-step'; did you mean '--max-steps'?");
}

TEST_CASE("vmcli: informational options stop parsing") {
    using krcm::vmcli::parse;

    const VmSpec& kr32 = vm_by_id("kr32");
    constexpr std::array<std::string_view, 2> help{"image.kr32", "--help"};
    CHECK(parse(kr32, help).code == ParseCode::Help);
    constexpr std::array<std::string_view, 2> short_help{"image.kr32", "-h"};
    CHECK(parse(kr32, short_help).code == ParseCode::Help);
    constexpr std::array<std::string_view, 2> version{"image.kr32", "--version"};
    CHECK(parse(kr32, version).code == ParseCode::Version);
    constexpr std::array<std::string_view, 2> dump{"image.kr32", "--dump-schema"};
    CHECK(parse(kr32, dump).code == ParseCode::DumpSchema);

    // Everything after `--` is a guest argument, so it cannot be help.
    constexpr std::array<std::string_view, 3> guest{"image.kr32", "--", "--help"};
    CHECK(parse(kr32, guest).code == ParseCode::Ok);
}

TEST_CASE("vmcli: help is generated from a synthetic VmSpec and matches its golden") {
    const std::string actual =
        krcm::vmcli::help_text(kSyntheticVm, std::span<const AliasSpec>{});
    CHECK(actual == kSyntheticHelpGolden);
    CHECK(actual.find("usage: synth vm <image> [options] [-- guest args]") == 0);
    CHECK(actual.find("krvm surface 1") != std::string::npos);
    CHECK(actual.find("--synth.alpha") != std::string::npos);
    CHECK(actual.find("(unit: ticks; default: 0)") != std::string::npos);
}

TEST_CASE("vmcli: the schema document matches the checked-in byte golden") {
    const std::string expected = read_fixture("tests/fixtures/vmcli/surface1.json");
    const std::string actual = krcm::vmcli::schema_json();
    CHECK(actual == expected);
    CHECK(actual.back() == '\n');
    CHECK(actual.find("\"surface\": \"krvm surface 1\"") != std::string::npos);
}

TEST_CASE("vmcli: the generated output is deterministic") {
    CHECK(krcm::vmcli::schema_json() == krcm::vmcli::schema_json());
    CHECK(krcm::vmcli::help_text(krcm::vmcli::kVms[0]) ==
          krcm::vmcli::help_text(krcm::vmcli::kVms[0]));
    // A second render must not depend on the first: render a different VM in
    // between and compare again.
    const std::string first = krcm::vmcli::schema_json();
    (void)krcm::vmcli::help_text(krcm::vmcli::kVms[3]);
    const std::string second = krcm::vmcli::schema_json();
    CHECK(first == second);
    // Every output line ends with a bare newline: no platform line endings leak in.
    CHECK(first.find('\r') == std::string::npos);
    CHECK(krcm::vmcli::help_text(krcm::vmcli::kVms[0]).find('\r') == std::string::npos);
}
