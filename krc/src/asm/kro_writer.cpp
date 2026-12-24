#include "asm/kro_writer.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace krc::asmkr32 {

bool make_object(const AssemblyResult& assembly, const target::TargetProfile& profile,
                 linker::KroObject& object, std::string& error) {
    if (profile.id != target::TargetId::Kr32) {
        error = "the KR32 KRO writer only accepts the KR32 target";
        return false;
    }
    object = linker::KroObject{};
    object.kind = linker::KroKind::Object;
    object.target_id = linker::kROTargetId(profile.id);
    object.abi_version = 1;
    object.pointer_width = static_cast<std::uint8_t>(profile.pointer_bits);
    object.endianness = 0;

    // The assembler's section indices: 0 `.text`, 1 `.data`, 2 `.cpp_except`,
    // 3+ for the per-function `.text.<name>` sections in first-appearance
    // order, then `.init_array` and `.fini_array`. Codegen leaves the base
    // `.text` empty; drop it when it holds no bytes and nothing names it, so a
    // backend object carries no empty section. The startup arrays are dropped
    // when empty too, keeping the historical object layout for ordinary units.
    // A hand-written `.text`-only or data-only object keeps its historical
    // layout.
    constexpr std::size_t kFixedSections = 3;
    const std::size_t init_array_section =
        kFixedSections + assembly.text_sections.size();
    const std::size_t fini_array_section = init_array_section + 1;
    const std::size_t section_count =
        kFixedSections + assembly.text_sections.size() + 2;
    for (const auto& symbol : assembly.symbols) {
        if (symbol.section >= section_count) {
            error = "a symbol names a section that does not exist";
            return false;
        }
    }
    for (const auto& relocation : assembly.relocations) {
        if (relocation.section >= section_count) {
            error = "a relocation names a section that does not exist";
            return false;
        }
    }
    const auto referenced = [&](std::uint32_t section) {
        for (const auto& symbol : assembly.symbols) {
            if (symbol.section == section) {
                return true;
            }
        }
        for (const auto& relocation : assembly.relocations) {
            if (relocation.section == section) {
                return true;
            }
        }
        return false;
    };
    std::vector<bool> keep(section_count, true);
    if (!assembly.text_sections.empty() && assembly.text.empty() && !referenced(0)) {
        keep[0] = false;
    }
    if (assembly.init_array.empty() &&
        !referenced(static_cast<std::uint32_t>(init_array_section))) {
        keep[init_array_section] = false;
    }
    if (assembly.fini_array.empty() &&
        !referenced(static_cast<std::uint32_t>(fini_array_section))) {
        keep[fini_array_section] = false;
    }
    std::vector<std::uint32_t> output_section(
        section_count, std::numeric_limits<std::uint32_t>::max());
    {
        std::uint32_t next = 0;
        for (std::size_t index = 0; index < section_count; ++index) {
            if (keep[index]) {
                output_section[index] = next++;
            }
        }
    }

    if (keep[0]) {
        linker::KroSection text;
        text.name = ".text";
        text.type = linker::KroSectionType::Text;
        text.flags = 0x1 | 0x4;
        text.alignment = 4;
        text.size = assembly.text.size();
        text.data = assembly.text;
        object.sections.push_back(std::move(text));
    }

    linker::KroSection data;
    data.name = ".data";
    data.type = linker::KroSectionType::Data;
    data.flags = 0x1 | 0x2;
    // The assembler reports the strictest `.align` in the data section. The
    // linker aligns the merged `.data` base to the strictest contribution, which
    // is what makes a global's in-section `.align` padding reach a real aligned
    // address in the image.
    data.alignment = assembly.data_alignment;
    data.size = assembly.data.size();
    data.data = assembly.data;
    object.sections.push_back(std::move(data));

    // The exception-descriptor table is ordinary allocated memory: the runtime
    // reads it while unwinding, so it is not debug data (ADR 0026).
    linker::KroSection exception;
    exception.name = ".cpp_except";
    exception.type = linker::KroSectionType::Other;
    exception.flags = 0x1 | 0x2;
    exception.alignment = 4;
    exception.size = assembly.exception.size();
    exception.data = assembly.exception;
    object.sections.push_back(std::move(exception));

    for (const auto& section : assembly.text_sections) {
        linker::KroSection named;
        named.name = section.name;
        named.type = linker::KroSectionType::Text;
        named.flags = 0x1 | 0x4;
        named.alignment = 4;
        named.size = section.bytes.size();
        named.data = section.bytes;
        object.sections.push_back(std::move(named));
    }

    if (keep[init_array_section]) {
        linker::KroSection init_array;
        init_array.name = ".init_array";
        init_array.type = linker::KroSectionType::InitArray;
        init_array.flags = 0x1 | 0x2;
        init_array.alignment = 4;
        init_array.size = assembly.init_array.size();
        init_array.data = assembly.init_array;
        object.sections.push_back(std::move(init_array));
    }

    if (keep[fini_array_section]) {
        linker::KroSection fini_array;
        fini_array.name = ".fini_array";
        fini_array.type = linker::KroSectionType::FiniArray;
        fini_array.flags = 0x1 | 0x2;
        fini_array.alignment = 4;
        fini_array.size = assembly.fini_array.size();
        fini_array.data = assembly.fini_array;
        object.sections.push_back(std::move(fini_array));
    }

    std::unordered_map<std::string, std::uint32_t> symbol_indices;
    for (const auto& symbol : assembly.symbols) {
        linker::KroSymbol output;
        output.name = symbol.name;
        output.binding = symbol.weak
                             ? linker::KroSymbolBinding::Weak
                             : symbol.global ? linker::KroSymbolBinding::Global
                                             : linker::KroSymbolBinding::Local;
        const bool text_symbol =
            symbol.section == 0 ||
            (symbol.section >= kFixedSections &&
             symbol.section < init_array_section);
        output.type = text_symbol && !symbol.name.empty() &&
                              symbol.name.front() != '.'
                          ? linker::KroSymbolType::Function
                          : linker::KroSymbolType::Object;
        output.section = output_section[symbol.section];
        output.value = symbol.offset;
        output.size = 0;
        symbol_indices.emplace(symbol.name, static_cast<std::uint32_t>(object.symbols.size()));
        object.symbols.push_back(std::move(output));
    }

    for (const auto& relocation : assembly.relocations) {
        auto found = symbol_indices.find(relocation.symbol);
        if (found == symbol_indices.end()) {
            linker::KroSymbol external;
            external.name = relocation.symbol;
            external.binding = linker::KroSymbolBinding::Global;
            external.type = linker::KroSymbolType::NoType;
            external.section = std::numeric_limits<std::uint32_t>::max();
            external.value = 0;
            found = symbol_indices.emplace(external.name,
                                           static_cast<std::uint32_t>(object.symbols.size()))
                        .first;
            object.symbols.push_back(std::move(external));
        }
        linker::KroRelocation output;
        output.section = output_section[relocation.section];
        output.type = linker::KroRelocationType::Abs32;
        output.width = 4;
        output.offset = relocation.offset;
        output.symbol = found->second;
        output.addend = 0;
        object.relocations.push_back(output);
    }
    return true;
}

}  // namespace krc::asmkr32
