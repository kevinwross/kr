#include "kr232_object.h"

#include <limits>

#include "linker/kro_object.h"

namespace krc::asm_kr232 {

bool make_object(const Program& program, const target::TargetProfile& profile,
                 linker::KroObject& object, std::string& error) {
    if (profile.id != target::TargetId::Kr232) {
        error = "the kr232 object writer was given another target's profile";
        return false;
    }
    if (program.sections.empty()) {
        error = "a program needs at least one section";
        return false;
    }
    for (const Symbol& symbol : program.symbols) {
        if (symbol.section >= program.sections.size()) {
            error = "a symbol names a section that does not exist";
            return false;
        }
    }

    // A translation unit with no invoke emits no exception descriptor, so its
    // `.cpp_except` contribution is empty. The assembler always lays the section
    // out so the other sections' indexes stay stable; the object drops it when it
    // holds no bytes and nothing names it, which is what makes ADR 0065's "a
    // program that never throws has no `.cpp_except` section" true of the object
    // and image rather than only of the assembly text. A section a symbol or
    // relocation still refers to is kept even when empty.
    //
    // Codegen puts each function in `.text.<name>`; the empty base `.text` that
    // remains is dropped when another text section exists, so a backend object
    // carries no empty section while a hand-written `.text`-only object (including
    // a data-only or empty unit) keeps its historical layout.
    const bool has_named_text_section = [&]() {
        for (const Section& section : program.sections) {
            if (section.type == linker::KroSectionType::Text &&
                section.name.rfind(".text.", 0) == 0) {
                return true;
            }
        }
        return false;
    }();
    std::vector<bool> keep(program.sections.size(), true);
    std::vector<std::uint32_t> output_section(program.sections.size(), 0);
    for (std::size_t index = 0; index < program.sections.size(); ++index) {
        const Section& section = program.sections[index];
        const bool empty_base_text = section.name == ".text" &&
                                     section.bytes.empty() &&
                                     has_named_text_section;
        if (section.name != ".cpp_except" && !empty_base_text) {
            continue;
        }
        if (!section.bytes.empty()) {
            continue;
        }
        const auto referenced = [&]() {
            for (const Symbol& symbol : program.symbols) {
                if (symbol.section == index) {
                    return true;
                }
            }
            for (const Program::Relocation& relocation : program.relocations) {
                if (relocation.section == index) {
                    return true;
                }
            }
            return false;
        }();
        keep[index] = referenced;
    }
    {
        std::uint32_t next = 0;
        for (std::size_t index = 0; index < program.sections.size(); ++index) {
            output_section[index] = keep[index] ? next++ : std::numeric_limits<std::uint32_t>::max();
        }
    }

    object = linker::KroObject{};
    object.kind = linker::KroKind::Object;
    object.target_id = linker::kROTargetId(profile.id);
    object.abi_version = 1;
    object.pointer_width = static_cast<std::uint8_t>(profile.pointer_bits);
    object.endianness = 0;  // little

    for (std::size_t index = 0; index < program.sections.size(); ++index) {
        if (!keep[index]) {
            continue;
        }
        const Section& section = program.sections[index];
        linker::KroSection out;
        out.name = section.name;
        out.type = section.type;
        out.alignment = section.alignment;
        out.flags = section.flags;
        out.size = section.bytes.size();
        out.data = section.bytes;
        object.sections.push_back(std::move(out));
    }
    for (const Symbol& symbol : program.symbols) {
        linker::KroSymbol out;
        out.name = symbol.name;
        out.section = output_section[symbol.section];
        out.value = symbol.offset;
        out.size = symbol.size;
        out.binding =
            symbol.weak
                ? linker::KroSymbolBinding::Weak
                : (symbol.global ? linker::KroSymbolBinding::Global
                                 : linker::KroSymbolBinding::Local);
        object.symbols.push_back(std::move(out));
    }
    // A relocation naming a symbol this object does not define becomes an external
    // symbol, marked the way the other writers mark one: section all ones.
    for (const Program::Relocation& relocation : program.relocations) {
        std::uint32_t index = 0;
        bool found = false;
        for (std::size_t i = 0; i < object.symbols.size(); ++i) {
            if (object.symbols[i].name == relocation.symbol) {
                index = static_cast<std::uint32_t>(i);
                found = true;
                break;
            }
        }
        if (!found) {
            linker::KroSymbol external;
            external.name = relocation.symbol;
            external.binding = linker::KroSymbolBinding::Global;
            external.type = linker::KroSymbolType::NoType;
            external.section = std::numeric_limits<std::uint32_t>::max();
            external.value = 0;
            index = static_cast<std::uint32_t>(object.symbols.size());
            object.symbols.push_back(std::move(external));
        }
        linker::KroRelocation out;
        out.section = output_section[relocation.section];
        out.offset = relocation.offset;
        out.width = relocation.absolute ? 4u : 2u;
        out.type = relocation.absolute ? linker::KroRelocationType::Abs32
                                     : linker::KroRelocationType::PcRel16;
        out.symbol = index;
        out.addend = relocation.addend;
        object.relocations.push_back(std::move(out));
    }
    return true;
}

}  // namespace krc::asm_kr232
