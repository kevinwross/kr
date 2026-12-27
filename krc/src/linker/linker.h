#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "krc/frontend/source_manager.h"
#include "linker/kro_object.h"

namespace krc::linker {

struct LinkOptions {
    std::uint64_t base = 0x00010000;
    std::string entry_symbol = "_start";
    std::map<std::string, std::uint64_t> section_addresses;
    // Optional display names for the objects passed to `link_objects`, in the
    // same order. A diagnostic about an input object (a malformed `.debug_info`
    // record, for example) names the file when its caller supplies the name and
    // falls back to the object's index otherwise.
    std::vector<std::string> object_names;
    // Drop every section the entry point cannot reach, at section granularity.
    // The entry symbol and each `.init_array`/`.fini_array` are roots; a
    // relocation keeps the section of the definition it resolves to, using the
    // final table's rules (locals within their own object, strong over weak,
    // else the first definition). `.cpp_except` records whose function section
    // was collected are pruned, and a collected object contributes no debug
    // records.
    bool gc_sections = false;
};

struct LinkedSection {
    std::string name;
    KroSectionType type = KroSectionType::None;
    std::uint16_t flags = 0;
    std::uint64_t address = 0;
    std::uint64_t alignment = 1;
    std::vector<std::uint8_t> data;
    std::uint64_t size = 0;
};

struct LinkedSymbol {
    std::string name;
    std::uint64_t value = 0;
    std::uint64_t size = 0;
    std::uint32_t section = 0;
    KroSymbolBinding binding = KroSymbolBinding::Local;
    KroSymbolType type = KroSymbolType::NoType;
};

struct LinkedImage {
    std::uint32_t target_id = 1;
    std::uint64_t base = 0;
    std::uint64_t entry = 0;
    std::vector<LinkedSection> sections;
    std::vector<LinkedSymbol> symbols;
    // The final address of each input object's `.text`, in input order. Zero when
    // the object was collected or has no `.text`. A listing uses it to turn a
    // section-relative statement offset into an address.
    std::vector<std::uint64_t> object_text_addresses;
    // True when the link ran section GC. `attach_kdbg` uses it to coalesce
    // redundant line records and drop types/sources no retained record names;
    // with GC off every KDBG byte stays what the producer emitted.
    bool gc_sections = false;
};

// The message for a relocation whose value does not fit its width. Named rather
// than inlined so a test can assert its shape: a PC-relative relocation names
// the section and target symbol (when the caller passes them), the signed range
// the displacement must fit, and the `--far-calls` remedy; an absolute
// relocation keeps the historical value/width/offset message, because that flag
// does not apply to it and its accepted range is unchanged.
[[nodiscard]] std::string overflow_message(std::uint64_t value, std::uint8_t width,
                                           std::size_t offset, bool pc_relative,
                                           std::string_view section = {},
                                           std::string_view symbol = {});
[[nodiscard]] bool link_objects(std::span<const KroObject> objects, const LinkOptions& options,
                                LinkedImage& image, std::string& error);

// Writes a KR32 `.kr32` executable image from the linked model.
[[nodiscard]] bool write_kr32_executable(const LinkedImage& image,
                                         std::vector<std::uint8_t>& bytes,
                                         std::string& error);

// Builds the KDBG section from the textual `.debug_info` bridge.
[[nodiscard]] bool attach_kdbg(LinkedImage& image, std::string& error);

// Rewrites source paths under source_root to project-relative paths before
// building KDBG. An empty root keeps the recorded paths unchanged.
[[nodiscard]] bool attach_kdbg(LinkedImage& image,
                               const std::string& source_root,
                               std::string& error);

// The same, with the sysroot/header maps applied first (ADR 0020). A map entry
// is lexical and absolute, and a record already made portable -- by an earlier
// stage or by a map -- is left alone, so the compile-time and link-time rewrites
// compose. Entries are tried in order; the first match wins.
[[nodiscard]] bool attach_kdbg(
    LinkedImage& image, const std::string& source_root,
    std::span<const frontend::RecordedPathMap> path_maps, std::string& error);

}  // namespace krc::linker
