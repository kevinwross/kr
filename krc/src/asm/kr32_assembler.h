#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "krc/toolchain.h"

namespace krc::asmkr32 {

struct AssembledSymbol {
    std::string name;
    std::uint32_t address = 0;
    bool global = false;
    bool weak = false;
    // The assembler section index: 0 `.text`, 1 `.data`, 2 `.cpp_except`,
    // 3+ `text_sections[section - 3]`, then `.init_array` and `.fini_array`.
    std::uint32_t section = 0;
    std::uint64_t offset = 0;
};

struct AssembledRelocation {
    std::uint32_t offset = 0;
    std::string symbol;
    // The assembler section index whose bytes the relocation patches: 0
    // `.text`, 1 `.data`, 2 `.cpp_except`, 3+ `text_sections[section - 3]`,
    // then `.init_array` and `.fini_array`. make_object() maps it to the
    // object's section index.
    std::uint32_t section = 0;
};

// One per-function `.text.<function>` section, in the order the assembler first
// met the section name. Codegen emits one such section per function so section
// GC can drop a function inside a translation unit.
struct AssembledTextSection {
    std::string name;
    std::vector<std::uint8_t> bytes;
};

struct AssemblyResult {
    // The base `.text` section: hand-written assembly and any code outside a
    // named text section. Codegen leaves it empty and uses `text_sections`.
    std::vector<std::uint8_t> text;
    std::vector<std::uint8_t> data;
    // The strictest alignment the `.data` section holds: the largest `.align`
    // boundary seen while the data section was current, never less than the
    // four-byte word. The KRO writer puts it in the section record so the linker
    // places the merged section at a multiple of it; without that, a global
    // padded to its own `.align` inside the section can still land at a
    // misaligned address.
    std::uint32_t data_alignment = 4;
    // The `.cpp_except` exception-descriptor section (ADR 0026). It is
    // allocated read-only memory in the run image, not debug data.
    std::vector<std::uint8_t> exception;
    // The startup-walked constructor/destructor pointer tables.
    std::vector<std::uint8_t> init_array;
    std::vector<std::uint8_t> fini_array;
    // Per-function `.text.<function>` sections, after the fixed sections above
    // in the object's section order.
    std::vector<AssembledTextSection> text_sections;
    std::vector<AssembledSymbol> symbols;
    std::vector<AssembledRelocation> relocations;
    // One row per statement, in source order. Addresses are section-relative.
    std::vector<toolchain::ListingRow> listing;
};

// Assembles the KR32 textual subset emitted by the backend: `.text`,
// `.text.<function>`, `.data`, `.cpp_except`, `.section`, labels, data
// directives and the instruction set. Each `.text.<function>` is its own object
// section so section GC can drop one function inside a translation unit. Text
// and data are returned as separate sections with text based at address zero;
// data symbols carry the aligned address they would have in the flat test image.
[[nodiscard]] bool assemble(std::string_view source, AssemblyResult& result,
                            std::string& error);

}  // namespace krc::asmkr32
