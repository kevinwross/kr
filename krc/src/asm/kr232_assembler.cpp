#include "kr232_assembler.h"

#include <cctype>
#include <cstdlib>
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

#include "asm/kr232_parser.h"
#include "debug/debug_record_text.h"

namespace krc::asm_kr232 {
namespace {

std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

// The `#` prefix belongs to immediate operands, so a comment starts at `;`.
std::string strip_comment(const std::string& line) {
    const std::size_t at = line.find(';');
    return at == std::string::npos ? line : line.substr(0, at);
}

bool parse_label(const std::string& line, std::string& label) {
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos) {
        return false;
    }
    if (!line.substr(colon + 1).empty()) {
        return false;
    }
    label = trim(line.substr(0, colon));
    return !label.empty();
}

struct Fixup {
    std::uint32_t offset = 0;  // of the two-byte branch in its text section
    std::string label;
    unsigned line = 0;
    std::uint32_t section = 0;
};

bool is_label_operand(const std::string& operand) {
    if (operand.empty()) {
        return false;
    }
    const char first = operand[0];
    // A leading '.' is a local label: the backend names its blocks `.LbbN` and its
    // comparison tails `.LcmpN`, and a parser that rejected those would refuse
    // every generated branch.
    return std::isalpha(static_cast<unsigned char>(first)) != 0 || first == '_' || first == '.';
}

// A register operand is not a label: `jmp r8` jumps through R8, and reading it as
// a symbol is how an indirect call became an undefined reference.
bool is_register_operand(const std::string& operand) {
    if (operand.size() < 2 || operand[0] != 'r') {
        return false;
    }
    for (std::size_t i = 1; i < operand.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(operand[i])) == 0) {
            return false;
        }
    }
    return true;
}

}  // namespace

namespace {

// Far calls. `call rel16` reaches ±32 KiB and the C runtime's object is larger, so
// a site that lands out of range is emitted as `ld r7, #symbol; call r7` -- the
// ISA's indirect call has no range limit -- and the object is laid out again,
// because the wider form moves everything after it. Sites are identified by their
// ordinal: the instruction sequence is the same on every pass, only the widths
// change.
//
// Conditional branches use the same multi-pass idea in the other direction. A
// label branch starts as `b<inverse> skip; jmp label` so a relocation can reach any
// distance. Once the local layout is known, a target that fits the nine-bit compact
// form shrinks to one `b<cond> label`, and the next pass lays the file out again.
struct Relaxation {
    std::set<std::size_t> far;                            // ordinals to widen
    // (section, relocation offset) -> ordinal: offsets repeat across the
    // per-function text sections, so the section is part of the key.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> site_of_offset;
    std::set<std::size_t> too_far;                        // found this pass
    std::size_t next_site = 0;
    std::size_t next_branch_site = 0;
    // site -> (section, offset, target label) for a conditional branch trampoline.
    std::map<std::size_t, std::tuple<std::uint32_t, std::uint32_t, std::string>>
        branch_sites;
    std::set<std::size_t> to_compact;                     // found this pass
};

// The object's fixed section slots. Per-function `.text.<name>` sections are
// appended after these by `ensure_text_section`, so their indices depend only on
// the order the assembler meets them. The object writer writes the sections in
// this order (the linker merges them by name).
constexpr std::uint32_t kTextSection = 0;
constexpr std::uint32_t kDataSection = 1;
constexpr std::uint32_t kExceptionSection = 3;

bool assemble_once(std::string_view source, std::string_view file_name,
                   const std::set<std::size_t>& far,
                   const std::set<std::size_t>& compact, Relaxation& relaxation,
                   AssembledProgram& out, std::string& error) {
    out = AssembledProgram{};
    out.program.sections.push_back(
        Section{".text", {}, 4, 5, linker::KroSectionType::Text});
    out.program.sections.push_back(
        Section{".data", {}, 4, 3, linker::KroSectionType::Data});
    out.program.sections.push_back(
        Section{".debug_info", {}, 1, 8, linker::KroSectionType::Debug});
    // `.cpp_except` is ordinary allocated memory the unwinder reads, so its
    // bytes travel in the image but no program writes them: alloc only, not
    // write and not execute (ADR 0065). Its own alignment keeps every
    // descriptor word 4-byte aligned once the linker merges and pads it.
    out.program.sections.push_back(
        Section{".cpp_except", {}, 4, 1, linker::KroSectionType::Other});

    std::map<std::string, std::uint32_t> labels;   // label -> offset in its section
    std::map<std::string, std::uint32_t> label_section;
    std::map<std::string, bool> globals;
    std::map<std::string, bool> weaks;
    std::vector<Fixup> fixups;
    std::vector<std::string> type_records;
    std::vector<std::string> variable_records;
    // v1.2 indirect records: `I <function> <name> <offset> <type> <size>`, where
    // the slot at `offset` holds the object's address. Kept separate from
    // `variable_records` so every `V` keeps its position and the new letter is
    // emitted after them, where a parser that knows only the old letters skips it.
    std::vector<std::string> indirect_variable_records;
    std::vector<std::string> varinfo_records;
    std::map<std::string, std::pair<std::string, std::uint32_t>> global_records;
    // `.debug_scope` names labels that are resolved once every label is placed, so
    // a scope record is kept whole until the bridge is written.
    struct DebugScopeRecord {
        std::string function;
        std::string name;
        std::string parent;
        std::string start_label;
        std::string end_label;
    };
    std::vector<DebugScopeRecord> scope_records;
    // `.debug_function <display-name> <symbol> <frame-size> <result-type>`: one
    // record per function, emitted by the backend for every function it lowers,
    // internal linkage included. The assembler turns each one into an F record
    // whose begin/end labels are per-object (the file hash prefix) so two
    // translation units that both define an internal `helper` cannot collide in
    // the linker's name-keyed symbol table.
    struct DebugFunctionRecord {
        std::string display;
        std::string symbol;
        std::uint32_t frame = 0;
        std::string type;
        std::size_t line = 0;  // directive's line, for diagnostics
    };
    std::vector<DebugFunctionRecord> function_records;
    // A `.debug_line <path> <line>` directive introduces a second source file for
    // code generated from an include. The translation unit itself is source 1;
    // extra files take 2, 3, ... in first-seen order.
    std::vector<std::string> extra_sources;
    std::uint32_t current_source = 1;
    // The section a label, a data word or an instruction currently belongs to.
    // `.debug_info` is never selected: its bytes are the bridge this assembler
    // builds at the end.
    std::uint32_t current_section = kTextSection;
    const auto is_text_section = [&](std::uint32_t section) {
        return section < out.program.sections.size() &&
               out.program.sections[section].type == linker::KroSectionType::Text;
    };
    // `.text` keeps its historical slot 0; a `.text.<function>` section is
    // appended the first time the assembly names it. Codegen emits one such
    // section per function so section GC can drop a function inside a
    // translation unit, the same granularity KR216 already uses.
    const auto ensure_text_section = [&](const std::string& name) -> std::uint32_t {
        if (name == ".text") {
            return kTextSection;
        }
        for (std::size_t index = kExceptionSection + 1;
             index < out.program.sections.size(); ++index) {
            if (out.program.sections[index].name == name) {
                return static_cast<std::uint32_t>(index);
            }
        }
        out.program.sections.push_back(
            Section{name, {}, 4, 5, linker::KroSectionType::Text});
        return static_cast<std::uint32_t>(out.program.sections.size() - 1);
    };
    // The startup-walked constructor/destructor tables are ordinary allocated
    // data sections placed after the fixed slots in first-appearance order, so
    // an ordinary unit's section numbering is unchanged.
    const auto ensure_array_section = [&](const std::string& name) -> std::uint32_t {
        for (std::size_t index = kExceptionSection + 1;
             index < out.program.sections.size(); ++index) {
            if (out.program.sections[index].name == name) {
                return static_cast<std::uint32_t>(index);
            }
        }
        const auto type = name == ".init_array"
                              ? linker::KroSectionType::InitArray
                              : linker::KroSectionType::FiniArray;
        out.program.sections.push_back(
            Section{name, {}, 4, 0x1 | 0x2, type});
        return static_cast<std::uint32_t>(out.program.sections.size() - 1);
    };
    // Offset of the current section's bytes; the section vector holds the bytes,
    // so this is just a named view. Text offsets are the same number the emitter
    // uses for instruction positions within that section.
    const auto section_bytes = [&](std::uint32_t section) -> std::vector<std::uint8_t>& {
        return out.program.sections[section].bytes;
    };
    const auto section_offset = [&](std::uint32_t section) -> std::uint32_t {
        return static_cast<std::uint32_t>(out.program.sections[section].bytes.size());
    };
    // `.debug_line N` sets the source line the following instructions belong to,
    // and `.debug_line 0` says the following code has no source line at all: no L
    // record is then written for it. Until the first directive is seen (a
    // hand-written `.s`), the record falls back to the assembly text's own line
    // number, which is the source line for an assembly input.
    std::uint32_t debug_line = 0;
    bool debug_line_seen = false;
    bool debug_line_breakable = true;

    std::size_t line_number = 0;
    // One line record for the instruction at `offset`. A directive in force names
    // the directive's source line and file; `.debug_line 0` suppresses the record
    // instead of falling back; with no directive yet (hand-written assembly) the
    // assembly text's physical line is the source line.
    const auto record_line = [&](std::uint32_t offset) {
        if (debug_line_seen && debug_line == 0) {
            return;
        }
        out.lines.push_back(
            DebugLine{offset,
                      debug_line_seen ? debug_line
                                      : static_cast<std::uint32_t>(line_number),
                      debug_line_seen ? current_source : 1u,
                      std::string(file_name),
                      current_section,
                      debug_line_seen ? debug_line_breakable : true});
    };
    std::size_t cursor = 0;
    while (cursor <= source.size()) {
        const std::size_t end = source.find('\n', cursor);
        const std::string raw(source.substr(cursor, end == std::string_view::npos
                                                        ? std::string_view::npos
                                                        : end - cursor));
        cursor = end == std::string_view::npos ? source.size() + 1 : end + 1;
        ++line_number;
        const std::string line = trim(strip_comment(raw));
        if (line.empty()) {
            continue;
        }
        // `.cpp_except` comes first: it is the one directive whose name starts
        // with `.c` and must not be mistaken for anything else.
        if (line.rfind(".cpp_except", 0) == 0) {
            current_section = kExceptionSection;
            continue;
        }
        if (line == ".text" || line.rfind(".text.", 0) == 0) {
            current_section = ensure_text_section(line);
            continue;
        }
        if (line == ".init_array" || line == ".fini_array") {
            current_section = ensure_array_section(line);
            continue;
        }
        if (line.rfind(".section", 0) == 0) {
            std::string rest = trim(line.substr(8));
            const std::size_t comma = rest.find(',');
            if (comma != std::string::npos) {
                rest = trim(rest.substr(0, comma));
            }
            if (rest == ".text") {
                current_section = kTextSection;
            } else if (rest == ".data") {
                current_section = kDataSection;
            } else if (rest == ".cpp_except") {
                current_section = kExceptionSection;
            } else if (rest == ".init_array" || rest == ".fini_array") {
                current_section = ensure_array_section(rest);
            } else if (rest.rfind(".text.", 0) == 0) {
                current_section = ensure_text_section(rest);
            } else {
                error = "line " + std::to_string(line_number) +
                        ": unsupported section '" + rest + "'";
                return false;
            }
            continue;
        }
        if (line.rfind(".data", 0) == 0) {
            current_section = kDataSection;
            continue;
        }
        if (line.rfind(".globl", 0) == 0) {
            globals[trim(line.substr(6))] = true;
            continue;
        }
        if (line.rfind(".weak", 0) == 0) {
            const std::string name = trim(line.substr(5));
            globals[name] = true;
            weaks[name] = true;
            continue;
        }
        // A variable record for the debug bridge: `V <function> <name> <offset>
        // <type> <size>`. The assembler passes it through; what a local's offset
        // means is the backend's contract with the debugger.
        if (line.rfind(".debug_var ", 0) == 0) {
            variable_records.push_back("V " + trim(line.substr(11)));
            continue;
        }
        // `I <function> <name> <offset> <type> <size>`: a variable whose frame
        // slot holds the address of the object (v1.2, ADR 0067). Same shape as V.
        if (line.rfind(".debug_var_indirect ", 0) == 0) {
            indirect_variable_records.push_back("I " + trim(line.substr(20)));
            continue;
        }
        // `W <function> <name> <kind> <scope> <flags>`: parameter/local kinds and
        // the scope a variable belongs to. krdbg reads the kind but not the flags.
        if (line.rfind(".debug_varinfo ", 0) == 0) {
            varinfo_records.push_back("W " + trim(line.substr(15)));
            continue;
        }
        // `.debug_function <display> <symbol> <frame> <type>`: the function's
        // debugger description. A display name with whitespace is double-quoted
        // (`"S::operator bool"`), with `\"` and `\\` escapes; the symbol, frame
        // and type follow as bare fields. The assembler resolves the symbol to
        // this object's label and labels the range itself; a `.globl` function
        // and an internal one are recorded identically.
        if (line.rfind(".debug_function ", 0) == 0) {
            std::istringstream stream{trim(line.substr(16))};
            DebugFunctionRecord record;
            const bool has_display =
                krc::debug::read_debug_name(stream, record.display);
            stream >> record.symbol >> record.frame >> record.type;
            if (!has_display || record.display.empty() || record.symbol.empty() ||
                record.type.empty() || !stream) {
                error = "line " + std::to_string(line_number) +
                        ": .debug_function needs display name, symbol, frame size "
                        "and result type";
                return false;
            }
            record.line = line_number;
            function_records.push_back(std::move(record));
            continue;
        }
        // `K <function> <name> <parent> <start-label> <end-label>`: a lexical scope.
        // The function field is the symbol, matching V and W, so a consumer can join
        // the scope to its function; krdbg ignores K today.
        if (line.rfind(".debug_scope ", 0) == 0) {
            std::istringstream stream{trim(line.substr(13))};
            DebugScopeRecord record;
            stream >> record.function >> record.name >> record.parent >>
                record.start_label >> record.end_label;
            if (record.function.empty() || record.name.empty() ||
                record.start_label.empty() || record.end_label.empty()) {
                error = "line " + std::to_string(line_number) +
                        ": .debug_scope needs function, name, parent and two labels";
                return false;
            }
            scope_records.push_back(std::move(record));
            continue;
        }
        // Generated code names both the source file and the line:
        // `.debug_line <path> <line>`; a hand-written `.s` may use the single
        // `.debug_line <line>` form, which stays on the translation unit's own
        // source record, and `0` for either means "no source line": no L record is
        // written until the next directive. The path is one whitespace-free token,
        // like the S record it becomes.
        if (line.rfind(".debug_line ", 0) == 0) {
            const std::string rest = trim(line.substr(12));
            const std::size_t space = rest.find(' ');
            if (space == std::string::npos) {
                debug_line = static_cast<std::uint32_t>(
                    std::strtoul(rest.c_str(), nullptr, 10));
                current_source = 1;
                debug_line_breakable = true;
            } else {
                const std::string path = rest.substr(0, space);
                std::istringstream spec(trim(rest.substr(space + 1)));
                spec >> debug_line;
                int breakable = 1;
                spec >> breakable;
                debug_line_breakable = breakable != 0;
                if (path.empty() || path == file_name) {
                    current_source = 1;
                } else {
                    const auto found =
                        std::find(extra_sources.begin(), extra_sources.end(), path);
                    if (found == extra_sources.end()) {
                        current_source = 2u + static_cast<std::uint32_t>(
                                                  extra_sources.size());
                        extra_sources.push_back(path);
                    } else {
                        current_source = 2u + static_cast<std::uint32_t>(
                                                  found - extra_sources.begin());
                    }
                }
            }
            debug_line_seen = true;
            continue;
        }
        if (line.rfind(".debug_type ", 0) == 0) {
            type_records.push_back(trim(line.substr(12)));
            continue;
        }
        if (line.rfind(".debug_global ", 0) == 0) {
            std::istringstream stream{trim(line.substr(14))};
            std::string name;
            std::string type;
            std::uint32_t size = 0;
            stream >> name >> type >> size;
            if (!name.empty()) {
                global_records[name] = {type, size};
            }
            continue;
        }
        // `.align N` pads the current section to an N-byte boundary and raises
        // that section's recorded alignment to N. The record is what the linker
        // aligns the merged section's base to, so a global's in-section padding
        // reaches a real aligned address.
        if (line.rfind(".align", 0) == 0) {
            const std::string rest = trim(line.substr(6));
            char* stop = nullptr;
            const unsigned long boundary = std::strtoul(rest.c_str(), &stop, 10);
            if (rest.empty() || stop == nullptr || *stop != '\0' || boundary == 0 ||
                (boundary & (boundary - 1)) != 0) {
                error = "line " + std::to_string(line_number) +
                        ": .align needs a positive power-of-two boundary";
                return false;
            }
            std::vector<std::uint8_t>& bytes = section_bytes(current_section);
            while (bytes.size() % boundary != 0) {
                bytes.push_back(0);
            }
            Section& section = out.program.sections[current_section];
            section.alignment = std::max<std::uint64_t>(section.alignment, boundary);
            continue;
        }
        if (line.rfind(".word", 0) == 0 || line.rfind(".byte", 0) == 0) {
            const bool word = line.rfind(".word", 0) == 0;
            const std::string rest = trim(line.substr(word ? 5 : 5));
            std::size_t start = 0;
            while (start <= rest.size()) {
                const std::size_t comma = rest.find(',', start);
                const std::string piece =
                    trim(rest.substr(start, comma == std::string::npos ? std::string::npos
                                                                       : comma - start));
                if (!piece.empty()) {
                    char* stop = nullptr;
                    const unsigned long value = std::strtoul(piece.c_str(), &stop, 0);
                    const bool numeric = stop != nullptr && *stop == '\0';
                    // A word may name a symbol: that is what a vtable element is, and
                    // the linker fills its address through an absolute relocation.
                    // The same shape is a `.cpp_except` descriptor address.
                    if (!numeric && word && is_label_operand(piece)) {
                        std::vector<std::uint8_t>& words = section_bytes(current_section);
                        const std::uint32_t field = static_cast<std::uint32_t>(words.size());
                        for (unsigned i = 0; i < 4; ++i) {
                            words.push_back(0);
                        }
                        Program::Relocation relocation;
                        relocation.section = current_section;
                        relocation.offset = field;
                        relocation.symbol = piece;
                        relocation.absolute = true;
                        out.program.relocations.push_back(std::move(relocation));
                        if (comma == std::string::npos) {
                            break;
                        }
                        start = comma + 1;
                        continue;
                    }
                    if (!numeric) {
                        error = "line " + std::to_string(line_number) + ": bad data value '" +
                                piece + "'";
                        return false;
                    }
                    std::vector<std::uint8_t>& bytes = section_bytes(current_section);
                    const unsigned width = word ? 4 : 1;
                    for (unsigned i = 0; i < width; ++i) {
                        bytes.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFF));
                    }
                }
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1;
            }
            continue;
        }
        std::string label;
        if (parse_label(line, label)) {
            labels[label] = section_offset(current_section);
            label_section[label] = current_section;
            continue;
        }
        if (line[0] == '.') {
            error = "line " + std::to_string(line_number) + ": unknown directive '" + line + "'";
            return false;
        }

        // A label operand on a branch becomes a compact branch with a placeholder.
        const std::size_t space = line.find(' ');
        const std::string mnemonic = line.substr(0, space);
        const bool is_branch = mnemonic == "bra" || mnemonic == "jmp" || mnemonic == "call" ||
                               (mnemonic.size() == 3 && mnemonic[0] == 'b');
        if (is_branch && space != std::string::npos) {
            const std::string operand = trim(line.substr(space + 1));
            if (is_label_operand(operand) && !is_register_operand(operand)) {
                if (!is_text_section(current_section)) {
                    error = "line " + std::to_string(line_number) +
                            ": an instruction cannot appear in " +
                            out.program.sections[current_section].name;
                    return false;
                }
                std::vector<std::uint8_t>& text = section_bytes(current_section);
                // `call` and `jmp` to a label use the three-byte rel16 form plus a
                // relocation: the label may live in another object, and a fixed
                // length lets the assembler emit the bytes before it knows.
                if (mnemonic == "call" || mnemonic == "jmp") {
                    const std::uint32_t offset =
                        static_cast<std::uint32_t>(text.size());
                    const std::size_t site = relaxation.next_site++;
                    if (mnemonic == "call" && far.count(site) != 0) {
                        // ld r7, #symbol  then  call r7: the address is absolute, so
                        // no distance is involved.
                        text.push_back(0x57);
                        for (int byte = 0; byte < 4; ++byte) {
                            text.push_back(0);
                        }
                        Program::Relocation wide;
                        wide.section = current_section;
                        wide.offset = offset + 1;
                        wide.symbol = operand;
                        wide.absolute = true;
                        wide.local_only = false;
                        relaxation.site_of_offset[{current_section, offset + 1}] = site;
                        out.program.relocations.push_back(std::move(wide));
                        text.push_back(0x47);  // call r7
                        record_line(offset);
                        continue;
                    }
                    text.push_back(mnemonic == "call" ? 0xD0 : 0xCF);
                    text.push_back(0);
                    text.push_back(0);
                    Program::Relocation relocation;
                    relocation.section = current_section;
                    relocation.offset = offset + 1;
                    relocation.symbol = operand;
                    relocation.addend = -2;  // relative to the next instruction
                    relocation.local_only = mnemonic != "call" && mnemonic != "jmp";
                    relaxation.site_of_offset[{current_section, offset + 1}] = site;
                    out.program.relocations.push_back(std::move(relocation));
                    record_line(offset);
                    continue;
                }
                std::string encode_error;
                const unsigned cond = mnemonic == "bra" ? 15 : (mnemonic == "call" ? 14 : 0);
                unsigned code = cond;
                if (mnemonic != "bra" && mnemonic != "call" && mnemonic != "jmp") {
                    if (mnemonic == "beq") {
                        code = 0;
                    } else if (mnemonic == "bne") {
                        code = 1;
                    } else if (mnemonic == "bcs") {
                        code = 2;
                    } else if (mnemonic == "bcc") {
                        code = 3;
                    } else if (mnemonic == "bmi") {
                        code = 4;
                    } else if (mnemonic == "bpl") {
                        code = 5;
                    } else if (mnemonic == "bvs") {
                        code = 6;
                    } else if (mnemonic == "bvc") {
                        code = 7;
                    } else if (mnemonic == "bhi") {
                        code = 8;
                    } else if (mnemonic == "bls") {
                        code = 9;
                    } else if (mnemonic == "bge") {
                        code = 10;
                    } else if (mnemonic == "blt") {
                        code = 11;
                    } else if (mnemonic == "bgt") {
                        code = 12;
                    } else if (mnemonic == "ble") {
                        code = 13;
                    } else {
                        error = "line " + std::to_string(line_number) +
                                ": label targets support bra, call and the common conditions";
                        return false;
                    }
                }
                // A label branch starts with the inverse compact branch and a
                // rel16 jmp so the linker can reach any distance. Once the local
                // layout is known, a target in compact range shrinks to a single
                // direct conditional branch on the next pass.
                const std::uint32_t offset =
                    static_cast<std::uint32_t>(text.size());
                const bool direct_unconditional =
                    mnemonic == "bra" || mnemonic == "call" || mnemonic == "jmp";
                std::size_t branch_site = 0;
                if (!direct_unconditional) {
                    branch_site = relaxation.next_branch_site++;
                    relaxation.branch_sites[branch_site] = {current_section, offset,
                                                             operand};
                }
                if (direct_unconditional) {
                    text.push_back(mnemonic == "call" ? 0xD0 : 0xCF);
                } else if (compact.count(branch_site) != 0) {
                    const auto direct = encode_compact_branch(code, 0, encode_error);
                    if (!direct.has_value()) {
                        error = encode_error;
                        return false;
                    }
                    text.push_back(direct->bytes[0]);
                    text.push_back(direct->bytes[1]);
                    fixups.push_back(Fixup{offset, operand,
                                           static_cast<unsigned>(line_number),
                                           current_section});
                    record_line(offset);
                    continue;
                } else {
                    const unsigned inverse = code ^ 1u;  // eq/ne, cs/cc, mi/pl, ...
                    const auto skip = encode_compact_branch(inverse, 3, encode_error);
                    if (!skip.has_value()) {
                        error = encode_error;
                        return false;
                    }
                    text.push_back(skip->bytes[0]);
                    text.push_back(skip->bytes[1]);
                    text.push_back(0xCF);
                }
                text.push_back(0);
                text.push_back(0);
                Program::Relocation relocation;
                relocation.section = current_section;
                relocation.offset = static_cast<std::uint32_t>(text.size()) - 2u;
                relocation.symbol = operand;
                relocation.addend = -2;  // relative to the next instruction
                relocation.local_only = mnemonic != "call" && mnemonic != "jmp";
                out.program.relocations.push_back(std::move(relocation));
                record_line(offset);
                continue;
            }
        }

        std::string encode_error;
        // An immediate that names a symbol instead of a number is the address of
        // something in `.data`: it encodes as zero and carries an absolute
        // relocation the linker fills with the symbol's address.
        std::string symbol_immediate;
        std::string effective = line;
        {
            const auto hash = line.find('#');
            if (hash != std::string::npos) {
                const std::string token = trim(line.substr(hash + 1));
                const bool numeric = !token.empty() &&
                                     (std::isdigit(static_cast<unsigned char>(token[0])) != 0 ||
                                      token[0] == '-' || token[0] == '+');
                if (!token.empty() && !numeric) {
                    symbol_immediate = token;
                    // The wide form, because the relocation writes four bytes at the
                    // immediate and the encoder would otherwise pick a short form.
                    effective = line.substr(0, hash + 1) + "0x80000000";
                }
            }
        }
        const auto encoded = parse_instruction(effective, encode_error);
        if (!encoded.has_value()) {
            error = "line " + std::to_string(line_number) + ": " + encode_error;
            return false;
        }
        if (!is_text_section(current_section)) {
            error = "line " + std::to_string(line_number) +
                    ": an instruction cannot appear in " +
                    out.program.sections[current_section].name;
            return false;
        }
        std::vector<std::uint8_t>& text = section_bytes(current_section);
        const std::uint32_t offset = static_cast<std::uint32_t>(text.size());
        for (unsigned i = 0; i < encoded->length; ++i) {
            text.push_back(encoded->bytes[i]);
        }
        if (!symbol_immediate.empty()) {
            Program::Relocation relocation;
            relocation.section = current_section;
            relocation.offset = offset + 1;
            relocation.symbol = symbol_immediate;
            relocation.absolute = true;
            out.program.relocations.push_back(std::move(relocation));
        }
        record_line(offset);
    }

    // Patch the label branches once every label has an offset. A compact
    // conditional branch cannot leave its own text section: the two offsets are
    // measured in the same section.
    for (const Fixup& fixup : fixups) {
        const auto found = labels.find(fixup.label);
        if (found == labels.end() || label_section[fixup.label] != fixup.section) {
            error = "line " + std::to_string(fixup.line) + ": undefined label '" + fixup.label +
                    "' in this text section";
            return false;
        }
        const auto displacement = static_cast<std::int64_t>(found->second) -
                                  static_cast<std::int64_t>(fixup.offset + 2);
        if (displacement < -256 || displacement > 255) {
            error = "line " + std::to_string(fixup.line) + ": '" + fixup.label +
                    "' is out of the nine-bit branch range";
            return false;
        }
        const auto bits = static_cast<std::uint16_t>(displacement & 0x1FF);
        std::vector<std::uint8_t>& bytes =
            out.program.sections[fixup.section].bytes;
        const std::uint8_t condition =
            static_cast<std::uint8_t>((bytes[fixup.offset] >> 1) & 0x0F);
        bytes[fixup.offset] =
            static_cast<std::uint8_t>(0xA0u | (condition << 1) | ((bits >> 8) & 1u));
        bytes[fixup.offset + 1] = static_cast<std::uint8_t>(bits & 0xFF);
    }

    // A conditional label branch that fits the nine-bit form can lose its
    // trampoline. The displaced position assumes this site shrinks by three bytes:
    // a target after it moves back by the same amount, a target before it does not.
    for (const auto& [site, placed] : relaxation.branch_sites) {
        if (compact.count(site) != 0) {
            continue;
        }
        const auto& [section, offset, target_label] = placed;
        if (label_section[target_label] != section) {
            continue;  // a cross-section branch remains a relocation
        }
        const auto found = labels.find(target_label);
        if (found == labels.end()) {
            continue;
        }
        const std::int64_t target = found->second;
        const std::int64_t direct =
            target > offset ? target - offset - 5 : target - (offset + 2);
        if (direct >= -256 && direct <= 255) {
            relaxation.to_compact.insert(site);
        }
    }

    // A call or jmp to a label defined in this same object and section is patched
    // here: the linker is for what this file cannot see. A label in another
    // function's section stays a relocation, because its displacement depends on
    // the final layout the linker chooses (and GC may drop sections between them).
    std::vector<Program::Relocation> unresolved;
    for (const Program::Relocation& relocation : out.program.relocations) {
        const auto found = relocation.absolute ? labels.end() : labels.find(relocation.symbol);
        if (found == labels.end() ||
            label_section[relocation.symbol] != relocation.section) {
            if (relocation.local_only) {
                error = "undefined label '" + relocation.symbol +
                        "' in this text section";
                return false;
            }
            unresolved.push_back(relocation);
            continue;
        }
        const auto displacement = static_cast<std::int64_t>(found->second) -
                                  static_cast<std::int64_t>(relocation.offset + 2);
        if (displacement < -32768 || displacement > 32767) {
            const auto site = relaxation.site_of_offset.find(
                {relocation.section, relocation.offset});
            if (site != relaxation.site_of_offset.end()) {
                // Widen it on the next pass rather than refuse: only a call can be
                // widened, and only a call reaches this far in practice.
                relaxation.too_far.insert(site->second);
                continue;
            }
            error = "'" + relocation.symbol + "' is out of the 16-bit branch range";
            return false;
        }
        const auto value = static_cast<std::uint16_t>(displacement & 0xFFFF);
        std::vector<std::uint8_t>& bytes =
            out.program.sections[relocation.section].bytes;
        bytes[relocation.offset] = static_cast<std::uint8_t>(value & 0xFF);
        bytes[relocation.offset + 1] =
            static_cast<std::uint8_t>((value >> 8) & 0xFF);
    }
    out.program.relocations = std::move(unresolved);

    // A symbol's size is the distance to the next symbol in its section, so a
    // function assembled from `.s` carries a span a debugger can bound instead of
    // a zero-length one.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint64_t> symbol_sizes;
    {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> starts;
        for (const auto& [name, offset] : labels) {
            starts.emplace_back(label_section[name], offset);
        }
        std::sort(starts.begin(), starts.end());
        for (std::size_t i = 0; i < starts.size(); ++i) {
            const std::uint32_t section = starts[i].first;
            const std::uint32_t start = starts[i].second;
            std::uint32_t end = section_offset(section);
            for (std::size_t j = i + 1; j < starts.size(); ++j) {
                if (starts[j].first == section) {
                    end = starts[j].second;
                    break;
                }
            }
            symbol_sizes[{section, start}] = end > start ? end - start : 0;
        }
    }
    // Line labels must be unique per source file. The linker merges every object's
    // bridge into one section and resolves a label by name, so two objects that
    // both call their first line `.L0` make each other's lines resolve to the wrong
    // address -- which showed up as an empty function span in a two-object image.
    std::uint32_t file_hash = 2166136261u;
    for (const char character : std::string(source)) {  // the text, not the name: every C input is assembled as "assembly"
        // A carriage return is a checkout artefact, not source: hashing it made the
        // same file assemble to different label prefixes on Windows (CRLF) and
        // Linux (LF), so an image was not reproducible across hosts.
        if (character == '\r') {
            continue;
        }
        file_hash = (file_hash ^ static_cast<std::uint8_t>(character)) * 16777619u;
    }
    std::ostringstream prefix_stream;
    prefix_stream << ".L" << std::hex << file_hash << "_";
    const std::string label_prefix = prefix_stream.str();
    const std::string end_label = label_prefix + "end";
    const auto section_size = [&](std::uint32_t section) -> std::uint32_t {
        return static_cast<std::uint32_t>(out.program.sections[section].bytes.size());
    };
    const std::uint32_t base_text_size = section_size(kTextSection);

    // Functions are the text labels; data labels become sized globals. Every
    // global used to be an F record, which made `points[2]` look like a function
    // spanning the whole text and left the globals list empty. The labels are
    // grouped by text section, then by offset, so a function's end never falls
    // into the next function's section.
    struct TextLabel {
        std::uint32_t section = 0;
        std::uint32_t offset = 0;
        std::string name;
    };
    std::vector<TextLabel> text_labels;
    for (const auto& [name, offset] : labels) {
        // Only named functions bound a span: a `.Lbb` block label inside one would
        // end it early, and every line after the block would lose its function.
        if (is_text_section(label_section[name]) && !name.empty() &&
            name.front() != '.') {
            text_labels.push_back({label_section[name], offset, name});
        }
    }
    std::sort(text_labels.begin(), text_labels.end(),
              [](const TextLabel& left, const TextLabel& right) {
                  if (left.section != right.section) {
                      return left.section < right.section;
                  }
                  return left.offset < right.offset;
              });

    // Symbols: every parsed label, then the generated line and end labels the
    // bridge names.
    for (const auto& [name, offset] : labels) {
        Symbol symbol;
        symbol.name = name;
        symbol.section = label_section[name];
        symbol.offset = offset;
        symbol.size = symbol_sizes[{symbol.section, static_cast<std::uint32_t>(offset)}];
        symbol.global = globals.count(name) != 0;
        symbol.weak = weaks.count(name) != 0;
        out.program.symbols.push_back(std::move(symbol));
    }
    // The base-text end label exists for the historical `.text` layout. A
    // per-function object has an empty base `.text`; emitting the label there
    // would make the object writer keep an empty section, so only emit it when
    // the base section has content or there are no named text sections at all.
    if (base_text_size > 0 || out.program.sections.size() == 4) {
        out.program.symbols.push_back(
            Symbol{end_label, kTextSection, base_text_size, false});
    }
    for (std::size_t i = 0; i < out.lines.size(); ++i) {
        out.program.symbols.push_back(Symbol{label_prefix + std::to_string(i),
                                             out.lines[i].section,
                                             out.lines[i].offset, false});
    }

    // The `.debug_info` bridge: NUL-terminated records `attach_kdbg` converts into
    // a `.kdbg`. Each line record names a label at the instruction's offset, so a
    // synthetic local symbol is emitted for every line.
    std::vector<std::uint8_t>& bridge = out.program.sections[2].bytes;
    const auto emit = [&](const std::string& record) {
        bridge.insert(bridge.end(), record.begin(), record.end());
        bridge.push_back(0);
    };
    emit("S 1 " + std::string(file_name));
    // Extra sources come before any L record: the linker remaps an L record's
    // source id while it parses, and the mapping exists only once the S record has
    // been seen. The linker gives each distinct path one image-wide id.
    for (std::size_t index = 0; index < extra_sources.size(); ++index) {
        emit("S " + std::to_string(index + 2) + " " + extra_sources[index]);
    }
    for (const std::string& record : type_records) {
        emit(record);
    }
    for (std::size_t i = 0; i < out.lines.size(); ++i) {
        const DebugLine& line = out.lines[i];
        emit("L " + label_prefix + std::to_string(i) + " " +
             std::to_string(line.source) + " " + std::to_string(line.line) +
             " 0 " + (line.breakable ? "1" : "0"));
    }
    // Bridge label names are per-object: the linker resolves every label through
    // one name-keyed map where the first definition wins, so two translation
    // units that both define an internal `helper` (or `counter`) would otherwise
    // resolve the second unit's record to the first unit's address. The file hash
    // already keeps line labels distinct; function/scope/global records use the
    // same prefix. A hand-written `.s` with no `.debug_function` record keeps the
    // old `.globl`/`.weak` heuristic below.
    std::size_t bridge_label_index = 0;
    const auto add_bridge_symbol =
        [&](const std::string& base, std::uint32_t section, std::uint32_t offset) {
            std::string name = label_prefix + base + std::to_string(bridge_label_index++);
            out.program.symbols.push_back(Symbol{name, section, offset, false});
            return name;
        };

    // One F record per backend `.debug_function` directive. The symbol is this
    // object's label; the end is the backend's `.L<symbol>.end` (after its inline
    // epilogue) or, for a hand-written directive, the next text label. Every
    // function gets one, internal linkage included; no F is synthesised from
    // `.globl` on this path.
    if (!function_records.empty()) {
        for (const DebugFunctionRecord& record : function_records) {
            const auto begin = labels.find(record.symbol);
            if (begin == labels.end() ||
                !is_text_section(label_section[record.symbol])) {
                error = "line " + std::to_string(record.line) + ": .debug_function '" +
                        record.symbol + "' names no text label in this file";
                return false;
            }
            const std::uint32_t section = label_section[record.symbol];
            std::uint32_t end = section_size(section);
            const std::string end_name = ".L" + record.symbol + ".end";
            const auto emitted_end = labels.find(end_name);
            if (emitted_end != labels.end() &&
                label_section[end_name] == section &&
                emitted_end->second > begin->second) {
                end = emitted_end->second;
            } else {
                // A hand-written directive may omit the end label; the next
                // named text label in the same section bounds the function.
                for (const TextLabel& entry : text_labels) {
                    if (entry.section == section && entry.offset > begin->second) {
                        end = entry.offset;
                        break;
                    }
                }
            }
            if (end <= begin->second) {
                error = "line " + std::to_string(record.line) + ": function '" +
                        record.symbol + "' has an empty or reversed range";
                return false;
            }
            const std::string begin_label =
                add_bridge_symbol("fnb", section, begin->second);
            const std::string function_end_label =
                add_bridge_symbol("fne", section, end);
            emit("F " + krc::debug::encode_debug_name(record.display) + " " +
                 begin_label + " " + function_end_label + " " +
                 std::to_string(record.frame) + " " + record.type);
        }
    } else {
        // Hand-written assembly: functions are the named text labels that are
        // exported. The end label must be a *global* name because the linker's
        // name-keyed table resolves a local or weak name to whichever object wins;
        // falling forward to the next global text label in the same section, or
        // the section's end, keeps every synthesized range well-formed.
        for (std::size_t index = 0; index < text_labels.size(); ++index) {
            const TextLabel& label = text_labels[index];
            const std::string& name = label.name;
            if (globals.count(name) == 0) {
                continue;
            }
            std::string end;
            for (std::size_t next = index + 1; next < text_labels.size(); ++next) {
                const TextLabel& candidate = text_labels[next];
                if (candidate.section != label.section) {
                    break;
                }
                if (candidate.offset <= label.offset) {
                    continue;
                }
                if (globals.count(candidate.name) != 0 &&
                    weaks.count(candidate.name) == 0) {
                    end = candidate.name;
                    break;
                }
            }
            if (end.empty()) {
                if (label.section == kTextSection) {
                    end = end_label;
                } else {
                    end = add_bridge_symbol("fne", label.section,
                                            section_size(label.section));
                }
            }
            emit("F " + krc::debug::encode_debug_name(name) + " " + name + " " + end +
                 " 0 0");
        }
    }
    // One scope per `.debug_scope` directive. The function field is the symbol,
    // matching V and W so a consumer can join the records; the range labels are
    // per-object like the F labels, and start at the same address as F's begin.
    for (const DebugScopeRecord& record : scope_records) {
        const auto start = labels.find(record.start_label);
        const auto finish = labels.find(record.end_label);
        if (start == labels.end() || finish == labels.end()) {
            continue;
        }
        const std::string start_label =
            add_bridge_symbol("scb", label_section[record.start_label], start->second);
        const std::string scope_end_label =
            add_bridge_symbol("sce", label_section[record.end_label], finish->second);
        emit("K " + record.function + " " + record.name + " " + record.parent + " " +
             start_label + " " + scope_end_label);
    }
    for (const std::string& record : varinfo_records) {
        emit(record);
    }
    for (const std::string& record : variable_records) {
        emit(record);
    }
    for (const std::string& record : indirect_variable_records) {
        emit(record);
    }
    // G for every `.debug_global` definition, whatever its linkage. The record's
    // name is the source-level name; an internal-linkage symbol's label must be
    // unique per object because the linker's table is keyed by name, so the
    // assembler emits its own symbol for it. An external/weak definition keeps
    // the bare symbol name, whose link-visible identity the linker has already
    // resolved.
    for (const auto& [name, declaration] : global_records) {
        const auto label = labels.find(name);
        if (label == labels.end()) {
            continue;  // declared with .debug_global but not defined in this object
        }
        if (label_section[name] != 1) {
            error = ".debug_global '" + name + "' names a text label, not data";
            return false;
        }
        std::string record_label = name;
        if (globals.count(name) == 0) {
            record_label = add_bridge_symbol("glb", 1, label->second);
        }
        emit("G " + name + " " + record_label + " " + declaration.first + " " +
             std::to_string(declaration.second));
    }
    // Hand-written assembly: a `.globl` data label without a `.debug_global`
    // record still gets a G, as it always has. Its type is unknown ("0") and its
    // size is the distance to the next symbol in the section.
    for (const auto& [name, offset] : labels) {
        if (globals.count(name) == 0 ||
            is_text_section(label_section[name]) ||
            global_records.count(name) != 0) {
            continue;
        }
        emit("G " + name + " " + name + " 0 " +
             std::to_string(static_cast<std::uint32_t>(
                 symbol_sizes[{label_section[name], offset}])));
    }
    if (bridge.empty()) {
        emit("S 1 .");
    }
    return true;
}

}  // namespace

// The public entry: lay the file out, widen whatever landed out of range, and lay
// it out again. Six passes is far more than a real file needs -- one is typical,
// because the first pass finds every far site at once -- and bounds a case where
// widening one site pushes another out.
bool assemble(std::string_view source, std::string_view file_name, AssembledProgram& out,
              std::string& error, bool far_calls) {
    std::set<std::size_t> far;
    std::set<std::size_t> compact;
    for (int pass = 0; pass < 6; ++pass) {
        Relaxation relaxation;
        AssembledProgram candidate;
        std::string pass_error;
        if (!assemble_once(source, file_name, far, compact, relaxation, candidate,
                           pass_error)) {
            error = pass_error;
            return false;
        }
        if (far_calls && pass == 0) {
            // Every call site in the file, so no relocation leaves for the linker
            // to overflow.
            for (std::size_t site = 0; site < relaxation.next_site; ++site) {
                far.insert(site);
            }
            continue;
        }
        if (relaxation.too_far.empty() && relaxation.to_compact.empty()) {
            out = std::move(candidate);
            // The listing is built here because this is the only place the source and
            // the final offsets are both in hand: `lines` gives each statement's
            // offset, the next statement's offset ends its bytes, and the source line
            // supplies the text.
            const auto source_lines = [&]() {
                std::vector<std::string_view> text;
                std::size_t start = 0;
                for (std::size_t index = 0; index <= source.size(); ++index) {
                    if (index == source.size() || source[index] == '\n') {
                        text.push_back(source.substr(start, index - start));
                        start = index + 1;
                    }
                }
                return text;
            }();
            out.listing.reserve(out.lines.size());
            for (std::size_t index = 0; index < out.lines.size(); ++index) {
                const auto& entry = out.lines[index];
                const auto& section_bytes =
                    out.program.sections[entry.section].bytes;
                std::uint32_t end = static_cast<std::uint32_t>(section_bytes.size());
                if (index + 1 < out.lines.size() &&
                    out.lines[index + 1].section == entry.section) {
                    end = out.lines[index + 1].offset;
                }
                toolchain::ListingRow row;
                row.section = out.program.sections[entry.section].name;
                row.address = entry.offset;
                if (entry.line >= 1 && entry.line <= source_lines.size()) {
                    row.text = std::string(source_lines[entry.line - 1]);
                }
                row.source_line = entry.line;
                if (end > entry.offset && end <= section_bytes.size()) {
                    row.bytes.assign(
                        section_bytes.begin() + static_cast<std::ptrdiff_t>(entry.offset),
                        section_bytes.begin() + static_cast<std::ptrdiff_t>(end));
                }
                out.listing.push_back(std::move(row));
            }
            return true;
        }
        far.insert(relaxation.too_far.begin(), relaxation.too_far.end());
        compact.insert(relaxation.to_compact.begin(), relaxation.to_compact.end());
    }
    error = "a call is out of range and could not be widened";
    return false;
}
}  // namespace krc::asm_kr232
