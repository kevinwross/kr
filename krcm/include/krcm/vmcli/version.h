#pragma once

#include <cstdint>
#include <string_view>

// The `krvm surface 1` contract (ADR 0074). This header carries the version
// tokens a host or a VM prints and checks; the model and the family tables live
// in `spec.h`.
namespace krcm::vmcli {

// The frozen contract identifier. A host must not treat two builds with
// different `kSurface` values as the same command line surface.
inline constexpr std::string_view kSurface = "krvm surface 1";

// The surface number alone, for a host that switches on it.
inline constexpr std::uint32_t kSurfaceVersion = 1;

// The identifier of the JSON document that `--dump-schema` prints. The document
// is the machine-readable form of this header's tables.
inline constexpr std::string_view kSchemaDocument = "krvm-surface-1";

// The JSON document's layout version. Additive fields keep this value; a
// renamed or removed field increments it.
inline constexpr std::uint32_t kSchemaVersion = 1;

// A deprecated spelling is accepted for this long and removed after it.
inline constexpr std::string_view kAliasRemoval = "next major release";

// The `--version` tuple every VM reports. The surface token is the first field so
// a harness can check the contract before reading anything else.
[[nodiscard]] constexpr std::string_view versionText() noexcept {
    return "krvm surface 1 (schema 1)";
}

}  // namespace krcm::vmcli
