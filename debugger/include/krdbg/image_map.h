#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The read-only memory-map model and parser for the deterministic text that
// `krc::toolchain::map_text` writes for a linked image:
//
//   base=0x200 entry=0x200
//   section address size
//   .text 0x200 144
//   .debug_info 0x0 971
//   symbol value size binding
//   _start 0x200 0 global
//   main 0x2ae 42 global
//
// Addresses and symbol values are 0x-prefixed hex; section sizes and symbol
// sizes are decimal; the binding is `global` or `local`. Section rows and symbol
// rows keep the producer's order and duplicate names are preserved (a linker
// symbol table can carry the same name more than once). Nothing here resolves a
// symbol, rewrites an address, or touches the filesystem or the UI.
//
// A section is loaded when it occupies the image the loader places in memory.
// The map text has no allocation flag: the linker gives every non-allocated
// section address 0 and every allocated section a real address, and a linked
// image's base is never 0 (krld treats `--base 0` as "use the target default").
// `is_debug_only_section` is the one place that rule lives; `.debug_info`,
// `.kdbg` and other `.debug*` sections stay debug-only by name even if a
// hand-written map gives them an address. A parsed section's `loaded` is the
// negation of that helper.
namespace krdbg {

struct ImageMapSection {
    std::string name;
    std::uint64_t address = 0;
    std::uint64_t size = 0;
    // False for a debug-only section; always `!is_debug_only_section(name, address)`
    // for a section produced by `parse_image_map`.
    bool loaded = false;

    bool operator==(const ImageMapSection&) const = default;
};

struct ImageMapSymbol {
    std::string name;
    std::uint64_t value = 0;
    std::uint64_t size = 0;
    bool global = false;

    bool operator==(const ImageMapSymbol&) const = default;
};

// `line` is the 1-based line of the map text at fault, or 0 when the text as a
// whole is at fault (empty input). `message` is the stable diagnostic text.
struct ImageMapDiagnostic {
    std::size_t line = 0;
    std::string message;

    bool operator==(const ImageMapDiagnostic&) const = default;
};

struct ImageMap {
    std::uint64_t base = 0;
    std::uint64_t entry = 0;
    std::vector<ImageMapSection> sections;  // producer order, duplicates kept
    std::vector<ImageMapSymbol> symbols;    // producer order, duplicates kept
    // The exact text this model was parsed from, for the full-map viewer.
    std::string raw;
    // Highest `address + size` among loaded sections; `base` when no section
    // is loaded. Debug-only sections never extend it.
    std::uint64_t load_end = 0;
    // Sum of the sizes of loaded sections and of debug-only sections.
    std::uint64_t loaded_bytes = 0;
    std::uint64_t debug_only_bytes = 0;
};

struct ImageMapParseResult {
    bool ok = false;
    // On success the complete model, including `raw`. On failure only `raw` is
    // populated; the partial rows are discarded.
    ImageMap map;
    // Set only on failure; default (`line == 0`, empty message) on success.
    ImageMapDiagnostic diagnostic;
};

// True when a section row is debug-only: it has no load address (`address == 0`,
// the map's encoding for a non-allocated section) or its name is a debug
// container (`.kdbg` or anything under `.debug`). A loaded section such as
// `.text`, `.rodata`, `.data`, `.bss`, `.init_array` or `.fini_array` has a
// nonzero address and is not debug-only.
[[nodiscard]] bool is_debug_only_section(std::string_view name,
                                         std::uint64_t address);

// Parses one map text. Blank lines are ignored and CRLF line endings are
// accepted; section and symbol order is preserved exactly. Returns a failure
// with the first malformed or truncated row's line and a diagnostic message;
// `result.map.raw` still holds the input so the caller can show it.
[[nodiscard]] ImageMapParseResult parse_image_map(std::string_view text);

// "line N: message", or just the message when `line == 0`.
[[nodiscard]] std::string format_image_map_diagnostic(
    const ImageMapDiagnostic& diagnostic);

} // namespace krdbg
