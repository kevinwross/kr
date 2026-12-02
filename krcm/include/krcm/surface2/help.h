#pragma once

// Surface 2 help, version and schema text (`cli-contract.md` §2, §4.8, §5).
// Deterministic: the same spec renders the same bytes on every host, so the
// schema has one golden.

#include <string>
#include <string_view>

#include "krcm/surface2/model.h"

namespace krcm::surface2 {

// The command-aware help page for one VM, or the family page when `command` is
// empty.
[[nodiscard]] std::string help_text(VmId vm, std::string_view command = {});

// "krvm surface 2 (schema 2)\n<vm> <version> <traits>\n"
[[nodiscard]] std::string version_text(VmId vm);

// The whole family document (`schema_version: 2`). Byte-identical for every VM.
[[nodiscard]] std::string schema_json();

}  // namespace krcm::surface2
