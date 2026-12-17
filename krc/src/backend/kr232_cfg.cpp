#include "backend/kr232_cfg.h"

#include <array>
#include <cctype>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "backend/machine_cfg.h"
#include "debug/debug_record_text.h"

namespace krc::backend {

namespace {

using machine::InstructionFlow;

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

std::string_view without_comment(std::string_view text) {
    const auto comment = text.find(';');
    return comment == std::string_view::npos ? text : text.substr(0, comment);
}

std::string_view mnemonic_of(std::string_view line) {
    const auto space = line.find_first_of(" \t");
    return space == std::string_view::npos ? line : line.substr(0, space);
}

std::vector<std::string_view> operands_of(std::string_view line) {
    std::vector<std::string_view> operands;
    const auto space = line.find_first_of(" \t");
    if (space == std::string_view::npos) {
        return operands;
    }
    auto rest = line.substr(space + 1);
    while (true) {
        const auto comma = rest.find(',');
        operands.push_back(trim(comma == std::string_view::npos
                                    ? rest
                                    : rest.substr(0, comma)));
        if (comma == std::string_view::npos) {
            break;
        }
        rest = rest.substr(comma + 1);
    }
    return operands;
}

bool parse_register_operand(std::string_view text, int& number) {
    text = trim(text);
    if (text.size() < 2 || text.front() != 'r') {
        return false;
    }
    int value = 0;
    for (std::size_t index = 1; index < text.size(); ++index) {
        if (!std::isdigit(static_cast<unsigned char>(text[index]))) {
            return false;
        }
        value = value * 10 + (text[index] - '0');
    }
    number = value;
    return true;
}

std::vector<int> registers_in(std::string_view text) {
    std::vector<int> registers;
    for (std::size_t index = 0; index < text.size();) {
        if (text[index] != 'r' ||
            (index > 0 && std::isalnum(static_cast<unsigned char>(text[index - 1])))) {
            ++index;
            continue;
        }
        std::size_t end = index + 1;
        int value = 0;
        while (end < text.size() &&
               std::isdigit(static_cast<unsigned char>(text[end]))) {
            value = value * 10 + (text[end] - '0');
            ++end;
        }
        if (end > index + 1) {
            registers.push_back(value);
            index = end;
        } else {
            ++index;
        }
    }
    return registers;
}

bool is_load(std::string_view mnemonic) {
    return mnemonic == "ld" || mnemonic == "ldbu" || mnemonic == "ldbs" ||
           mnemonic == "ldhu" || mnemonic == "ldhs";
}

bool is_arithmetic(std::string_view mnemonic) {
    return mnemonic == "add" || mnemonic == "sub" || mnemonic == "mul" ||
           mnemonic == "div" || mnemonic == "divs" || mnemonic == "mod" ||
           mnemonic == "mods" || mnemonic == "and" || mnemonic == "or" ||
           mnemonic == "xor" || mnemonic == "shl" || mnemonic == "shr" ||
           mnemonic == "sar" || mnemonic == "neg" || mnemonic == "not";
}

std::vector<int> all_registers() {
    std::vector<int> registers;
    for (int register_number = 0; register_number < 16; ++register_number) {
        registers.push_back(register_number);
    }
    return registers;
}

// The frame slots named by `.debug_var <function> <name> <offset> <type> <size>`
// and `.debug_var_indirect <function> <name> <offset> <type> <size>` records,
// grouped by the function the record names. A debug record makes a slot
// observable to a debugger at any pc, so a store to one is part of the
// function's observable behaviour even when the emitted program never reloads
// it: the value is what a Variables window shows (and an indirect record's slot
// is the pointer home the debugger dereferences). The dead-store passes must
// therefore keep every store to a recorded slot of the function it scans
// (docs/register-promoted-locals.md §2.3; docs/symbol-verification-plan.md G4).
//
// The grouping is what makes the observable set the right one: every function
// numbers its frame from FP, so `-8` names an unrelated slot in two functions. A
// module-wide union of offsets kept a dead store in one function merely because a
// different function recorded the same displacement -- an accidental interaction
// that changed which stores survive whenever a layout change shifted an offset.
struct RecordedFrameSlots {
    // Every record in the module, used only for lines that precede the first
    // `.debug_function` (hand-written assembly with records but no function
    // markers keeps the old conservative behaviour).
    std::set<int> every_function;
    // A function with no record of its own matches no recorded slot. It is a
    // member, not a local of `collect_recorded_frame_slots`, because `per_line`
    // holds pointers to it.
    std::set<int> no_slots;
    std::map<std::string, std::set<int>> by_function;
    // The set that applies to each assembly line. Shared pointers are into
    // `every_function`/`by_function`, which are filled before this is assigned.
    std::vector<const std::set<int>*> per_line;
};

void collect_recorded_frame_slots(const std::vector<std::string>& lines,
                                  RecordedFrameSlots& recorded) {
    for (const auto& raw : lines) {
        const auto line = trim(raw);
        const auto is_record =
            line.rfind(".debug_var ", 0) == 0 ||
            line.rfind(".debug_var_indirect ", 0) == 0;
        if (!is_record) {
            continue;
        }
        std::istringstream stream{std::string(line)};
        std::string directive;
        std::string function;
        std::string name;
        std::string offset;
        stream >> directive >> function >> name >> offset;
        if (function.empty()) {
            continue;
        }
        char* stop = nullptr;
        const long slot = std::strtol(offset.c_str(), &stop, 10);
        if (stop == nullptr || *stop != '\0' || slot >= 0) {
            continue;
        }
        recorded.by_function[function].insert(static_cast<int>(slot));
        recorded.every_function.insert(static_cast<int>(slot));
    }

    const std::set<int>* current = &recorded.every_function;
    recorded.per_line.assign(lines.size(), current);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto line = trim(lines[index]);
        if (line.rfind(".debug_function ", 0) == 0) {
            std::istringstream stream{std::string(line)};
            std::string directive;
            std::string display_name;
            std::string symbol;
            stream >> directive;
            // The display name may be quoted (`"S::operator bool"`); skip it as
            // one field so the symbol that follows is read correctly.
            krc::debug::read_debug_name(stream, display_name);
            stream >> symbol;
            const auto found = recorded.by_function.find(symbol);
            current = found == recorded.by_function.end() ? &recorded.no_slots
                                                          : &found->second;
        }
        recorded.per_line[index] = current;
    }
}

InstructionFlow analyze(std::string_view raw) {
    InstructionFlow flow;
    const auto line = trim(without_comment(raw));
    if (line.empty()) {
        return flow;
    }
    const auto mnemonic = mnemonic_of(line);
    const auto operands = operands_of(line);

    if (mnemonic == "mov") {
        int destination = 0;
        if (!operands.empty() && parse_register_operand(operands[0], destination)) {
            flow.defs.push_back(destination);
        }
        if (operands.size() > 1) {
            const auto sources = registers_in(operands[1]);
            flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        }
        return flow;
    }
    if (is_load(mnemonic)) {
        int destination = 0;
        if (!operands.empty() && parse_register_operand(operands[0], destination)) {
            flow.defs.push_back(destination);
        }
        if (operands.size() > 1) {
            const auto sources = registers_in(operands[1]);
            flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        }
        return flow;
    }
    if (mnemonic == "st" || mnemonic == "stb" || mnemonic == "stw") {
        const auto sources = registers_in(line.substr(mnemonic.size()));
        flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        return flow;
    }
    if (is_arithmetic(mnemonic)) {
        int destination = 0;
        if (!operands.empty() && parse_register_operand(operands[0], destination)) {
            flow.defs.push_back(destination);
            flow.uses.push_back(destination);
        }
        const auto sources = registers_in(line.substr(mnemonic.size()));
        flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        return flow;
    }
    if (mnemonic == "cmp") {
        const auto sources = registers_in(line.substr(mnemonic.size()));
        flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        return flow;
    }
    if (mnemonic == "push") {
        const auto sources = registers_in(line.substr(mnemonic.size()));
        flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        return flow;
    }
    if (mnemonic == "pop") {
        int destination = 0;
        if (!operands.empty() && parse_register_operand(operands[0], destination)) {
            flow.defs.push_back(destination);
        }
        return flow;
    }
    if (mnemonic == "call") {
        flow.uses = all_registers();
        return flow;
    }
    if (mnemonic == "ret") {
        flow.uses.push_back(2);
        flow.falls_through = false;
        return flow;
    }
    if (mnemonic == "halt") {
        flow.falls_through = false;
        return flow;
    }
    if (mnemonic == "jmp" || mnemonic == "bra") {
        if (!operands.empty()) {
            int target_register = 0;
            const auto target = trim(operands[0]);
            if (parse_register_operand(target, target_register) ||
                (!target.empty() && target.front() == '[')) {
                // An indirect jump is a tail call: it reads the call target and
                // every argument register, and control does not fall through.
                flow.uses = all_registers();
            } else {
                flow.targets.push_back(std::string(target));
            }
        }
        flow.falls_through = false;
        return flow;
    }
    if (mnemonic.size() > 1 && mnemonic.front() == 'b') {
        if (!operands.empty()) {
            flow.targets.push_back(std::string(operands[0]));
        }
        return flow;
    }
    if (mnemonic == "enter" || mnemonic == "leave" || mnemonic == "nop") {
        return flow;
    }
    if (mnemonic == "lea") {
        int destination = 0;
        if (!operands.empty() && parse_register_operand(operands[0], destination)) {
            flow.defs.push_back(destination);
        }
        if (operands.size() > 1) {
            const auto sources = registers_in(operands[1]);
            flow.uses.insert(flow.uses.end(), sources.begin(), sources.end());
        }
        return flow;
    }
    flow.uses = all_registers();
    return flow;
}

constexpr int kAnyFrameSlot = -1000000;

struct FrameAddressState {
    bool valid = false;
    int offset = 0;
    bool operator==(const FrameAddressState&) const = default;
};

bool parse_frame_slot(std::string_view address, int& slot) {
    address = trim(address);
    if (address.size() < 5 || address.rfind("[r13", 0) != 0) {
        return false;
    }
    auto body = address.substr(4);
    if (!body.empty() && body.front() == ' ') {
        body = trim(body);
    }
    if (body.size() < 2 || body.back() != ']') {
        return false;
    }
    body = body.substr(0, body.size() - 1);
    char* stop = nullptr;
    const std::string body_value(body);
    const long value = std::strtol(body_value.c_str(), &stop, 0);
    if (stop == nullptr || *stop != '\0' || value >= 0) {
        return false;
    }
    slot = static_cast<int>(value);
    return true;
}

InstructionFlow analyze_slots(std::string_view raw) {
    InstructionFlow flow;
    const auto line = trim(without_comment(raw));
    if (line.empty()) {
        return flow;
    }
    const auto mnemonic = mnemonic_of(line);
    const auto operands = operands_of(line);
    const auto is_frame_load = [&](std::size_t address_operand) {
        if (operands.size() <= address_operand) {
            return false;
        }
        int slot = 0;
        if (parse_frame_slot(operands[address_operand], slot)) {
            flow.uses.push_back(slot);
            return true;
        }
        const auto address = trim(operands[address_operand]);
        if (!address.empty() && address.front() == '#') {
            return true;
        }
        flow.uses.push_back(kAnyFrameSlot);
        return true;
    };
    if (mnemonic == "st" || mnemonic == "stb" || mnemonic == "stw") {
        int slot = 0;
        if (!operands.empty() && parse_frame_slot(operands[0], slot)) {
            flow.defs.push_back(slot);
        }
        return flow;
    }
    if (is_load(mnemonic)) {
        static_cast<void>(is_frame_load(1));
        return flow;
    }
    if (mnemonic == "call") {
        flow.uses.push_back(kAnyFrameSlot);
        return flow;
    }
    if (mnemonic == "ret" || mnemonic == "halt" || mnemonic == "jmp" ||
        mnemonic == "bra" || (mnemonic.size() > 1 && mnemonic.front() == 'b') ||
        mnemonic == "enter" || mnemonic == "leave" || mnemonic == "nop" ||
        mnemonic == "mov" || mnemonic == "cmp" || mnemonic == "push" ||
        mnemonic == "pop" || is_arithmetic(mnemonic) || mnemonic == "lea") {
        return flow;
    }
    flow.uses.push_back(kAnyFrameSlot);
    return flow;
}

bool is_removable_definition(std::string_view line, int& destination) {    const auto text = trim(without_comment(line));
    const auto mnemonic = mnemonic_of(text);
    const auto operands = operands_of(text);
    if (operands.empty() || !parse_register_operand(operands[0], destination)) {
        return false;
    }
    if (destination == 0 || destination == 1 || destination == 13 ||
        destination == 14 || destination == 15) {
        return false;
    }
    if (mnemonic == "mov") {
        return true;
    }
    if (!is_load(mnemonic) || operands.size() < 2) {
        return false;
    }
    const auto address = trim(operands[1]);
    if (!address.empty() && address.front() == '#') {
        return true;
    }
    return address.rfind("[r13", 0) == 0 || address.rfind("[sp", 0) == 0;
}

}  // namespace

std::string eliminate_dead_register_definitions(std::string_view assembly) {
    std::vector<std::string> lines;
    {
        std::string line;
        std::string text(assembly);
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find('\n', start);
            line = text.substr(start, end == std::string::npos
                                          ? std::string::npos
                                          : end - start);
            lines.push_back(line);
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }

    auto flow = machine::build_control_flow(lines, analyze);
    machine::compute_liveness(flow);

    std::vector<bool> dead(lines.size(), false);
    for (const auto& block : flow.blocks) {
        std::set<int> live(block.live_out.begin(), block.live_out.end());
        for (auto position = block.instructions.size(); position-- > 0;) {
            const auto line_index = block.instructions[position];
            const auto line = lines[line_index];
            const auto effects = analyze(line);
            int destination = -1;
            if (is_removable_definition(line, destination) &&
                live.find(destination) == live.end() && destination != 8 &&
                destination != 9 && destination != 10 && destination != 12) {
                // R9/R10 are callee-saved and a function restores them
                // immediately before LEAVE. No later instruction reads them,
                // but dropping the restore would corrupt every caller.
                dead[line_index] = true;
                continue;
            }
            for (const auto def : effects.defs) {
                live.erase(def);
            }
            for (const auto use : effects.uses) {
                live.insert(use);
            }
        }
    }

    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

bool parse_immediate_operand(std::string_view text, int& value) {
    text = trim(text);
    if (text.empty() || text.front() != '#') {
        return false;
    }
    char* stop = nullptr;
    const std::string immediate(text.substr(1));
    const long parsed = std::strtol(immediate.c_str(), &stop, 0);
    if (stop == nullptr || *stop != '\0') {
        return false;
    }
    value = static_cast<int>(parsed);
    return true;
}

bool register_destination(std::string_view line, int& destination) {    const auto text = trim(without_comment(line));
    const auto mnemonic = mnemonic_of(text);
    const auto operands = operands_of(text);
    if (operands.empty()) {
        return false;
    }
    if (mnemonic != "mov" && mnemonic != "lea" && !is_load(mnemonic) &&
        !is_arithmetic(mnemonic) && mnemonic != "pop") {
        return false;
    }
    return parse_register_operand(operands[0], destination);
}

// --- frame-alias analysis -------------------------------------------------
//
// One function's frame slots are invisible to pointers unless that function
// forms their addresses. Compiler-emitted code forms a frame address only via
// `mov rD, r13; add/sub rD, #N`, `lea rD, [r13±N]`, a copy of such a register,
// or an address based on one. A direct `[r13-N]` access is not an escape. A
// region beginning at `.debug_function` is compiler output and is analysed this
// way; hand-written assembly (no `.debug_function` marker) keeps the old
// conservative rule that any pointer access may observe any slot.
//
// The set records slot offsets (the negative numbers in `[r13-N]`), and only
// the base offset of each formed address is recorded. Interior words of an
// aggregate are only reached through that address, never by a direct
// `[r13-N]` access, so they need no separate entry: a direct store to a word
// is either a base access or not part of any address-taken object.
struct FrameAliasInfo {
    bool compiler_function = false;
    // An EH function is entered at its landing pad by the unwinder, an edge the
    // text CFG does not model. Its prologue saves R8/R9/R10/R12 for the pad and
    // its saved slots are often never read by the emitted text; the old
    // conservative rules must keep them. Such a region keeps the conservative
    // slot analysis and the all-predecessors-ready join.
    bool conservative = false;
    std::set<int> slots;
};

struct ParsedAddress {
    bool ok = false;
    int base = -1;
    int displacement = 0;
};

ParsedAddress parse_address_operand(std::string_view text) {
    ParsedAddress result;
    text = trim(text);
    if (text.size() < 3 || text.front() != '[' || text.back() != ']') {
        return result;
    }
    const auto body = text.substr(1, text.size() - 2);
    if (body.size() < 2 || body.front() != 'r' ||
        !std::isdigit(static_cast<unsigned char>(body[1]))) {
        return result;
    }
    int base = 0;
    std::size_t cursor = 1;
    while (cursor < body.size() &&
           std::isdigit(static_cast<unsigned char>(body[cursor]))) {
        base = base * 10 + (body[cursor] - '0');
        ++cursor;
    }
    int displacement = 0;
    if (cursor < body.size()) {
        if (body[cursor] != '+' && body[cursor] != '-') {
            return result;
        }
        const bool negative = body[cursor] == '-';
        ++cursor;
        if (cursor >= body.size()) {
            return result;
        }
        int magnitude = 0;
        while (cursor < body.size() &&
               std::isdigit(static_cast<unsigned char>(body[cursor]))) {
            magnitude = magnitude * 10 + (body[cursor] - '0');
            ++cursor;
        }
        if (cursor != body.size()) {
            return result;
        }
        displacement = negative ? -magnitude : magnitude;
    }
    result.ok = true;
    result.base = base;
    result.displacement = displacement;
    return result;
}

std::set<int> direct_frame_slots(const std::vector<std::string>& lines,
                                 std::size_t begin, std::size_t end) {
    std::set<int> slots;
    for (std::size_t index = begin; index < end; ++index) {
        const auto line = trim(without_comment(lines[index]));
        if (line.empty() || line.front() == '.' || line.front() == ';' ||
            line.front() == '#') {
            continue;
        }
        for (const auto operand : operands_of(line)) {
            int slot = 0;
            if (parse_frame_slot(operand, slot)) {
                slots.insert(slot);
            }
        }
    }
    return slots;
}

FrameAliasInfo collect_frame_aliases(const std::vector<std::string>& lines,
                                     std::size_t begin, std::size_t end) {
    FrameAliasInfo info;
    const auto first = begin < end ? trim(without_comment(lines[begin]))
                                   : std::string_view{};
    info.compiler_function = first.rfind(".debug_function ", 0) == 0;
    if (!info.compiler_function) {
        return info;
    }
    // EH functions carry a `.cpp_except` descriptor and their pad restores SP
    // with `lea r15, [r13-frame]`. Both are absent from ordinary functions and
    // mark a region where the conservative rules apply.
    for (std::size_t index = begin; index < end; ++index) {
        const auto line = trim(without_comment(lines[index]));
        if (line.rfind(".cpp_except", 0) == 0 ||
            line.rfind("lea r15, [r13-", 0) == 0) {
            info.conservative = true;
            break;
        }
    }
    std::array<std::optional<int>, 16> frame;
    frame.fill(std::nullopt);
    bool unknown = false;
    const auto mark = [&](int offset) {
        if (offset < 0) {
            info.slots.insert(offset);
        }
    };
    const auto invalidate = [&](int reg) {
        if (reg >= 0 && reg < 16) {
            frame[static_cast<std::size_t>(reg)].reset();
        }
    };
    const auto writes_register = [](std::string_view mnemonic) {
        return mnemonic == "add" || mnemonic == "sub" || mnemonic == "mul" ||
               mnemonic == "div" || mnemonic == "divs" || mnemonic == "mod" ||
               mnemonic == "mods" || mnemonic == "and" || mnemonic == "or" ||
               mnemonic == "xor" || mnemonic == "shl" || mnemonic == "shr" ||
               mnemonic == "sar" || mnemonic == "neg" || mnemonic == "not" ||
               mnemonic == "pop" || is_load(mnemonic) || mnemonic == "f2i" ||
               mnemonic == "f2u";
    };
    for (std::size_t index = begin; index < end && !unknown; ++index) {
        const auto raw = trim(lines[index]);
        if (raw.empty() || raw.front() == '.' || raw.front() == ';' ||
            raw.front() == '#') {
            continue;
        }
        const auto line = trim(without_comment(lines[index]));
        if (line.back() == ':' && line.find(' ') == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = mnemonic_of(line);
        const auto operands = operands_of(line);
        // Any r13 mention outside the recognised forms is treated as unknown,
        // which falls back to marking every direct slot of the function.
        if (line.find("r13") != std::string_view::npos &&
            line.find("[r13") == std::string_view::npos &&
            !(mnemonic == "mov" && operands.size() > 1 && operands[1] == "r13")) {
            unknown = true;
            break;
        }
        // A memory operand based on a register that holds a frame offset names
        // that slot (plus the displacement), which exposes it to a pointer.
        for (const auto operand : operands) {
            const auto address = parse_address_operand(operand);
            if (!address.ok || address.base == 13 || address.base < 0 ||
                address.base >= 16) {
                continue;
            }
            const auto held = frame[static_cast<std::size_t>(address.base)];
            if (held) {
                mark(*held + address.displacement);
            }
        }
        if (mnemonic == "mov" && operands.size() >= 2) {
            int destination = 0;
            if (parse_register_operand(operands[0], destination)) {
                std::optional<int> value;
                if (operands[1] == "r13") {
                    value = 0;
                } else {
                    int source = 0;
                    if (parse_register_operand(operands[1], source)) {
                        value = frame[static_cast<std::size_t>(source)];
                    }
                }
                frame[static_cast<std::size_t>(destination)] = value;
            }
            continue;
        }
        if (mnemonic == "lea" && operands.size() >= 2) {
            int destination = 0;
            if (parse_register_operand(operands[0], destination)) {
                const auto address = parse_address_operand(operands[1]);
                std::optional<int> value;
                if (address.ok && address.base == 13) {
                    value = address.displacement;
                    mark(address.displacement);
                } else if (address.ok && address.base >= 0 &&
                           address.base < 16) {
                    const auto held = frame[static_cast<std::size_t>(address.base)];
                    if (held) {
                        value = *held + address.displacement;
                        mark(*value);
                    }
                }
                frame[static_cast<std::size_t>(destination)] = value;
            }
            continue;
        }
        if ((mnemonic == "add" || mnemonic == "sub") && operands.size() >= 2) {
            int destination = 0;
            int immediate = 0;
            if (parse_register_operand(operands[0], destination)) {
                const auto held = frame[static_cast<std::size_t>(destination)];
                if (held && parse_immediate_operand(operands[1], immediate)) {
                    const int value =
                        *held + (mnemonic == "add" ? immediate : -immediate);
                    frame[static_cast<std::size_t>(destination)] = value;
                    mark(value);
                } else {
                    frame[static_cast<std::size_t>(destination)].reset();
                }
            }
            continue;
        }
        if (mnemonic == "call") {
            for (int reg = 2; reg <= 7; ++reg) {
                invalidate(reg);
            }
            continue;
        }
        if (mnemonic == "enter" || mnemonic == "leave") {
            for (int reg = 0; reg < 16; ++reg) {
                invalidate(reg);
            }
            continue;
        }
        if (writes_register(mnemonic) && !operands.empty()) {
            int destination = 0;
            if (parse_register_operand(operands[0], destination)) {
                invalidate(destination);
            }
        }
    }
    if (unknown) {
        info.slots = direct_frame_slots(lines, begin, end);
    }
    return info;
}

struct TextRegion {
    std::size_t begin = 0;
    std::size_t end = 0;
    FrameAliasInfo aliases;
};

// A region starts at each `.debug_function` record. Everything before the first
// record is hand-written/preamble text and keeps the conservative rules; the
// region beginning at a record is compiler output (the record's function). The
// trailing labels and directives of one function fall at the end of its region
// because the next function's record opens the next one; they carry no
// instruction, so the control flow is unaffected.
std::vector<TextRegion> split_regions(const std::vector<std::string>& lines) {
    std::vector<std::size_t> starts;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (trim(lines[index]).rfind(".debug_function ", 0) == 0) {
            starts.push_back(index);
        }
    }
    std::vector<TextRegion> regions;
    if (starts.empty()) {
        regions.push_back(TextRegion{0, lines.size(), FrameAliasInfo{}});
        return regions;
    }
    if (starts.front() > 0) {
        regions.push_back(TextRegion{0, starts.front(), FrameAliasInfo{}});
    }
    for (std::size_t index = 0; index < starts.size(); ++index) {
        const std::size_t begin = starts[index];
        const std::size_t end =
            index + 1 < starts.size() ? starts[index + 1] : lines.size();
        regions.push_back(TextRegion{begin, end,
                                     collect_frame_aliases(lines, begin, end)});
    }
    return regions;
}

std::vector<std::string> region_lines(const std::vector<std::string>& lines,
                                      const TextRegion& region) {
    return std::vector<std::string>(lines.begin() +
                                        static_cast<std::ptrdiff_t>(region.begin),
                                    lines.begin() +
                                        static_cast<std::ptrdiff_t>(region.end));
}

// The slot-only effects for compiler output: a pointer load or call may read
// only the slots whose address the function formed, and a `lea` reads no
// memory. Frame loads/stores and `fld`/`fst` keep their direct forms.
InstructionFlow analyze_slots_with_aliases(std::string_view raw,
                                           const std::set<int>& aliased) {
    InstructionFlow flow;
    const auto line = trim(without_comment(raw));
    if (line.empty()) {
        return flow;
    }
    const auto mnemonic = mnemonic_of(line);
    const auto operands = operands_of(line);
    const auto add_aliased_uses = [&]() {
        for (const auto slot : aliased) {
            flow.uses.push_back(slot);
        }
    };
    if (mnemonic == "st" || mnemonic == "stb" || mnemonic == "stw") {
        int slot = 0;
        if (!operands.empty() && parse_frame_slot(operands[0], slot)) {
            flow.defs.push_back(slot);
        }
        return flow;
    }
    if (mnemonic == "fst") {
        int slot = 0;
        if (!operands.empty() && parse_frame_slot(operands[0], slot)) {
            flow.defs.push_back(slot);
        }
        return flow;
    }
    if (is_load(mnemonic) || mnemonic == "fld") {
        constexpr std::size_t address_operand = 1;
        if (operands.size() <= address_operand) {
            add_aliased_uses();
            return flow;
        }
        int slot = 0;
        if (parse_frame_slot(operands[address_operand], slot)) {
            flow.uses.push_back(slot);
            return flow;
        }
        const auto address = trim(operands[address_operand]);
        if (!address.empty() && address.front() == '#') {
            return flow;
        }
        add_aliased_uses();
        return flow;
    }
    if (mnemonic == "call") {
        add_aliased_uses();
        return flow;
    }
    if (mnemonic == "ret" || mnemonic == "halt" || mnemonic == "jmp" ||
        mnemonic == "bra" || (mnemonic.size() > 1 && mnemonic.front() == 'b') ||
        mnemonic == "enter" || mnemonic == "leave" || mnemonic == "nop" ||
        mnemonic == "mov" || mnemonic == "cmp" || mnemonic == "push" ||
        mnemonic == "pop" || is_arithmetic(mnemonic) || mnemonic == "lea" ||
        mnemonic == "fadd" || mnemonic == "fsub" || mnemonic == "fmul" ||
        mnemonic == "fdiv" || mnemonic == "fcmp" || mnemonic == "f2i" ||
        mnemonic == "f2u" || mnemonic == "i2f" || mnemonic == "u2f") {
        return flow;
    }
    add_aliased_uses();
    return flow;
}

std::string eliminate_local_dead_frame_stores(std::string_view assembly) {
    std::vector<std::string> lines;
    {
        std::string text(assembly);
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find('\n', start);
            lines.push_back(text.substr(start, end == std::string::npos
                                                   ? std::string::npos
                                                   : end - start));
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }
    std::vector<bool> dead(lines.size(), false);
    const auto regions = split_regions(lines);
    std::vector<const FrameAliasInfo*> aliases(lines.size(), nullptr);
    for (const auto& region : regions) {
        for (std::size_t index = region.begin; index < region.end; ++index) {
            aliases[index] = &region.aliases;
        }
    }
    RecordedFrameSlots recorded;
    collect_recorded_frame_slots(lines, recorded);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto line = trim(without_comment(lines[index]));
        const auto mnemonic = mnemonic_of(line);
        if (mnemonic != "st" && mnemonic != "stb" && mnemonic != "stw") {
            continue;
        }
        const auto operands = operands_of(line);
        int slot = 0;
        if (operands.empty() || !parse_frame_slot(operands[0], slot)) {
            continue;
        }
        // A recorded slot of this function is observable to a debugger between
        // the two stores, so the earlier one is not dead even when the program
        // overwrites it before any load.
        if (recorded.per_line[index]->count(slot) != 0) {
            continue;
        }
        const auto* alias = aliases[index];
        const bool compiler =
            alias != nullptr && alias->compiler_function &&
            !alias->conservative;
        const bool slot_aliased =
            compiler && alias->slots.count(slot) != 0;
        for (std::size_t next = index + 1; next < lines.size(); ++next) {
            const auto candidate = trim(without_comment(lines[next]));
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (candidate.back() == ':') {
                break;
            }
            const auto next_mnemonic = mnemonic_of(candidate);
            const auto next_operands = operands_of(candidate);
            if (next_mnemonic == "call") {
                // In compiler output a call observes only slots whose address
                // escaped to a pointer. In hand-written assembly it may read
                // any slot.
                if (!compiler || slot_aliased) {
                    break;
                }
                continue;
            }
            if (next_mnemonic == "ret" || next_mnemonic == "halt" ||
                next_mnemonic == "enter" || next_mnemonic == "leave" ||
                next_mnemonic == "jmp" || next_mnemonic == "bra" ||
                (next_mnemonic.size() > 1 && next_mnemonic.front() == 'b')) {
                break;
            }
            const auto is_store = next_mnemonic == "st" ||
                                  next_mnemonic == "stb" ||
                                  next_mnemonic == "stw" ||
                                  next_mnemonic == "fst";
            if (is_store) {
                // `fst` names its FP source first, so its address is operand 1;
                // the integer stores name the address first.
                const std::size_t address_operand =
                    next_mnemonic == "fst" ? 1 : 0;
                int next_slot = 0;
                if (next_operands.size() > address_operand &&
                    parse_frame_slot(next_operands[address_operand], next_slot)) {
                    if (next_slot == slot) {
                        dead[index] = true;
                        break;
                    }
                    continue;
                }
                // A store through a pointer cannot observe the pending slot.
                continue;
            }
            if (is_load(next_mnemonic) || next_mnemonic == "fld") {
                int next_slot = 0;
                if (next_operands.size() > 1 &&
                    parse_frame_slot(next_operands[1], next_slot)) {
                    if (next_slot == slot) {
                        break;
                    }
                    continue;
                }
                const auto address =
                    next_operands.size() > 1 ? trim(next_operands[1])
                                             : std::string_view{};
                if (!address.empty() && address.front() == '#') {
                    continue;
                }
                if (!compiler || slot_aliased) {
                    break;
                }
                continue;
            }
        }
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string eliminate_dead_frame_stores(std::string_view assembly) {
    std::vector<std::string> lines;
    {
        std::string text(assembly);
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find('\n', start);
            lines.push_back(text.substr(start, end == std::string::npos
                                                   ? std::string::npos
                                                   : end - start));
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }

    // `analyze_slots` tracks only frame slots and has no branch model; a liveness
    // pass over that straight-line view of a branch mis-reports a slot as dead in
    // the arm that stores it and live only in the fall-through arm, so `x = a ?
    // 42 : 1` lost the 42. The CFG needs the branch targets and the register
    // effects from `analyze` together with the slot uses and defs, so combine
    // them into one analyzer.
    //
    // Compiler functions are analysed one region at a time so a pointer access
    // only keeps the slots whose address that function formed alive. Hand-written
    // assembly keeps the conservative `analyze_slots` view.
    RecordedFrameSlots recorded;
    collect_recorded_frame_slots(lines, recorded);
    std::vector<bool> dead(lines.size(), false);
    for (const auto& region : split_regions(lines)) {
        if (region.begin == region.end) {
            continue;
        }
        const auto sublines = region_lines(lines, region);
        const bool compiler = region.aliases.compiler_function &&
                              !region.aliases.conservative;
        const auto analyze_flow = [&](std::string_view raw) {
            InstructionFlow flow = analyze(raw);
            const InstructionFlow slots =
                compiler ? analyze_slots_with_aliases(raw, region.aliases.slots)
                         : analyze_slots(raw);
            flow.uses.insert(flow.uses.end(), slots.uses.begin(),
                             slots.uses.end());
            flow.defs.insert(flow.defs.end(), slots.defs.begin(),
                             slots.defs.end());
            return flow;
        };
        auto flow = machine::build_control_flow(sublines, analyze_flow);
        if (flow.blocks.empty()) {
            continue;
        }
        machine::compute_liveness(flow);
        for (const auto& block : flow.blocks) {
            std::set<int> live(block.live_out.begin(), block.live_out.end());
            for (auto position = block.instructions.size(); position-- > 0;) {
                const auto local_index = block.instructions[position];
                const auto line_index = region.begin + local_index;
                const auto line = trim(without_comment(sublines[local_index]));
                const auto mnemonic = mnemonic_of(line);
                const auto operands = operands_of(line);
                const bool is_store = mnemonic == "st" || mnemonic == "stb" ||
                                      mnemonic == "stw";
                int slot = 0;
                if (is_store && !operands.empty() &&
                    parse_frame_slot(operands[0], slot) &&
                    live.find(slot) == live.end() &&
                    live.find(kAnyFrameSlot) == live.end() &&
                    recorded.per_line[line_index]->count(slot) == 0) {
                    dead[line_index] = true;
                    continue;
                }
                const auto effects =
                    compiler ? analyze_slots_with_aliases(
                                   line, region.aliases.slots)
                             : analyze_slots(line);
                for (const auto def : effects.defs) {
                    live.erase(def);
                }
                for (const auto use : effects.uses) {
                    live.insert(use);
                }
            }
        }
    }

    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string forward_frame_loads_across_blocks(std::string_view assembly) {
    std::vector<std::string> lines;
    {
        std::string text(assembly);
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find('\n', start);
            lines.push_back(text.substr(start, end == std::string::npos
                                                   ? std::string::npos
                                                   : end - start));
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }

    using State = std::map<int, int>;
    const auto invalidate = [](State& state, int register_number) {
        for (auto entry = state.begin(); entry != state.end();) {
            if (entry->second == register_number) {
                entry = state.erase(entry);
            } else {
                ++entry;
            }
        }
    };
    const auto erase_aliased = [](State& state, const std::set<int>& aliased) {
        for (auto entry = state.begin(); entry != state.end();) {
            if (aliased.count(entry->first) != 0) {
                entry = state.erase(entry);
            } else {
                ++entry;
            }
        }
    };

    std::vector<bool> dead(lines.size(), false);
    // Compiler functions are analysed region by region so a pointer store or a
    // call forgets only the slots whose address the function formed; hand-written
    // assembly keeps the conservative "a pointer may alias any slot" rule. The
    // join below is optimistic: a back edge whose exit is not computed yet is
    // treated as "no constraint", so a loop header receives facts from its entry
    // edge and the fixed point then shrinks them as the back edge arrives. The
    // earlier all-predecessors-ready rule never gave a loop header an entry state
    // at all, so loop bodies were never forwarded.
    for (const auto& region : split_regions(lines)) {
        if (region.begin == region.end) {
            continue;
        }
        const auto sublines = region_lines(lines, region);
        const bool compiler = region.aliases.compiler_function &&
                              !region.aliases.conservative;
        const auto& aliased = region.aliases.slots;
        auto flow = machine::build_control_flow(sublines, analyze);
        if (flow.blocks.empty()) {
            continue;
        }
        const auto transfer = [&](const machine::TextBlock& block, State state,
                                  std::vector<bool>* dead_lines) {
            for (const auto local_index : block.instructions) {
                const auto line_index = region.begin + local_index;
                const auto line = trim(without_comment(sublines[local_index]));
                const auto mnemonic = mnemonic_of(line);
                const auto operands = operands_of(line);
                if (mnemonic == "st" || mnemonic == "stb" ||
                    mnemonic == "stw") {
                    int slot = 0;
                    int value = 0;
                    if (!operands.empty() &&
                        parse_frame_slot(operands[0], slot) &&
                        operands.size() > 1 &&
                        parse_register_operand(operands[1], value)) {
                        state[slot] = value;
                    } else if (compiler) {
                        // A store through a pointer may alias only the slots
                        // whose address this function formed.
                        erase_aliased(state, aliased);
                    } else {
                        state.clear();
                    }
                    continue;
                }
                if (mnemonic == "fld" || mnemonic == "fst") {
                    state.clear();
                    continue;
                }
                if (is_load(mnemonic)) {
                    int destination = 0;
                    if (operands.empty() ||
                        !parse_register_operand(operands[0], destination)) {
                        state.clear();
                        continue;
                    }
                    int slot = 0;
                    if (operands.size() > 1 &&
                        parse_frame_slot(operands[1], slot)) {
                        const auto found = state.find(slot);
                        if (found != state.end() &&
                            found->second == destination) {
                            if (dead_lines != nullptr) {
                                (*dead_lines)[line_index] = true;
                            }
                        } else {
                            invalidate(state, destination);
                            state[slot] = destination;
                        }
                    } else {
                        invalidate(state, destination);
                    }
                    continue;
                }
                if (mnemonic == "mov") {
                    int destination = 0;
                    int source = 0;
                    if (operands.size() > 1 &&
                        parse_register_operand(operands[0], destination) &&
                        parse_register_operand(operands[1], source)) {
                        invalidate(state, destination);
                        for (auto& entry : state) {
                            if (entry.second == source) {
                                entry.second = destination;
                            }
                        }
                    } else if (!operands.empty() &&
                               parse_register_operand(operands[0],
                                                      destination)) {
                        invalidate(state, destination);
                    }
                    continue;
                }
                if (mnemonic == "call") {
                    if (compiler) {
                        erase_aliased(state, aliased);
                        // The callee owns the caller-saved set; a fact held in
                        // one of those registers no longer holds after the call.
                        for (int reg = 2; reg <= 7; ++reg) {
                            invalidate(state, reg);
                        }
                    } else {
                        state.clear();
                    }
                    continue;
                }
                if (mnemonic == "enter" || mnemonic == "leave") {
                    state.clear();
                    continue;
                }
                // Floating-point arithmetic changes no integer register or
                // frame slot these facts name. The conservative regions keep
                // the old "unknown instruction forgets everything" rule.
                if (compiler &&
                    (mnemonic == "fadd" || mnemonic == "fsub" ||
                     mnemonic == "fmul" || mnemonic == "fdiv" ||
                     mnemonic == "fcmp" || mnemonic == "i2f" ||
                     mnemonic == "u2f")) {
                    continue;
                }
                // A `lea` writes its destination register (handled below in
                // compiler regions); in conservative regions it was an unknown
                // instruction before and still clears the facts.
                if (mnemonic == "lea" && !compiler) {
                    state.clear();
                    continue;
                }
                int destination = 0;
                if (register_destination(line, destination)) {
                    invalidate(state, destination);
                    continue;
                }
                if (mnemonic == "ret" || mnemonic == "halt" ||
                    mnemonic == "jmp" || mnemonic == "bra" ||
                    (mnemonic.size() > 1 && mnemonic.front() == 'b') ||
                    mnemonic == "cmp" || mnemonic == "push" ||
                    mnemonic == "nop") {
                    continue;
                }
                state.clear();
            }
            return state;
        };

        std::vector<std::optional<State>> entries(flow.blocks.size());
        std::vector<std::optional<State>> exits(flow.blocks.size());
        entries[0] = State{};
        bool changed = true;
        while (changed) {
            changed = false;
            for (std::size_t index = 0; index < flow.blocks.size(); ++index) {
                State entry;
                if (index != 0) {
                    std::optional<State> joined;
                    bool ready = true;
                    for (const auto predecessor :
                         flow.blocks[index].predecessors) {
                        if (!exits[predecessor]) {
                            // Compiler functions join optimistically so a loop
                            // header can be forwarded; EH and hand-written
                            // regions keep the old all-predecessors-ready rule.
                            if (!compiler) {
                                ready = false;
                                break;
                            }
                            continue;
                        }
                        if (!joined) {
                            joined = *exits[predecessor];
                            continue;
                        }
                        for (auto candidate = joined->begin();
                             candidate != joined->end();) {
                            const auto found =
                                exits[predecessor]->find(candidate->first);
                            if (found == exits[predecessor]->end() ||
                                found->second != candidate->second) {
                                candidate = joined->erase(candidate);
                            } else {
                                ++candidate;
                            }
                        }
                    }
                    if (!compiler) {
                        if (!ready) {
                            continue;
                        }
                    } else if (!joined &&
                               !flow.blocks[index].predecessors.empty()) {
                        continue;
                    }
                    entry = joined.value_or(State{});
                }
                const auto exit =
                    transfer(flow.blocks[index], entry, nullptr);
                if (!entries[index] || *entries[index] != entry ||
                    !exits[index] || *exits[index] != exit) {
                    entries[index] = entry;
                    exits[index] = exit;
                    changed = true;
                }
            }
        }

        for (std::size_t index = 0; index < flow.blocks.size(); ++index) {
            State state = entries[index].value_or(State{});
            static_cast<void>(
                transfer(flow.blocks[index], std::move(state), &dead));
        }
    }

    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string reuse_frame_addresses_across_blocks(std::string_view assembly) {
    std::vector<std::string> lines;
    {
        std::string text(assembly);
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find('\n', start);
            lines.push_back(text.substr(start, end == std::string::npos
                                                   ? std::string::npos
                                                   : end - start));
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }

    auto flow = machine::build_control_flow(lines, analyze);
    // A translation unit with no function emits only directives, so the CFG has
    // no blocks and there is nothing to analyse. Return the text unchanged rather
    // than indexing an empty flow (which is out of range, and used to abort the
    // debug build) or running a fixed point over zero blocks.
    if (flow.blocks.empty()) {
        return std::string(assembly);
    }
    const auto transfer = [&](const machine::TextBlock& block,
                              FrameAddressState state, std::vector<bool>* dead,
                              std::vector<std::string>* replacements) {
        for (std::size_t position = 0; position < block.instructions.size();
             ++position) {
            const auto line_index = block.instructions[position];
            const auto line = trim(without_comment(lines[line_index]));
            const auto mnemonic = mnemonic_of(line);
            const auto operands = operands_of(line);
            if (mnemonic == "mov" && operands.size() > 1 &&
                operands[0] == "r7" && operands[1] == "r13") {
                if (position + 1 < block.instructions.size()) {
                    const auto next_index = block.instructions[position + 1];
                    const auto next_line =
                        trim(without_comment(lines[next_index]));
                    const auto next_mnemonic = mnemonic_of(next_line);
                    const auto next_operands = operands_of(next_line);
                    int value = 0;
                    if ((next_mnemonic == "sub" || next_mnemonic == "add") &&
                        next_operands.size() > 1 &&
                        next_operands[0] == "r7" &&
                        parse_immediate_operand(next_operands[1], value)) {
                        const int offset =
                            next_mnemonic == "sub" ? -value : value;
                        if (state.valid && state.offset == offset) {
                            if (dead != nullptr) {
                                (*dead)[line_index] = true;
                                (*dead)[next_index] = true;
                            }
                        } else if (state.valid &&
                                   offset - state.offset >= -127 &&
                                   offset - state.offset <= 127) {
                            const int delta = offset - state.offset;
                            if (dead != nullptr && replacements != nullptr) {
                                (*dead)[line_index] = true;
                                (*replacements)[next_index] =
                                    delta > 0
                                        ? "  add r7, #" + std::to_string(delta)
                                        : "  sub r7, #" +
                                              std::to_string(-delta);
                            }
                            state.offset = offset;
                        } else {
                            state.valid = true;
                            state.offset = offset;
                        }
                        ++position;
                        continue;
                    }
                }
                state.valid = true;
                state.offset = 0;
                continue;
            }
            if (mnemonic == "call" || mnemonic == "enter" ||
                mnemonic == "leave") {
                state.valid = false;
                continue;
            }
            int destination = 0;
            if (!register_destination(line, destination) || destination != 7) {
                continue;
            }
            if ((mnemonic == "add" || mnemonic == "sub") &&
                operands.size() > 1) {
                int value = 0;
                if (state.valid && parse_immediate_operand(operands[1], value)) {
                    state.offset += mnemonic == "sub" ? -value : value;
                    continue;
                }
            }
            state.valid = false;
        }
        return state;
    };

    std::vector<std::optional<FrameAddressState>> entries(flow.blocks.size());
    std::vector<std::optional<FrameAddressState>> exits(flow.blocks.size());
    entries[0] = FrameAddressState{};
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t index = 0; index < flow.blocks.size(); ++index) {
            FrameAddressState entry;
            if (index != 0) {
                std::optional<FrameAddressState> joined;
                bool ready = true;
                for (const auto predecessor : flow.blocks[index].predecessors) {
                    if (!exits[predecessor]) {
                        ready = false;
                        break;
                    }
                    if (!joined) {
                        joined = *exits[predecessor];
                        continue;
                    }
                    if (!joined->valid || !exits[predecessor]->valid ||
                        joined->offset != exits[predecessor]->offset) {
                        joined = FrameAddressState{};
                    }
                }
                if (!ready) {
                    continue;
                }
                entry = joined.value_or(FrameAddressState{});
            }
            const auto exit =
                transfer(flow.blocks[index], entry, nullptr, nullptr);
            if (!entries[index] || *entries[index] != entry || !exits[index] ||
                *exits[index] != exit) {
                entries[index] = entry;
                exits[index] = exit;
                changed = true;
            }
        }
    }

    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < flow.blocks.size(); ++index) {
        static_cast<void>(transfer(flow.blocks[index],
                                   entries[index].value_or(FrameAddressState{}),
                                   &dead, &replacements));
    }

    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string fold_frame_addresses_to_lea(std::string_view assembly) {
    std::vector<std::string> lines;
    {
        std::string text(assembly);
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find('\n', start);
            lines.push_back(text.substr(start, end == std::string::npos
                                                   ? std::string::npos
                                                   : end - start));
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }

    auto flow = machine::build_control_flow(lines, analyze);
    std::vector<std::string> replacements(lines.size());
    const auto transfer = [&](const machine::TextBlock& block,
                              std::optional<int> delta,
                              std::vector<bool>* dead) {
        for (std::size_t position = 0; position < block.instructions.size();
             ++position) {
            const auto line_index = block.instructions[position];
            const auto line = trim(without_comment(lines[line_index]));
            const auto mnemonic = mnemonic_of(line);
            const auto operands = operands_of(line);
            if (mnemonic == "enter") {
                int frame = 0;
                int mask = 0;
                if (operands.size() > 1 &&
                    parse_immediate_operand(operands[0], frame) &&
                    parse_immediate_operand(operands[1], mask)) {
                    int saved = 0;
                    for (int bit = 0; bit < 16; ++bit) {
                        if ((mask & (1 << bit)) != 0) {
                            ++saved;
                        }
                    }
                    delta = -(frame + 4 * saved);
                } else {
                    delta.reset();
                }
                continue;
            }
            if (mnemonic == "leave") {
                delta.reset();
                continue;
            }
            if (mnemonic == "push") {
                if (delta) {
                    *delta -= 4;
                }
                continue;
            }
            if (mnemonic == "pop") {
                if (delta) {
                    *delta += 4;
                }
                int destination = 0;
                if (!operands.empty() &&
                    parse_register_operand(operands[0], destination) &&
                    destination == 15) {
                    delta.reset();
                }
                continue;
            }
            if (mnemonic == "call") {
                continue;
            }
            if ((mnemonic == "add" || mnemonic == "sub") &&
                operands.size() > 1 &&
                (operands[0] == "sp" || operands[0] == "r15")) {
                int value = 0;
                if (delta && parse_immediate_operand(operands[1], value)) {
                    *delta += mnemonic == "sub" ? -value : value;
                } else {
                    delta.reset();
                }
                continue;
            }
            if (mnemonic == "mov" && operands.size() > 1 &&
                operands[0] == "r7" && operands[1] == "r13" &&
                position + 1 < block.instructions.size()) {
                const auto next_index = block.instructions[position + 1];
                const auto next_line = trim(without_comment(lines[next_index]));
                const auto next_mnemonic = mnemonic_of(next_line);
                const auto next_operands = operands_of(next_line);
                int value = 0;
                if ((next_mnemonic == "sub" || next_mnemonic == "add") &&
                    next_operands.size() > 1 && next_operands[0] == "r7" &&
                    parse_immediate_operand(next_operands[1], value) && delta) {
                    const int offset = next_mnemonic == "sub" ? -value : value;
                    const int relative = offset - *delta;
                    std::string address = "[sp";
                    if (relative != 0) {
                        address += relative > 0 ? "+" : "";
                        address += std::to_string(relative);
                    }
                    address += "]";
                    replacements[line_index] = "  lea r7, " + address;
                    if (dead != nullptr) {
                        (*dead)[next_index] = true;
                    }
                    ++position;
                    continue;
                }
            }
            int destination = 0;
            if ((!operands.empty() && operands[0] == "sp") ||
                (register_destination(line, destination) && destination == 15)) {
                delta.reset();
            }
        }
        return delta;
    };

    std::vector<std::optional<int>> entries(flow.blocks.size());
    std::vector<std::optional<int>> exits(flow.blocks.size());
    std::vector<bool> initialized(flow.blocks.size(), false);
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t index = 0; index < flow.blocks.size(); ++index) {
            std::optional<int> entry;
            if (index == 0) {
                entry.reset();
            } else {
                std::optional<int> joined;
                bool ready = true;
                for (const auto predecessor : flow.blocks[index].predecessors) {
                    if (!exits[predecessor]) {
                        ready = false;
                        break;
                    }
                    if (!joined) {
                        joined = *exits[predecessor];
                        continue;
                    }
                    if (*joined != *exits[predecessor]) {
                        joined.reset();
                    }
                }
                if (!ready) {
                    continue;
                }
                entry = joined;
            }
            const auto exit = transfer(flow.blocks[index], entry, nullptr);
            if (!initialized[index] || entries[index] != entry ||
                exits[index] != exit) {
                entries[index] = entry;
                exits[index] = exit;
                initialized[index] = true;
                changed = true;
            }
        }
    }

    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < flow.blocks.size(); ++index) {
        static_cast<void>(
            transfer(flow.blocks[index], entries[index], &dead));
    }

    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

}  // namespace krc::backend
