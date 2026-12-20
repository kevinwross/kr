#include "test_framework.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/instruction_help.h"

using krdbg::InstructionHelp;
using krdbg::InstructionHelpEntry;
using krdbg::InstructionTarget;

namespace {

// ---------------------------------------------------------------------------
// Per-VM mnemonic sweeps.
//
// These lists are the complete sets of mnemonics each VM's decoder and
// disassembler can emit into an InstructionView. They are transcribed from:
//
//   kr232  vm/kr232/src/decoder.cpp
//          - Short class (kShort names, 0x70..0x79 system names)
//          - Compact register table kCompact[32]
//          - Compact branch kConditions[14] + CALL + BRA
//          - Normal table kNormal[32] (its Setcc row emits "set" + kConditions)
//          - F0 kGeneric[0x1F], F1 long integer, F3 FP register, F4 FP memory,
//            F5 FP convert, F6 FP stack, F7/F8/FB ENTER, F9 wide, FA FP memory wide
//          - the adapter's ".byte" fallback for a failed decode
//
//   kr216  vm/kr216/src/disasm.cpp (mnemonic() switch and the Bcc/Setcc
//          condition rows) + its ".byte" adapter fallback. The Op enum in
//          vm/kr216/include/kr216/encoding.h names every row of the switch.
//
//   kr32   vm/kr32/src/dis/disassembler.cpp format_instruction()
//          - all 0x00..0x53 opcode rows, the 0x60 FP escape functions,
//            the 0x61 matrix escape, the 0x62 byte/bit escape, J?? for the
//            reserved condition 15, and the ".word" fallback.
//
// The aliases in kKr32Aliases / the CLR alias are documented assembler
// spellings that are not emitted by a disassembler but that a user can type
// into source; they are covered explicitly as well.
//
// The three lists were checked against exhaustive sweeps of the real code
// (build/team-instruction-help/extract, not committed): kr232 decode over all
// 65536 first/second-byte pairs yields exactly these 97 mnemonics; kr216
// decode+disassemble over the same pairs yields exactly these 92; kr32
// disassembly of every opcode with every FP/matrix/bit escape payload and
// every JCOND condition yields exactly these 140. Any future VM mnemonic must
// be added both to its decoder/disassembler and to the list below.
// ---------------------------------------------------------------------------

// kr232: every mnemonic emitted by decoder.cpp. Order follows the class
// layout of kr232-isa.md sections 4-8.
constexpr std::string_view kKr232Mnemonics[] = {
    // Short and register/system rows.
    "push", "pop", "inc", "dec", "call", "ld", "st", "ret", "nop", "brk",
    "sys", "ei", "di", "halt", "iret", "rdcycle", "syscall",
    // Compact register form.
    "mov", "add", "addc", "sub", "subb", "and", "or", "xor", "cmp", "mul",
    "mulh", "shl", "shr", "sar", "ldbu", "ldbs", "stb", "neg", "not", "jmp",
    // Compact branches and the unconditional branch.
    "beq", "bne", "bcs", "bcc", "bmi", "bpl", "bvs", "bvc", "bhi", "bls",
    "bge", "blt", "bgt", "ble", "bra",
    // Normal class: LEA, SETcc conditions, DIV/SXTB/LEAVE, halfword forms.
    "lea", "seteq", "setne", "setcs", "setcc", "setmi", "setpl", "setvs",
    "setvc", "sethi", "setls", "setge", "setlt", "setgt", "setle", "div",
    "divs", "sxtb", "leave", "ldhu", "sth", "ldhs", "sxth",
    // F3 FP register-register.
    "fadd", "fsub", "fmul", "fdiv", "fneg", "fabs", "fsqrt", "fmov", "fcmp",
    "frnd",
    // F4/FA FP memory, F5 conversions, F6 FP stack, F7/F8/FB ENTER.
    "fld", "fst", "flds", "fsts", "i2f", "u2f", "f2i", "f2u", "fpush", "fpop",
    "enter",
    // Failed decode fallback (adapter).
    ".byte",
};

// kr216: every mnemonic emitted by disasm.cpp. It is the kr232 set less the
// kr232-only rows (syscall, ldhu, sth, ldhs, sxth) whose encodings kr216
// reserves, and with the same conditional and SETcc condition variants.
constexpr std::string_view kKr216Mnemonics[] = {
    "push", "pop", "inc", "dec", "call", "ld", "st", "ret", "nop", "brk",
    "sys", "ei", "di", "halt", "iret", "rdcycle",
    "mov", "add", "addc", "sub", "subb", "and", "or", "xor", "cmp", "mul",
    "mulh", "shl", "shr", "sar", "ldbu", "ldbs", "stb", "neg", "not", "jmp",
    "beq", "bne", "bcs", "bcc", "bmi", "bpl", "bvs", "bvc", "bhi", "bls",
    "bge", "blt", "bgt", "ble", "bra",
    "lea", "seteq", "setne", "setcs", "setcc", "setmi", "setpl", "setvs",
    "setvc", "sethi", "setls", "setge", "setlt", "setgt", "setle", "div",
    "divs", "sxtb", "leave", "enter",
    "fadd", "fsub", "fmul", "fdiv", "fneg", "fabs", "fsqrt", "fmov", "fcmp",
    "frnd", "fld", "fst", "flds", "fsts", "i2f", "u2f", "f2i", "f2u", "fpush",
    "fpop",
    ".byte",
};

// kr32: every mnemonic emitted by the uppercase disassembler. Order follows
// the opcode groups of KR32ProgrammersReference.md section 12.
constexpr std::string_view kKr32Mnemonics[] = {
    // Data movement and effective address.
    "MOV", "LOAD", "STORE", "LOAD8U", "LOAD8S", "LOAD16U", "LOAD16S",
    "STORE8", "STORE16", "LEA",
    // Indexed memory family.
    "LOADX", "STOREX", "LOAD8UX", "LOAD8SX", "LOAD16UX", "LOAD16SX",
    "STORE8X", "STORE16X",
    // Set on less than.
    "SLT", "SLTU",
    // Integer arithmetic and logic.
    "ADD", "SUB", "MUL", "MULH", "MULHU", "DIV", "DIVS", "MOD", "MODS",
    "CMP", "AND", "OR", "XOR", "NOT", "NEG", "SHL", "SHR", "SAR", "ROL",
    "ROR",
    // Jumps, condition aliases and the reserved condition.
    "JMP", "JZ", "JNZ", "JCS", "JNC", "JMI", "JPL", "JVS", "JVC", "JHI",
    "JLS", "JGE", "JLT", "JGT", "JLE", "J??", "CALL", "RET",
    // Stack, system, atomics, control and transform-stack access.
    "PUSH", "POP", "ADJSP", "SETSP", "INT", "SYSCALL", "IRET", "HALT", "BRK",
    "NOP", "LL", "SC", "FENCE", "RDCR", "WRCR", "RDSP", "WRSP", "PUSHR",
    "POPR", "PUSHFP", "POPFP",
    // FP and tile memory.
    "FLOAD.W", "FLOAD.D", "FSTORE.W", "FSTORE.D", "MLOAD", "VLOAD", "MSTORE",
    "VSTORE",
    // Byte/bit escape.
    "BSWAP", "BFX", "BFI", "CLZ", "CTZ", "POPCNT", "BITOP?",
    // FP escape: arithmetic and comparisons in .S/.D form.
    "FADD.S", "FADD.D", "FSUB.S", "FSUB.D", "FMUL.S", "FMUL.D", "FDIV.S",
    "FDIV.D", "FSQRT.S", "FSQRT.D", "FMIN.S", "FMIN.D", "FMAX.S", "FMAX.D",
    "FABS.S", "FABS.D", "FNEG.S", "FNEG.D", "FEQ.S", "FEQ.D", "FLT.S",
    "FLT.D", "FLE.S", "FLE.D",
    // FP escape: conversions and moves.
    "FCVT.S.D", "FCVT.D.S", "FCVT.W.S", "FCVT.WU.S", "FCVT.S.W",
    "FCVT.S.WU", "FCVT.W.D", "FCVT.WU.D", "FCVT.D.W", "FCVT.D.WU",
    "FMV.W.X", "FMV.X.W", "FMOV",
    // Matrix/tile escape.
    "MMUL", "MMAC", "MVEC", "MTRANS", "VDOT", "MPUSH", "MPOP", "MDROP",
    // Reserved-encoding fallback emitted by the disassembler.
    ".word",
};

// Documented spellings the disassembler never prints, kept so a mnemonic the
// user meets in source gets the same explanation. JCC/JNE are the kr32
// condition aliases; .long is the assembler's alias for the raw-word fallback.
constexpr std::string_view kKr32Aliases[] = {"JCC", "JNE", ".long"};

// CLR is documented as an alias for `mov Rd, R0` in both the kr216 and kr232
// references (kr216-isa.md 10.1, kr232-isa.md 10.1).
constexpr std::string_view kSharedAliases[] = {"CLR"};

struct ConditionCase {
    const char* suffix;       // condition suffix: "eq", "ne", ...
    const char* kr32;         // kr32 jump spelling: "JZ", "JNZ", ...
    const char* branch_name;  // "Branch Equal", ...
    const char* jump_name;    // "Jump if Zero", ...
    const char* set_name;     // "Set if Equal", ...
};

// kr232-isa.md section 2.2 / kr216-isa.md section 2.2 conditions 0..13, and
// KR32ProgrammersReference.md section 12.7 for the jump spellings.
constexpr ConditionCase kConditions[] = {
    {"eq", "JZ", "Branch Equal", "Jump if Zero", "Set if Equal"},
    {"ne", "JNZ", "Branch Not Equal", "Jump if Not Zero", "Set if Not Equal"},
    {"cs", "JCS", "Branch Carry Set", "Jump if Carry Set", "Set if Carry Set"},
    {"cc", "JNC", "Branch Carry Clear", "Jump if Carry Clear", "Set if Carry Clear"},
    {"mi", "JMI", "Branch Negative", "Jump if Negative", "Set if Negative"},
    {"pl", "JPL", "Branch Positive or Zero", "Jump if Positive or Zero", "Set if Positive or Zero"},
    {"vs", "JVS", "Branch Overflow Set", "Jump if Overflow Set", "Set if Overflow Set"},
    {"vc", "JVC", "Branch Overflow Clear", "Jump if Overflow Clear", "Set if Overflow Clear"},
    {"hi", "JHI", "Branch Unsigned Higher", "Jump if Unsigned Higher", "Set if Unsigned Higher"},
    {"ls", "JLS", "Branch Unsigned Lower or Same", "Jump if Unsigned Lower or Same", "Set if Unsigned Lower or Same"},
    {"ge", "JGE", "Branch Signed Greater or Equal", "Jump if Signed Greater or Equal", "Set if Signed Greater or Equal"},
    {"lt", "JLT", "Branch Signed Less Than", "Jump if Signed Less Than", "Set if Signed Less Than"},
    {"gt", "JGT", "Branch Signed Greater Than", "Jump if Signed Greater Than", "Set if Signed Greater Than"},
    {"le", "JLE", "Branch Signed Less or Equal", "Jump if Signed Less or Equal", "Set if Signed Less or Equal"},
};

constexpr const char* kFpBases[] = {"FADD", "FSUB", "FMUL", "FDIV", "FSQRT",
                                    "FMIN", "FMAX", "FABS", "FNEG", "FEQ",
                                    "FLT", "FLE"};

void expect(bool ok, const std::string& message) {
    if (!ok) {
        krdbg::test::fail(__FILE__, __LINE__, message);
    }
}

std::string ascii_lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        out.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::string ascii_upper(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        out.push_back(static_cast<char>(
            std::toupper(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::string target_label(InstructionTarget target) {
    switch (target) {
    case InstructionTarget::Any: return "any";
    case InstructionTarget::Kr32: return "kr32";
    case InstructionTarget::Kr216: return "kr216";
    case InstructionTarget::Kr232: return "kr232";
    }
    return "?";
}

bool is_minor_word(std::string_view word) {
    static constexpr std::string_view kMinor[] = {
        "a", "an", "and", "as", "at", "but", "by", "for", "from", "if", "in",
        "into", "nor", "of", "on", "onto", "or", "over", "per", "the", "to",
        "via", "with",
    };
    for (const std::string_view minor : kMinor) {
        if (word == minor) {
            return true;
        }
    }
    return false;
}

// A word is Title Case when it is capitalized ("Load"), an all-uppercase
// acronym ("AND", "PC"), or a lowercase minor word ("with", "or", "if").
bool title_word_ok(std::string_view token) {
    if (token.empty()) {
        return false;
    }
    std::size_t start = 0;
    while (start <= token.size()) {
        const std::size_t dash = token.find('-', start);
        const std::size_t end = dash == std::string_view::npos ? token.size() : dash;
        const std::string_view part = token.substr(start, end - start);
        if (part.empty()) {
            return false;
        }
        if (is_minor_word(part)) {
            if (part != ascii_lower(part)) {
                return false;
            }
        } else {
            bool first_upper = false;
            bool rest_lower = true;
            bool all_upper = true;
            bool any_alpha = false;
            for (std::size_t index = 0; index < part.size(); ++index) {
                const unsigned char ch = static_cast<unsigned char>(part[index]);
                if (std::isalpha(ch) == 0) {
                    continue;
                }
                any_alpha = true;
                if (index == 0 && std::isupper(ch) != 0) {
                    first_upper = true;
                }
                if (std::isupper(ch) != 0) {
                    rest_lower = rest_lower && index == 0;
                }
                if (std::islower(ch) != 0) {
                    all_upper = false;
                }
            }
            const bool capitalized = first_upper && rest_lower;
            const bool acronym = all_upper && any_alpha && part.size() >= 2;
            if (!capitalized && !acronym) {
                return false;
            }
        }
        if (dash == std::string_view::npos) {
            break;
        }
        start = dash + 1;
    }
    return true;
}

bool title_case_name_ok(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    std::size_t start = 0;
    while (start < name.size()) {
        while (start < name.size() && name[start] == ' ') {
            ++start;
        }
        const std::size_t end = name.find(' ', start);
        const std::string_view token =
            name.substr(start, end == std::string_view::npos ? name.size() - start
                                                             : end - start);
        if (token.empty() || !title_word_ok(token)) {
            return false;
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return true;
}

// True when `word` appears as a standalone (alphanumeric-bounded) token.
bool has_standalone_word(std::string_view text, std::string_view word) {
    std::size_t index = 0;
    while (index < text.size()) {
        while (index < text.size() &&
               std::isalnum(static_cast<unsigned char>(text[index])) == 0) {
            ++index;
        }
        const std::size_t begin = index;
        while (index < text.size() &&
               std::isalnum(static_cast<unsigned char>(text[index])) != 0) {
            ++index;
        }
        if (index > begin && text.substr(begin, index - begin) == word) {
            return true;
        }
    }
    return false;
}

// Every <placeholder> in a signature is a nonempty lowercase name.
bool placeholders_well_formed(std::string_view signature) {
    std::size_t index = 0;
    while (index < signature.size()) {
        const std::size_t open = signature.find('<', index);
        const std::size_t close = signature.find('>', index);
        if (open == std::string_view::npos) {
            return close == std::string_view::npos;
        }
        if (close == std::string_view::npos || close < open) {
            return false;
        }
        const std::string_view inner = signature.substr(open + 1, close - open - 1);
        if (inner.empty()) {
            return false;
        }
        for (const char ch : inner) {
            const unsigned char code = static_cast<unsigned char>(ch);
            if (std::islower(code) == 0 && std::isdigit(code) == 0 && ch != '_') {
                return false;
            }
        }
        index = close + 1;
    }
    return true;
}

// Checks the field-level rules for any record (table row or lookup result).
void check_help_fields(const std::string& context, const InstructionHelp& help,
                       std::string_view mnemonic) {
    expect(!help.name.empty(), context + ": name is empty");
    expect(!help.signature.empty(), context + ": signature is empty");
    expect(!help.description.empty(), context + ": description is empty");
    if (help.name.empty() || help.signature.empty() || help.description.empty()) {
        return;
    }
    expect(title_case_name_ok(help.name),
           context + ": name is not Title Case: '" + help.name + "'");
    expect(std::isupper(static_cast<unsigned char>(help.name.front())) != 0,
           context + ": name does not start with an uppercase letter: '" + help.name + "'");
    expect(std::isupper(static_cast<unsigned char>(help.description.front())) != 0,
           context + ": description does not start with an uppercase letter: '" +
               help.description + "'");
    expect(help.description.find('\n') == std::string::npos &&
               help.description.find('\r') == std::string::npos,
           context + ": description contains a line break");
    expect(help.signature.find('\n') == std::string::npos &&
               help.signature.find('\r') == std::string::npos,
           context + ": signature contains a line break");
    expect(help.signature.find("  ") == std::string::npos &&
               help.signature.front() != ' ' && help.signature.back() != ' ',
           context + ": signature has irregular spacing");

    // The signature opens with the canonical mnemonic spelling, then only
    // whitespace-separated placeholder operands. `substr` must run on the
    // string_view, not on a temporary std::string, or the view dangles.
    const std::string_view signature = help.signature;
    const std::size_t space = signature.find(' ');
    const std::string_view first = signature.substr(0, space);
    expect(ascii_lower(first) == ascii_lower(mnemonic),
           context + ": signature '" + help.signature + "' does not start with the mnemonic");
    expect(placeholders_well_formed(signature),
           context + ": signature has a malformed placeholder: '" + help.signature + "'");

    // The tooltip must not fall back to the raw mnemonic. A Title Case name
    // may legitimately be the same word ("Call" for call); it must differ in
    // spelling at least in case, and the explanation must be a real sentence.
    expect(help.name != std::string(mnemonic),
           context + ": name is just the raw mnemonic");
    expect(help.description != std::string(mnemonic),
           context + ": description is just the raw mnemonic");
    expect(help.description != help.signature,
           context + ": description merely repeats the signature");
    expect(help.name != help.description,
           context + ": description merely repeats the name");

    // Established acronyms stay uppercase when used as standalone words.
    for (const std::string_view acronym : {std::string_view("pc"), std::string_view("sp"),
                                           std::string_view("fp")}) {
        expect(!has_standalone_word(help.name, acronym) &&
                   !has_standalone_word(help.signature, acronym) &&
                   !has_standalone_word(help.description, acronym),
               context + ": lowercase '" + std::string(acronym) + "' used as an acronym");
    }
}

InstructionHelp require_help(std::string_view mnemonic, InstructionTarget target,
                             std::string_view context) {
    const std::optional<InstructionHelp> help =
        krdbg::instruction_help(mnemonic, target);
    if (!help.has_value()) {
        krdbg::test::fail(__FILE__, __LINE__,
                          std::string(context) + ": no explicit help entry for '" +
                              std::string(mnemonic) + "' (" + target_label(target) + ")");
        return InstructionHelp{};
    }
    return *help;
}

template <std::size_t N>
void sweep_mnemonics(const char* label, InstructionTarget target,
                     const std::string_view (&mnemonics)[N]) {
    for (const std::string_view mnemonic : mnemonics) {
        const std::string context =
            std::string(label) + " " + std::string(mnemonic) + " (" +
            target_label(target) + ")";
        const std::optional<InstructionHelp> help =
            krdbg::instruction_help(mnemonic, target);
        if (!help.has_value()) {
            krdbg::test::fail(__FILE__, __LINE__,
                              context + ": no explicit help entry");
            continue;
        }
        check_help_fields(context, *help, mnemonic);
        expect(krdbg::has_instruction_help(mnemonic, target),
               context + ": has_instruction_help is false for a listed mnemonic");
        // The table must also resolve the same mnemonic when no target is
        // supplied (every shared row and every uniquely target-specific row).
        expect(krdbg::instruction_help(mnemonic).has_value(),
               context + ": lookup without a target failed");
    }
}

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t newline = text.find('\n', start);
        if (newline == std::string_view::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        lines.push_back(text.substr(start, newline - start));
        start = newline + 1;
    }
    return lines;
}

}  // namespace

// ---------------------------------------------------------------------------
// Approved examples and lookup semantics
// ---------------------------------------------------------------------------

KRDBG_TEST(instruction_help_matches_the_approved_store_and_branch_examples) {
    const InstructionHelp store = require_help("st", InstructionTarget::Kr232, "store");
    CHECK_EQ(store.name, std::string("Store"));
    CHECK_EQ(store.signature, std::string("st <dest>, <src>"));
    CHECK_EQ(store.description, std::string("Store into dest the value from src"));

    const InstructionHelp branch =
        require_help("bne", InstructionTarget::Kr232, "branch");
    CHECK_EQ(branch.name, std::string("Branch Not Equal"));
    CHECK_EQ(branch.signature, std::string("bne <offset>"));
    CHECK_EQ(branch.description, std::string("Branch Not Equal to PC + offset"));

    const InstructionHelp load = require_help("ld", InstructionTarget::Kr216, "load");
    CHECK_EQ(load.name, std::string("Load"));
    CHECK_EQ(load.signature, std::string("ld <dest>, <src>"));
    CHECK_EQ(load.description, std::string("Load into dest the value from src"));

    // The other examples named in the request.
    CHECK_EQ(require_help("addc", InstructionTarget::Kr216, "addc").name,
             std::string("Add with Carry"));
    CHECK_EQ(require_help("ldbu", InstructionTarget::Kr232, "ldbu").name,
             std::string("Load Byte Unsigned"));
    CHECK_EQ(require_help("bge", InstructionTarget::Kr232, "bge").name,
             std::string("Branch Signed Greater or Equal"));
}

KRDBG_TEST(instruction_help_is_case_insensitive_and_accepts_target_ids) {
    for (const InstructionTarget target :
         {InstructionTarget::Any, InstructionTarget::Kr32, InstructionTarget::Kr216,
          InstructionTarget::Kr232}) {
        const std::optional<InstructionHelp> lower =
            krdbg::instruction_help("st", target);
        const std::optional<InstructionHelp> upper =
            krdbg::instruction_help("ST", target);
        const std::optional<InstructionHelp> mixed =
            krdbg::instruction_help("sT", target);
        CHECK(lower.has_value());
        CHECK_EQ(upper.has_value(), lower.has_value());
        CHECK_EQ(mixed.has_value(), lower.has_value());
        if (lower && upper && mixed) {
            CHECK_EQ(upper->name, lower->name);
            CHECK_EQ(mixed->name, lower->name);
            CHECK_EQ(upper->signature, lower->signature);
            CHECK_EQ(mixed->description, lower->description);
        }
        CHECK_EQ(krdbg::has_instruction_help("ST", target), true);
    }

    // Target ids, both lowercase and the layout's uppercase name, and surrounding
    // whitespace, all resolve like the enum overload.
    CHECK_EQ(krdbg::instruction_target_from_id("kr32"), InstructionTarget::Kr32);
    CHECK_EQ(krdbg::instruction_target_from_id("KR216"), InstructionTarget::Kr216);
    CHECK_EQ(krdbg::instruction_target_from_id(" Kr232 "), InstructionTarget::Kr232);
    CHECK_EQ(krdbg::instruction_target_from_id(""), InstructionTarget::Any);
    CHECK_EQ(krdbg::instruction_target_from_id("any"), InstructionTarget::Any);
    CHECK_EQ(krdbg::instruction_target_from_id("not-a-vm"), InstructionTarget::Any);

    const InstructionHelp via_enum = require_help("JZ", InstructionTarget::Kr32, "JZ");
    const auto via_id = krdbg::instruction_help("jz", "KR32");
    CHECK(via_id.has_value());
    if (via_id) {
        CHECK_EQ(via_id->signature, via_enum.signature);
        CHECK_EQ(via_id->name, via_enum.name);
    }
    const auto formatted_id = krdbg::format_instruction_help("JZ 0x40", "JZ", "kr32");
    CHECK(formatted_id.find("JZ <target>") != std::string::npos);
    CHECK(formatted_id.find("Jump to target when Z = 1") != std::string::npos);

    // Whitespace around the mnemonic is ignored; an empty mnemonic is not found.
    CHECK(krdbg::instruction_help(" mov\t", InstructionTarget::Kr232).has_value());
    CHECK(!krdbg::instruction_help("", InstructionTarget::Kr232).has_value());
    CHECK(!krdbg::instruction_help("   ", InstructionTarget::Any).has_value());
}

KRDBG_TEST(instruction_help_unknown_mnemonics_return_nothing) {
    for (const std::string_view unknown :
         {std::string_view("zzz"), std::string_view("branch"), std::string_view("STORE.W"),
          std::string_view("JCOND"), std::string_view(".quad")}) {
        CHECK(!krdbg::instruction_help(unknown).has_value());
        CHECK(!krdbg::instruction_help(unknown, InstructionTarget::Kr32).has_value());
        CHECK(!krdbg::has_instruction_help(unknown, InstructionTarget::Kr232));
        CHECK(!krdbg::has_instruction_help(unknown));
    }

    // A target-specific spelling is not visible to a target that never emits it.
    CHECK(!krdbg::instruction_help("JZ", InstructionTarget::Kr216).has_value());
    CHECK(!krdbg::instruction_help("JZ", InstructionTarget::Kr232).has_value());
    CHECK(!krdbg::instruction_help("JCC", InstructionTarget::Kr216).has_value());
    CHECK(!krdbg::instruction_help("LOAD", InstructionTarget::Kr216).has_value());
    CHECK(!krdbg::instruction_help("FADD.S", InstructionTarget::Kr232).has_value());
    CHECK(!krdbg::instruction_help("LOADX", InstructionTarget::Kr232).has_value());
    CHECK(krdbg::instruction_help("STORE", InstructionTarget::Kr32).has_value());
    CHECK(krdbg::instruction_help("JZ", InstructionTarget::Kr32).has_value());
}

KRDBG_TEST(instruction_help_resolves_unique_target_spellings_without_a_target) {
    // With no target a shared entry wins; a mnemonic only one VM defines is
    // still found. This keeps tooling and generic viewers useful.
    const auto shared = krdbg::instruction_help("mov");
    CHECK(shared.has_value());
    if (shared) {
        CHECK_EQ(shared->signature, std::string("mov <dest>, <src>"));
    }
    const auto kr32_only = krdbg::instruction_help("JZ");
    CHECK(kr32_only.has_value());
    if (kr32_only) {
        CHECK_EQ(kr32_only->signature, std::string("JZ <target>"));
    }
    const auto kr32_fp = krdbg::instruction_help("FADD.S");
    CHECK(kr32_fp.has_value());
    if (kr32_fp) {
        CHECK_EQ(kr32_fp->name, std::string("Floating Point Add Single"));
    }
    const auto kr32_store = krdbg::instruction_help("STORE");
    CHECK(kr32_store.has_value());
    if (kr32_store) {
        CHECK_EQ(kr32_store->name, std::string("Store Word"));
    }
    // A lowercase alias shared by kr216/kr232 is found too.
    CHECK(krdbg::instruction_help("clr").has_value());

    // `syscall` has a shared (kr232) entry plus a kr32 override: the target
    // chooses the right one, and Any follows the documented "shared wins" rule.
    const auto any_syscall = krdbg::instruction_help("syscall");
    const auto kr232_syscall = krdbg::instruction_help("syscall", InstructionTarget::Kr232);
    const auto kr32_syscall = krdbg::instruction_help("syscall", InstructionTarget::Kr32);
    CHECK(any_syscall && kr232_syscall && kr32_syscall);
    if (any_syscall && kr232_syscall && kr32_syscall) {
        CHECK_EQ(any_syscall->signature, kr232_syscall->signature);
        CHECK_EQ(kr232_syscall->signature, std::string("syscall"));
        CHECK_EQ(kr32_syscall->signature, std::string("SYSCALL <vector>"));
        CHECK(any_syscall->description != kr32_syscall->description);
    }
}

// ---------------------------------------------------------------------------
// Whole-table audit
// ---------------------------------------------------------------------------

KRDBG_TEST(instruction_help_entries_are_well_formed_and_unique) {
    const std::vector<InstructionHelpEntry> entries = krdbg::instruction_help_entries();
    CHECK(!entries.empty());
    if (entries.empty()) {
        return;
    }
    std::vector<std::string> seen;
    seen.reserve(entries.size());
    int shared = 0;
    int kr32 = 0;
    int kr216 = 0;
    int kr232 = 0;
    for (const InstructionHelpEntry& entry : entries) {
        const std::string context = "table entry '" + std::string(entry.mnemonic) +
                                    "' (" + target_label(entry.target) + ")";
        expect(!entry.mnemonic.empty(), context + ": empty mnemonic");
        expect(entry.mnemonic == ascii_lower(entry.mnemonic),
               context + ": mnemonic key is not normalized to lowercase");
        expect(entry.mnemonic.find(' ') == std::string_view::npos,
               context + ": mnemonic key contains whitespace");
        check_help_fields(context, entry.help, entry.mnemonic);

        // The stored record must round-trip through the public lookup.
        const std::optional<InstructionHelp> looked_up =
            krdbg::instruction_help(entry.mnemonic, entry.target);
        expect(looked_up.has_value(), context + ": lookup failed for its own entry");
        if (looked_up) {
            CHECK_EQ(looked_up->name, entry.help.name);
            CHECK_EQ(looked_up->signature, entry.help.signature);
            CHECK_EQ(looked_up->description, entry.help.description);
        }

        const std::string key = std::string(entry.mnemonic) + "|" + target_label(entry.target);
        expect(std::find(seen.begin(), seen.end(), key) == seen.end(),
               context + ": duplicate (mnemonic, target) entry");
        seen.push_back(key);

        switch (entry.target) {
        case InstructionTarget::Any: ++shared; break;
        case InstructionTarget::Kr32: ++kr32; break;
        case InstructionTarget::Kr216: ++kr216; break;
        case InstructionTarget::Kr232: ++kr232; break;
        }
    }
    // Shared rows cover both 16/32-bit VMs; the kr32 list is explicit. This
    // is a sanity floor against an accidentally empty or truncated table.
    expect(shared >= 90, "expected at least 90 shared entries, got " + std::to_string(shared));
    expect(kr32 >= 130, "expected at least 130 kr32 entries, got " + std::to_string(kr32));
    expect(shared + kr32 + kr216 + kr232 == static_cast<int>(entries.size()),
           "target counts do not add up to the table size");
}

KRDBG_TEST(instruction_help_table_has_no_orphan_entries) {
    // Every explicit table record must be covered by one of the per-VM sweeps
    // (emitted lists plus documented aliases). An orphan would mean a row no
    // test exercises and possibly a sign of a stale/duplicate spelling.
    auto contains = [](const auto& list, std::string_view wanted) {
        for (const std::string_view item : list) {
            if (ascii_lower(item) == ascii_lower(wanted)) {
                return true;
            }
        }
        return false;
    };
    for (const InstructionHelpEntry& entry : krdbg::instruction_help_entries()) {
        bool covered = false;
        switch (entry.target) {
        case InstructionTarget::Any:
            covered = contains(kKr232Mnemonics, entry.mnemonic) ||
                      contains(kKr216Mnemonics, entry.mnemonic) ||
                      contains(kKr32Mnemonics, entry.mnemonic) ||
                      contains(kSharedAliases, entry.mnemonic) ||
                      contains(kKr32Aliases, entry.mnemonic);
            break;
        case InstructionTarget::Kr32:
            covered = contains(kKr32Mnemonics, entry.mnemonic) ||
                      contains(kKr32Aliases, entry.mnemonic);
            break;
        case InstructionTarget::Kr216:
            covered = contains(kKr216Mnemonics, entry.mnemonic) ||
                      contains(kSharedAliases, entry.mnemonic);
            break;
        case InstructionTarget::Kr232:
            covered = contains(kKr232Mnemonics, entry.mnemonic) ||
                      contains(kSharedAliases, entry.mnemonic);
            break;
        }
        expect(covered, "orphan instruction-help entry '" + std::string(entry.mnemonic) +
                            "' (" + target_label(entry.target) + ")");
    }
}

// ---------------------------------------------------------------------------
// Per-VM completeness sweeps
// ---------------------------------------------------------------------------

KRDBG_TEST(instruction_help_covers_every_kr232_mnemonic) {
    sweep_mnemonics("kr232", InstructionTarget::Kr232, kKr232Mnemonics);
    // The shared fallback entries for the invalid decodes are explicit, not
    // an absent lookup: both .byte and .word resolve for every VM.
    CHECK(krdbg::instruction_help(".byte", InstructionTarget::Kr232).has_value());
    CHECK(krdbg::instruction_help(".word", InstructionTarget::Kr232).has_value());
}

KRDBG_TEST(instruction_help_covers_every_kr216_mnemonic) {
    sweep_mnemonics("kr216", InstructionTarget::Kr216, kKr216Mnemonics);
    CHECK(krdbg::instruction_help(".byte", InstructionTarget::Kr216).has_value());
    CHECK(krdbg::instruction_help(".word", InstructionTarget::Kr216).has_value());
}

KRDBG_TEST(instruction_help_covers_every_kr32_mnemonic) {
    sweep_mnemonics("kr32", InstructionTarget::Kr32, kKr32Mnemonics);
    // Every emitted row's help must be target-specific (uppercase signature)
    // rather than the shared lowercase row: kr32's operand shapes differ for
    // many of the same names.
    for (const std::string_view mnemonic : kKr32Mnemonics) {
        const std::optional<InstructionHelp> help =
            krdbg::instruction_help(mnemonic, InstructionTarget::Kr32);
        if (!help) {
            continue;
        }
        CHECK(help->signature.find(mnemonic) == 0);
    }
}

KRDBG_TEST(instruction_help_shared_entries_agree_between_kr216_and_kr232) {
    // Every kr216 mnemonic is in the shared table; its help must be identical
    // for kr216 and kr232 (there is no 16/32-bit-specific help text).
    for (const std::string_view mnemonic : kKr216Mnemonics) {
        const auto kr216 = krdbg::instruction_help(mnemonic, InstructionTarget::Kr216);
        const auto kr232 = krdbg::instruction_help(mnemonic, InstructionTarget::Kr232);
        CHECK(kr216.has_value());
        CHECK(kr232.has_value());
        if (kr216 && kr232) {
            CHECK_EQ(kr216->name, kr232->name);
            CHECK_EQ(kr216->signature, kr232->signature);
            CHECK_EQ(kr216->description, kr232->description);
        }
    }
}

KRDBG_TEST(instruction_help_covers_every_condition_variant) {
    for (const ConditionCase& condition : kConditions) {
        for (const InstructionTarget target :
             {InstructionTarget::Kr216, InstructionTarget::Kr232}) {
            const std::string branch = std::string("b") + condition.suffix;
            const InstructionHelp branch_help =
                require_help(branch, target, "branch condition");
            CHECK_EQ(branch_help.name, std::string(condition.branch_name));
            CHECK_EQ(branch_help.signature, branch + " <offset>");
            CHECK_EQ(branch_help.description,
                     std::string(condition.branch_name) + " to PC + offset");

            const std::string set = std::string("set") + condition.suffix;
            const InstructionHelp set_help = require_help(set, target, "set condition");
            CHECK_EQ(set_help.name, std::string(condition.set_name));
            CHECK_EQ(set_help.signature, set + " <dest>");
            const std::string when = std::string(condition.set_name).substr(7);
            CHECK_EQ(set_help.description,
                     "Set dest to 1 when " + when + ", otherwise 0");
        }

        const std::string jump = condition.kr32;
        const InstructionHelp jump_help =
            require_help(jump, InstructionTarget::Kr32, "kr32 jump condition");
        CHECK_EQ(jump_help.name, std::string(condition.jump_name));
        CHECK_EQ(jump_help.signature, jump + " <target>");
    }

    // The two condition rows that are not b<cond>/set<cond>: kr32's reserved
    // condition 15, and the kr232/kr216 unconditional BRA.
    const InstructionHelp reserved =
        require_help("J??", InstructionTarget::Kr32, "reserved condition");
    CHECK_EQ(reserved.name, std::string("Jump if Invalid Condition"));
    CHECK_EQ(reserved.signature, std::string("J?? <target>"));
    CHECK(reserved.description.find("never taken") != std::string::npos);

    for (const InstructionTarget target :
         {InstructionTarget::Kr216, InstructionTarget::Kr232}) {
        const InstructionHelp bra = require_help("bra", target, "unconditional branch");
        CHECK_EQ(bra.name, std::string("Branch Always"));
        CHECK_EQ(bra.signature, std::string("bra <offset>"));
        CHECK_EQ(bra.description, std::string("Branch Always to PC + offset"));
    }
}

KRDBG_TEST(instruction_help_covers_every_fp_suffix_and_tile_form) {
    // Each kr32 .S row has a matching .D row, both explicit, with the
    // precision in the name and the matching suffix in the signature.
    for (const char* base : kFpBases) {
        for (const char* suffix : {".S", ".D"}) {
            const std::string mnemonic = std::string(base) + suffix;
            const InstructionHelp help =
                require_help(mnemonic, InstructionTarget::Kr32, "fp suffix");
            const std::string precision =
                std::string(suffix) == ".S" ? "Single" : "Double";
            CHECK(help.name.find(precision) != std::string::npos);
            CHECK(help.signature.find(mnemonic) == 0);
            CHECK(help.description.find(std::string(suffix) == ".S" ? "single"
                                                                    : "double") !=
                  std::string::npos);
        }
    }

    // Tile forms and their kr32-only spelling.
    for (const std::string_view mnemonic : {"MLOAD", "VLOAD", "MSTORE", "VSTORE",
                                            "MMUL", "MMAC", "MVEC", "MTRANS",
                                            "VDOT", "MPUSH", "MPOP", "MDROP"}) {
        const InstructionHelp help =
            require_help(mnemonic, InstructionTarget::Kr32, "tile");
        CHECK(!help.name.empty());
    }
    // The uppercase kr32 FP forms and the shared lowercase forms are different
    // rows: `fadd` is the 2-operand binary64 form, FADD.S/D are the 3-operand
    // single/double forms.
    const InstructionHelp shared_fadd =
        require_help("fadd", InstructionTarget::Kr232, "shared fadd");
    CHECK_EQ(shared_fadd.signature, std::string("fadd <dest>, <src>"));
    const InstructionHelp kr32_fadd =
        require_help("FADD.S", InstructionTarget::Kr32, "kr32 fadd");
    CHECK_EQ(kr32_fadd.signature, std::string("FADD.S <dest>, <src1>, <src2>"));
}

KRDBG_TEST(instruction_help_covers_aliases_and_invalid_fallbacks) {
    for (const std::string_view alias : kKr32Aliases) {
        const InstructionHelp help =
            require_help(alias, InstructionTarget::Kr32, "kr32 alias");
        check_help_fields("kr32 alias " + std::string(alias), help, alias);
    }
    for (const std::string_view alias : kSharedAliases) {
        for (const InstructionTarget target :
             {InstructionTarget::Kr216, InstructionTarget::Kr232}) {
            const InstructionHelp help =
                require_help(alias, target, "shared alias");
            check_help_fields("shared alias " + std::string(alias), help, alias);
            CHECK(help.description.find("alias") != std::string::npos);
        }
    }

    // Every invalid-encoding spelling the adapters/disassembler can render has
    // an explicit, descriptive row rather than a raw-mnemonic tooltip.
    const InstructionHelp byte_help =
        require_help(".byte", InstructionTarget::Kr232, "byte fallback");
    CHECK_EQ(byte_help.signature, std::string(".byte <value>"));
    CHECK(byte_help.name.find("Invalid") != std::string::npos);
    CHECK(byte_help.description.find("Reserved or invalid") != std::string::npos);

    const InstructionHelp word_help =
        require_help(".word", InstructionTarget::Kr32, "word fallback");
    CHECK_EQ(word_help.signature, std::string(".word <value>"));
    CHECK(word_help.name.find("Invalid") != std::string::npos);
    CHECK(word_help.description.find("Reserved or invalid") != std::string::npos);

    // The two malformed-sentinel rows the disassembler itself prints.
    const InstructionHelp bitop =
        require_help("BITOP?", InstructionTarget::Kr32, "bitop sentinel");
    CHECK_EQ(bitop.signature, std::string("BITOP?"));
    CHECK(bitop.description.find("illegal instruction") != std::string::npos);
    const InstructionHelp reserved =
        require_help("J??", InstructionTarget::Kr32, "jump sentinel");
    CHECK_EQ(reserved.signature, std::string("J?? <target>"));
    CHECK(reserved.description.find("never taken") != std::string::npos);

    // .long is the assembler's directive alias for the raw-word fallback.
    const InstructionHelp long_help =
        require_help(".long", InstructionTarget::Kr32, "long alias");
    CHECK_EQ(long_help.signature, std::string(".long <value>"));
    CHECK(long_help.description.find("Alias for .word") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Target-dependent rows
// ---------------------------------------------------------------------------

KRDBG_TEST(instruction_help_target_specific_forms_differ_where_the_vms_differ) {
    // `syscall`: kr232's short trap has no operand; kr32's takes a vector.
    const auto kr232_syscall = krdbg::instruction_help("syscall", InstructionTarget::Kr232);
    const auto kr32_syscall = krdbg::instruction_help("syscall", InstructionTarget::Kr32);
    CHECK(kr232_syscall && kr32_syscall);
    if (kr232_syscall && kr32_syscall) {
        CHECK_EQ(kr232_syscall->signature, std::string("syscall"));
        CHECK_EQ(kr32_syscall->signature, std::string("SYSCALL <vector>"));
        CHECK(kr232_syscall->description.find("Trap") != std::string::npos);
        CHECK(kr32_syscall->description.find("host service") != std::string::npos);
    }

    // Unary on kr216/kr232, two-operand on kr32.
    for (const std::string_view mnemonic : {"not", "neg"}) {
        const auto shared = krdbg::instruction_help(mnemonic, InstructionTarget::Kr232);
        const auto upper = krdbg::instruction_help(mnemonic, InstructionTarget::Kr32);
        CHECK(shared && upper);
        if (shared && upper) {
            CHECK_EQ(shared->signature, std::string(mnemonic) + " <dest>");
            CHECK_EQ(upper->signature, ascii_upper(mnemonic) + " <dest>, <src>");
            CHECK(shared->signature != upper->signature);
            CHECK(shared->description != upper->description);
        }
    }

    // Two-operand dest+src ALU on kr216/kr232, three-operand dest+src1+src2 on kr32.
    for (const std::string_view mnemonic :
         {"add", "sub", "and", "or", "xor", "mul", "mulh", "div", "divs", "shl", "shr",
          "sar"}) {
        const auto shared = krdbg::instruction_help(mnemonic, InstructionTarget::Kr216);
        const auto upper = krdbg::instruction_help(mnemonic, InstructionTarget::Kr32);
        CHECK(shared && upper);
        if (shared && upper) {
            CHECK_EQ(shared->signature, std::string(mnemonic) + " <dest>, <src>");
            CHECK_EQ(upper->signature,
                     ascii_upper(mnemonic) + " <dest>, <src1>, <src2>");
        }
    }
    // CMP is two-operand in every VM, but kr32 does not name a destination.
    CHECK_EQ(require_help("cmp", InstructionTarget::Kr232, "cmp").signature,
             std::string("cmp <dest>, <src>"));
    CHECK_EQ(require_help("CMP", InstructionTarget::Kr32, "CMP").signature,
             std::string("CMP <src1>, <src2>"));

    // Branch family differs in name style between the 16/32-bit VMs and kr32.
    CHECK_EQ(require_help("beq", InstructionTarget::Kr232, "beq").name,
             std::string("Branch Equal"));
    CHECK_EQ(require_help("JZ", InstructionTarget::Kr32, "JZ").name,
             std::string("Jump if Zero"));

    // The kr32 FP escape is flat and precision-suffixed; the shared binary64
    // forms are not.
    CHECK(!krdbg::instruction_help("FADD.S", InstructionTarget::Kr216).has_value());
    CHECK(krdbg::instruction_help("fadd", InstructionTarget::Kr216).has_value());
    CHECK(krdbg::instruction_help("FADD.S", InstructionTarget::Kr32).has_value());

    // Shared entries keep the lowercase spelling for both 16/32-bit VMs.
    for (const InstructionTarget target :
         {InstructionTarget::Kr216, InstructionTarget::Kr232}) {
        CHECK_EQ(require_help("jmp", target, "jmp").signature,
                 std::string("jmp <target>"));
        CHECK_EQ(require_help("call", target, "call").signature,
                 std::string("call <target>"));
        CHECK_EQ(require_help("ret", target, "ret").signature, std::string("ret"));
    }
    CHECK_EQ(require_help("JMP", InstructionTarget::Kr32, "JMP").signature,
             std::string("JMP <target>"));
    CHECK_EQ(require_help("CALL", InstructionTarget::Kr32, "CALL").signature,
             std::string("CALL <target>"));
    CHECK_EQ(require_help("RET", InstructionTarget::Kr32, "RET").signature,
             std::string("RET"));

    // MOV exists in all three, but kr32's signature carries its own spelling.
    CHECK_EQ(require_help("mov", InstructionTarget::Kr232, "mov").signature,
             std::string("mov <dest>, <src>"));
    CHECK_EQ(require_help("MOV", InstructionTarget::Kr32, "MOV").signature,
             std::string("MOV <dest>, <src>"));
    CHECK_EQ(require_help("MOV", InstructionTarget::Kr32, "MOV").name,
             require_help("mov", InstructionTarget::Kr232, "mov").name);
}

// ---------------------------------------------------------------------------
// Tooltip formatting
// ---------------------------------------------------------------------------

KRDBG_TEST(instruction_help_formats_actual_signature_and_description) {
    const InstructionHelp help = require_help("st", InstructionTarget::Kr232, "st");
    const std::string text =
        krdbg::format_instruction_help("st [r2+0x4], r1", "st", InstructionTarget::Kr232);
    const std::vector<std::string_view> lines = lines_of(text);
    CHECK_EQ(lines.size(), std::size_t(3));
    if (lines.size() == 3) {
        CHECK_EQ(std::string(lines[0]), std::string("st [r2+0x4], r1"));
        CHECK_EQ(std::string(lines[1]), help.signature);
        CHECK_EQ(std::string(lines[2]), help.description);
    }

    // The actual text is preserved verbatim, including a symbol comment that
    // the caller appended; the signature stays the canonical placeholder form.
    const std::string with_comment =
        krdbg::format_instruction_help("JZ 0x00400008  ; done", "JZ", "kr32");
    const std::vector<std::string_view> comment_lines = lines_of(with_comment);
    CHECK_EQ(comment_lines.size(), std::size_t(3));
    if (comment_lines.size() == 3) {
        CHECK_EQ(std::string(comment_lines[0]),
                 std::string("JZ 0x00400008  ; done"));
        CHECK_EQ(std::string(comment_lines[1]), std::string("JZ <target>"));
        CHECK_EQ(std::string(comment_lines[2]),
                 std::string("Jump to target when Z = 1"));
    }

    // Uppercase actual (kr32) and lowercase lookup spelling both work.
    const std::string uppercase = krdbg::format_instruction_help(
        "FADD.S F1, F2, F3", "fadd.s", InstructionTarget::Kr32);
    const std::vector<std::string_view> fp_lines = lines_of(uppercase);
    CHECK_EQ(fp_lines.size(), std::size_t(3));
    if (fp_lines.size() == 3) {
        CHECK_EQ(std::string(fp_lines[0]), std::string("FADD.S F1, F2, F3"));
        CHECK_EQ(std::string(fp_lines[1]),
                 std::string("FADD.S <dest>, <src1>, <src2>"));
        CHECK(fp_lines[2].find("single precision") != std::string_view::npos);
    }

    // An empty actual yields signature + description (no blank or duplicate line).
    const std::string no_actual =
        krdbg::format_instruction_help("", "st", InstructionTarget::Kr232);
    const std::vector<std::string_view> no_actual_lines = lines_of(no_actual);
    CHECK_EQ(no_actual_lines.size(), std::size_t(2));
    if (no_actual_lines.size() == 2) {
        CHECK_EQ(std::string(no_actual_lines[0]), help.signature);
        CHECK_EQ(std::string(no_actual_lines[1]), help.description);
    }

    // No known instruction formats to a single bare raw line: every emitted
    // mnemonic on every VM yields exactly the 3-line form, with line 2 equal
    // to the table signature and line 3 equal to the table description.
    const auto sweep_tooltip = [](const char* label, InstructionTarget target,
                                  const auto& mnemonics) {
        for (const std::string_view mnemonic : mnemonics) {
            const std::string actual = std::string(mnemonic) + " 0x0";
            const std::string tooltip =
                krdbg::format_instruction_help(actual, mnemonic, target);
            const std::vector<std::string_view> out = lines_of(tooltip);
            const std::string context =
                std::string(label) + " " + std::string(mnemonic) + " tooltip";
            expect(out.size() == 3, context + ": expected 3 lines, got " +
                                          std::to_string(out.size()));
            if (out.size() != 3) {
                continue;
            }
            const InstructionHelp help = require_help(mnemonic, target, context);
            expect(std::string(out[0]) == actual,
                   context + ": line 1 is not the actual instruction text");
            expect(std::string(out[1]) == help.signature,
                   context + ": line 2 is not the canonical signature");
            expect(std::string(out[2]) == help.description,
                   context + ": line 3 is not the description");
            expect(out[2] != out[0] && out[2] != out[1],
                   context + ": tooltip is only the raw instruction/signature");
        }
    };
    sweep_tooltip("kr232", InstructionTarget::Kr232, kKr232Mnemonics);
    sweep_tooltip("kr216", InstructionTarget::Kr216, kKr216Mnemonics);
    sweep_tooltip("kr32", InstructionTarget::Kr32, kKr32Mnemonics);
}

KRDBG_TEST(instruction_help_tooltip_unknown_mnemonic_has_a_generic_fallback) {
    const std::string text =
        krdbg::format_instruction_help("zzz r1, r2", "zzz", InstructionTarget::Kr232);
    const std::vector<std::string_view> lines = lines_of(text);
    CHECK_EQ(lines.size(), std::size_t(2));
    if (lines.size() == 2) {
        CHECK_EQ(std::string(lines[0]), std::string("zzz r1, r2"));
        CHECK(lines[1].find("Unknown instruction") != std::string_view::npos);
    }
    // The unknown text is not just the raw instruction line.
    CHECK(text != std::string("zzz r1, r2"));
    CHECK(text.find("zzz r1, r2\n") == 0);

    // With nothing to show, the fallback is the generic explanation alone.
    const std::string empty = krdbg::format_instruction_help("", "zzz", InstructionTarget::Kr32);
    CHECK(empty.find("Unknown instruction") != std::string::npos);
    CHECK(empty.find('\n') == std::string::npos);

    // And an unknown target id behaves like Any rather than failing.
    const std::string via_unknown_id =
        krdbg::format_instruction_help("st [r2], r1", "st", "not-a-vm");
    CHECK(via_unknown_id.find("st <dest>, <src>") != std::string::npos);
    CHECK(via_unknown_id.find("Store into dest the value from src") != std::string::npos);
}
