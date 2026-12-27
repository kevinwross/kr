#include "krc/target/target.h"

#include <array>
#include <cassert>
#include <stdexcept>
#include <string_view>

namespace krc::target {

namespace {

constexpr TargetProfile kKr32{
    TargetId::Kr32,
    "kr32",
    "__kr32__",
    TargetFamily::Register,
    32,
    Endianness::Little,
    DataModel::Ilp32,
    8,
    false,
    16,
    32,
    32,
    64,
    32,
    64,
    64,
    32,
    32,
    64,
    32,
    true,
    true,
    true,
    true,
    /*has_eh=*/true,
    true,  // has_rtti: typeinfo and typeid are emitted (ADR 0025)
    true,
    true,
    true,
    AggregateRules::RegistersOrMemory,
};

constexpr TargetProfile kKr64{
    TargetId::Kr64,
    "kr64",
    "__kr64__",
    TargetFamily::Register,
    64,
    Endianness::Little,
    DataModel::Lp64,
    8,
    false,
    16,
    32,
    64,
    64,
    32,
    64,
    64,
    64,
    64,
    64,
    32,
    false,
    false,
    false,
    false,
    false,
    false,
    false,
    false,
    false,
    AggregateRules::RegistersOrMemory,
};

constexpr TargetProfile kKr216{
    TargetId::Kr216,
    "kr216",
    "__kr216__",
    TargetFamily::Register,
    16,
    Endianness::Little,
    DataModel::Ip16Long32,
    8,
    false,
    16,
    16,
    32,
    64,
    32,
    64,
    64,
    16,
    16,
    64,
    16,
    true,
    false,
    false,
    false,
    true,
    true,
    false,
    true,
    true,
    // Every by-value aggregate is memory class (ADR 0053, D-053). IRGen detects
    // the hidden pointer from the recorded frontend parameter type, including in
    // an instantiated template body.
    AggregateRules::MemoryOnly,
};

// kr232: the 32-bit teaching VM of the sibling repository. Ilp32 with no 64-bit
// integer type, a signed char, one binary64 floating format, and every by-value
// aggregate in memory (kr232 plan §7, ADR 0057, D-053).
constexpr TargetProfile kKr232{
    TargetId::Kr232,
    "kr232",
    "__kr232__",
    TargetFamily::Register,
    32,
    Endianness::Little,
    DataModel::Ilp32,
    8,
    false,
    16,
    32,
    32,
    0,
    64,
    64,
    64,
    32,
    32,
    32,
    32,
    true,
    false,
    false,
    false,
    /*has_eh=*/true,  // landing pads, .cpp_except and the unwinder (ADR 0065)
    true,   // has_rtti: the full runtime provides the metadata and the cast helper
    false,  // has_tls
    true,
    true,  // backend_available: the kr232 code generator exists from M3
    AggregateRules::MemoryOnly,
};

constexpr std::array<TargetProfile, 4> kProfiles{kKr32, kKr64, kKr216, kKr232};

}  // namespace

std::string_view to_string(TargetId id) noexcept {
    switch (id) {
    case TargetId::Kr32:
        return "kr32";
    case TargetId::Kr64:
        return "kr64";
    case TargetId::Kr216:
        return "kr216";
    case TargetId::Kr232:
        return "kr232";
    }
    return "unknown";
}

std::string_view to_string(TargetFamily family) noexcept {
    switch (family) {
    case TargetFamily::Register:
        return "register";
    case TargetFamily::Accumulator:
        return "accumulator";
    case TargetFamily::Stack:
        return "stack";
    }
    return "unknown";
}

std::string_view to_string(DataModel model) noexcept {
    switch (model) {
    case DataModel::Ilp32:
        return "ilp32";
    case DataModel::Ip16:
        return "ip16";
    case DataModel::Lp64:
        return "lp64";
    case DataModel::Ip16Long32:
        return "ip16-long32";
    }
    return "unknown";
}

std::string_view to_string(Endianness endianness) noexcept {
    switch (endianness) {
    case Endianness::Little:
        return "little";
    case Endianness::Big:
        return "big";
    }
    return "unknown";
}

std::optional<TargetId> parse_target(std::string_view name) noexcept {
    if (name == "kr32") {
        return TargetId::Kr32;
    }
    if (name == "kr64") {
        return TargetId::Kr64;
    }
    if (name == "kr216") {
        return TargetId::Kr216;
    }
    if (name == "kr232") {
        return TargetId::Kr232;
    }
    return std::nullopt;
}

const TargetProfile& get_target(TargetId id) {
    const auto index = static_cast<std::size_t>(id);
    // The profile table is indexed by the enum value; an id cast from outside
    // the enum used to rely on a debug-only assert and read past the table in
    // release builds. Refuse it loudly instead.
    if (index >= kProfiles.size()) {
        throw std::out_of_range("target id is outside the profile table");
    }
    return kProfiles[index];
}

std::span<const TargetProfile> target_profiles() noexcept { return kProfiles; }
namespace {

struct ExtensionRow {
    std::string_view extension;
    TargetId id;
};

// One row per runnable target. A target without a row is a target whose images
// cannot be named, which the unit test treats as a defect rather than a default.
constexpr std::array<ExtensionRow, 4> kExtensions{{
    {".kr32", TargetId::Kr32},
    {".kr64", TargetId::Kr64},
    {".kr216", TargetId::Kr216},
    {".kr232", TargetId::Kr232},
}};

}  // namespace

std::string_view image_extension(TargetId id) noexcept {
    for (const auto& row : kExtensions) {
        if (row.id == id) {
            return row.extension;
        }
    }
    return {};
}

std::optional<TargetId> target_for_extension(std::string_view extension) noexcept {
    if (!extension.empty() && extension.front() != '.') {
        return std::nullopt;
    }
    for (const auto& row : kExtensions) {
        if (row.extension == extension) {
            return row.id;
        }
    }
    return std::nullopt;
}

bool is_image_extension(std::string_view extension) noexcept {
    return target_for_extension(extension).has_value();
}

}  // namespace krc::target
